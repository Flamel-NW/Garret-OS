#include "proc.h"

#include "pmm.h"
#include "string.h"
#include "schedule.h"
#include "stride_scheduler.h"
#include "trap.h"
#include "riscv.h"
#include "stdlib.h"
#include "unistd.h"
#include "vmm.h"
#include "elf.h"
#include "monitor.h"
#include "fs.h"
#include "vfs.h"
#include "stat.h"

#define HASH_SHIFT      10
#define HASH_LIST_SIZE  (1 << HASH_SHIFT)

#define USER_STACK_ALIGN       16  // RV64 psABI
#define USER_STACK_INIT_PAGES  4


static inline u32 pid_hash(i32 pid) {
    return hash32(pid, HASH_SHIFT);
}

// hash list for process set based on pid
static struct list g_hash_list[HASH_LIST_SIZE];

// the process set's list
struct list g_proc_list;

struct pcb* g_idle_proc;
struct pcb* g_curr_proc;

static struct pcb* g_init_proc;

static u32 g_num_proc;

// trap_entry.S
void fork_ret(struct trapframe* tf);

// curr_fork_ret -- the first kernel entry point of a new process
// NOTE: the addr of curr_fork_ret is setted in copy_proc function
//       after switch_to, the current proc will execute here.
static inline void curr_fork_ret() {
    // 新子进程首次运行时不会经过 trap() 的返回路径。
    if (!(g_curr_proc->tf->sstatus & SSTATUS_SPP) && (g_curr_proc->flags & PROC_FLAG_EXIT))
        do_exit(-E_KILLED);
    fork_ret(g_curr_proc->tf);
}

// proc_entry.S
void kernel_proc_entry();

// switch.S
void switch_proc(struct context* from, struct context* to);

static i32 kernel_execve(const char* path, i32 argc, const char* const argv[]) {
    putstr("kernel_execve: pid = "); put_i64(g_curr_proc->pid, 10);
    putstr(", path = \""); putstr(path); putstr("\"\n");

    u64 len = strlen(path);

    register u64 a0 __asm__ ("a0") = SYS_EXEC;
    register u64 a1 __asm__ ("a1") = (u64) path;
    register u64 a2 __asm__ ("a2") = len;
    register u64 a3 __asm__ ("a3") = (u64) argc;
    register u64 a4 __asm__ ("a4") = (u64) argv;
    register u64 a7 __asm__ ("a7") = EBREAK_MAGIC;

    __asm__ volatile ("c.ebreak"
        : "+r" (a0)
        : "r" (a1), "r" (a2), "r" (a3), "r" (a4), "r" (a7)
        : "memory");

    return (i32) a0;
}

// set_links - set the relation links of proc
static void set_links(struct pcb* proc) {
    add_list(&g_proc_list, g_proc_list.next, &proc->list_link);
    proc->younger = NULL;
    if ((proc->older = proc->parent->child)) 
        proc->older->younger = proc;
    proc->parent->child = proc;
    g_num_proc++;
}

// remove_links - clean the relation links of proc
static void remove_links(struct pcb* proc) {
    del_list(&proc->list_link);

    if (proc->older)
        proc->older->younger = proc->younger;
    if (proc->younger) 
        proc->younger->older = proc->older;
    else
        proc->parent->child = proc->older;

    g_num_proc--;
}

// hash_proc - add proc into proc hash_list
static void hash_proc(struct pcb* proc) {
    add_list(&g_hash_list[pid_hash(proc->pid)], g_hash_list[pid_hash(proc->pid)].next, &proc->hash_link);
}

// unhash_proc - delete proc from proc hash_list
static void unhash_proc(struct pcb* proc) {
    del_list(&proc->hash_link);
}

// alloc_proc - alloc a struct pcb and init all fields of pcb
static struct pcb* alloc_proc() {
    struct pcb* proc = malloc(sizeof(struct pcb));
    if (proc) {
        proc->state = PROC_UNINIT;
        proc->wait_state = WAIT_NONE;
        proc->pid = -1;
        proc->run_times = 0;
        proc->kernel_stack = 0;
        proc->need_reschedule = false;
        proc->parent = NULL;
        proc->child = NULL;
        proc->younger = NULL;
        proc->older = NULL;
        proc->vmm = NULL;
        proc->context = (struct context) { 0 };
        proc->tf = NULL;
        proc->p_gpt = g_bpt;  // Initialize to kernel boot page table (like ucore's boot_cr3)
        proc->flags = 0;
        proc->exit_code = 0;
        proc->run_queue = NULL;
        proc->time_slice = 0;
        proc->stride = 0;
        proc->priority = 1;
        proc->fm = NULL;

        init_list(&proc->list_link);
        init_list(&proc->hash_link);
        init_list(&proc->run_link);
        init_skew_heap(&(proc->run_pool));
        memset(proc->name, 0, sizeof(proc->name));
    }
    return proc;
}

// alloc_kernel_stack - alloc pages with KERNEL_STACK_PAGE as process kernel stack
static i32 alloc_kernel_stack(struct pcb* proc) {
    struct page* page = alloc_pages(KERNEL_STACK_PAGE);
    if (page) {
        proc->kernel_stack = page2va(page);
        return 0;
    }
    return -E_NO_MEM;
}

// alloc_gpte - alloc one page as page tgable
static i32 alloc_gpt(struct vm_manager* vmm) {
    struct page* page;
    if (!(page = alloc_page())) 
        return -E_NO_MEM;

    pte_t* p_gpt = (pte_t*) page2va(page);
    memcpy(p_gpt, g_bpt, PAGE_SIZE);

    vmm->p_gpt = p_gpt;
    return 0;
}

// free_gpt - free the memory space of page table
static void free_gpt(struct vm_manager* vmm) {
    free_page(va2page((u64) vmm->p_gpt));
}

// free_kernel_stack - free the memory space of process kernel stack
static void free_kernel_stack(struct pcb* proc) {
    free_pages(va2page(proc->kernel_stack), KERNEL_STACK_PAGE);
}

// copy_vmm - process "proc" duplicate OR share process "current"'s vmm according clone_flag
//            if clone_flag & CLONE_VM, then "share"; else "duplicate"
static i32 copy_vmm(struct pcb* proc, u32 clone_flag) {
    struct vm_manager* vmm;
    struct vm_manager* old_vmm = g_curr_proc->vmm;

    // current is a kernel proc
    if (!old_vmm)
        return 0;

    if (clone_flag & CLONE_VM) {
        vmm = old_vmm;
        vmm->use_count++;
        proc->vmm = vmm;
        proc->p_gpt = vmm->p_gpt;
        return 0;
    }

    i32 ret = -E_NO_MEM;
    if (!(vmm = init_vmm())) 
        return ret;
    
    if (alloc_gpt(vmm)) {
        del_vmm(vmm);
        return ret;
    }

    lock_vmm(old_vmm);
    {
        ret = dup_vmm(old_vmm, vmm);
    }
    unlock_vmm(old_vmm);

    if (ret) {
        del_vmas(vmm);
        free_gpt(vmm);
        del_vmm(vmm);
        return ret;
    }

    flush_icache();
    vmm->use_count++;
    proc->vmm = vmm;
    proc->p_gpt = vmm->p_gpt;
    
    return 0;
}

static i32 copy_fm(struct pcb* proc, u32 clone_flag) {
    struct file_manager* fm;
    struct file_manager* old_fm = g_curr_proc->fm;
    ASSERT(old_fm != NULL);

    if (clone_flag & CLONE_FS) {
        fm = old_fm;
    } else {
        fm = init_fm();
        if (!fm)
            return -E_NO_MEM;

        down(&old_fm->sem);
        i32 ret = dup_fm(old_fm, fm);
        up(&old_fm->sem);
        if (ret) {
            del_fm(fm);
            return ret;
        }
    }

    fm->use_count++;
    proc->fm = fm;
    return 0;
}

static void dec_fm_use_count(struct file_manager* fm) {
    ASSERT(fm->use_count > 0);
    fm->use_count--;
    if (!fm->use_count)
        del_fm(fm);
}

static void put_fm(struct pcb* proc) {
    struct file_manager* fm = proc->fm;
    if (fm) {
        proc->fm = NULL;
        dec_fm_use_count(fm);
    }
}

// copy_proc - setup the trapframe on the  process's kernel stack top and
//           - setup the kernel entry point and stack of process
static void copy_proc(struct pcb* proc, u64 stack, struct trapframe* tf) {
    proc->tf = (struct trapframe*) 
        (proc->kernel_stack + KERNEL_STACK_SIZE - sizeof(struct trapframe));
    *(proc->tf) = *tf;
    
    proc->tf->gpr.a0 = 0;
    // 内核线程从陷阱帧下方向低地址压栈，进入 C 函数时保持 16 字节对齐。
    _Static_assert(sizeof(struct trapframe) % 16 == 0, "unaligned trapframe");
    proc->tf->gpr.sp = stack ? stack : (u64) proc->tf;

    proc->context.ra = (u64) curr_fork_ret;
    proc->context.sp = (u64) proc->tf;
}

static i32 alloc_pid() {
    static i32 next_pid = MAX_PID;
    static i32 prev_pid = MAX_PID;
    prev_pid = prev_pid + 1 >= MAX_PID ? 1 : prev_pid + 1;

    if (prev_pid >= next_pid || prev_pid == 1) {
        next_pid = MAX_PID;
        struct list* list = &g_proc_list;
        while ((list = list->next) != &g_proc_list) {
            struct pcb* proc = LIST2PCB(list_link, list);
            if (proc->pid == prev_pid) {
                if (++prev_pid >= next_pid) {
                    if (prev_pid >= MAX_PID)
                        prev_pid = 1;
                    next_pid = MAX_PID;
                    list = &g_proc_list;
                    continue;
                }
            } else if (prev_pid < proc->pid && proc->pid < next_pid) {
                next_pid = proc->pid;
            }
        }
    }
    return prev_pid;
}

// do_fork - parent process for a new child process
// @stack  - the parent's user stack pointer. if stack == 0, It means to fork a kernel thread.
i32 do_fork(u64 stack, struct trapframe* tf, u32 clone_flag) {
    i32 ret = -E_NO_FREE_PROC;
    if (g_num_proc >= MAX_PROCESS)
        return ret;
    ret = -E_NO_MEM;

    struct pcb* proc = NULL;
    if (!(proc = alloc_proc()))
        return ret;

    proc->parent = g_curr_proc;
    ASSERT(g_curr_proc->wait_state == WAIT_NONE);

    ret = alloc_kernel_stack(proc);
    if (ret) {
        free(proc, sizeof(struct pcb));
        return ret;
    }

    ret = copy_fm(proc, clone_flag);
    if (ret) {
        free_kernel_stack(proc);
        free(proc, sizeof(struct pcb));
        return ret;
    }

    ret = copy_vmm(proc, clone_flag);
    if (ret) {
        put_fm(proc);
        free_kernel_stack(proc);
        free(proc, sizeof(struct pcb));
        return ret;
    }
    copy_proc(proc, stack, tf);

    bool intr_flag = local_intr_save();
    {
        proc->pid = alloc_pid();
        hash_proc(proc);
        set_links(proc);
    }
    local_intr_restore(intr_flag);

    wakeup_proc(proc);
    return proc->pid;
}

// kernel_proc - create a kernel proc using "func" function
// NOTE: the contents of temp trapframe tf will be copied to 
//       proc->tf in do_fork-->copy_proc function
i32 kernel_proc(i32 (*func) (void *), void* arg, u32 clone_flag) {
    struct trapframe tf = { 0 };
    tf.gpr.s0 = (u64) func;
    tf.gpr.s1 = (u64) arg;
    tf.sstatus = (CSRR(sstatus) | SSTATUS_SPIE | SSTATUS_SPP) & ~SSTATUS_SIE;
    tf.sepc = (u64) kernel_proc_entry;
    return do_fork(0, &tf, clone_flag | CLONE_VM);
}

#ifndef TEST
#define TEST "hello"
#endif

static i32 user_main(void* arg) {
    // 仅在首个用户进程启动时打开标准设备，后续 exec 保留重定向。
    if (open_file("stdin:", O_RDONLY) != FD_STDIN) {
        put_fm(g_curr_proc);
        PANIC("init stdin failed.");
    }
    if (open_file("stdout:", O_WRONLY) != FD_STDOUT) {
        put_fm(g_curr_proc);
        PANIC("init stdout failed.");
    }
    // 两个输出默认共用终端，之后可以分别关闭或重定向。
    if (dup_file(FD_STDOUT, FD_STDERR) != FD_STDERR) {
        put_fm(g_curr_proc);
        PANIC("init stderr failed.");
    }

    // 内核线程没有用户地址空间，参数数组须位于 kernel_access() 允许的内核映像内。
    static const char* const argv[] = { TEST, NULL };
    i32 argc = sizeof(argv) / sizeof(argv[0]) - 1;
    i32 ret = kernel_execve(TEST, argc, argv);
    put_fm(g_curr_proc);
    putstr("kernel_execve returned "); put_i64(ret, 10); putch('\n');
    PANIC("user_main execve failed!");
}

static i32 init_main(void* arg) {
    putstr("this init process, pid = "); put_i64(g_curr_proc->pid, 10); 
    putstr(", name = "); putstr(g_curr_proc->name); putch('\n');
    putstr("arg: "); putstr((const char*) arg); putch('\n');

    // 小对象可共用一个物理页，页数不变时仍需检查页内空闲空间。
    u64 num_free_pages = count_free_pages();
    u64 free_slob_bytes = count_free_slob_bytes();

    test_phi_sem();
    test_phi_cond();
    ASSERT(num_free_pages == count_free_pages());
    ASSERT(free_slob_bytes == count_free_slob_bytes());
    putstr("test_phi succeed!\n\n");

    i32 ret = set_bootfs("disk:");
    if (ret) {
        putstr("set_bootfs returned "); put_i64(ret, 10); putch('\n');
        PANIC("set bootfs failed.");
    }

    num_free_pages = count_free_pages();
    free_slob_bytes = count_free_slob_bytes();

    i32 pid = kernel_proc(user_main, NULL, 0);
    if (pid <= 0) 
        PANIC("create user_name failed");

    // Set process name for the newly created child process
    struct pcb* proc = g_curr_proc->child;
    if (proc && proc->pid == pid)
        strcpy(proc->name, "user_main");

    while (!do_wait(0, NULL))
        schedule();

    putstr("all user-mode processes have quit.\n");

    ASSERT(g_init_proc->child == NULL && g_init_proc->younger == NULL && g_init_proc->older == NULL);
    ASSERT(g_num_proc == 2);
    ASSERT(g_proc_list.next == &(g_init_proc->list_link));
    ASSERT(g_proc_list.prev == &(g_init_proc->list_link));
    ASSERT(num_free_pages == count_free_pages());
    ASSERT(free_slob_bytes == count_free_slob_bytes());

    // 卸载前释放启动根、init 的工作目录和全部文件描述符。
    set_bootfs(NULL);
    put_fm(g_curr_proc);

    ret = unmount_vfs_devs();
    if (ret) {
        putstr("unmount_vfs_devs returned "); put_i64(ret, 10); putch('\n');
        // 已卸载的卷会被跳过，对仍挂载的卷再尝试一次同步。
        cleanup_vfs();
        return ret;
    }
    putstr("all file systems unmounted.\n");
    putstr("init check memory pass.\n");

    return 0;
}

struct pcb* get_proc(i32 pid) {
    if (pid > 0 && pid < MAX_PID) {
        struct list* head = &g_hash_list[pid_hash(pid)];
        for (struct list* list = head->next; list != head; list = list->next) {
            struct pcb* proc = LIST2PCB(hash_link, list);
            if (proc->pid == pid)
                return proc;
        }
    }
    return NULL;
}

// do_wait - wait one OR any child with PROC_ZOMBIE state, and free memory space of 
//         - kernel stack pcb of this child.
// NOTE: only after do_wait function, all resources of the child processes are free
i32 do_wait(i32 pid, i32* exit_code) {
    struct vm_manager* vmm = g_curr_proc->vmm;
    // 等待前拒绝无效地址，不持有 vmm 锁等待子进程退出。
    if (exit_code) {
        if (!vmm)
            return -E_INVAL;
        lock_vmm(vmm);
        bool is_valid = check_vmm(vmm, (u64) exit_code, sizeof(*exit_code), true);
        unlock_vmm(vmm);
        if (!is_valid)
            return -E_INVAL;
    }

    struct pcb* proc;

    while (true) {
        bool has_child = false;
        if (pid) {
            proc = get_proc(pid);
            if (proc && proc->parent == g_curr_proc) {
                has_child = true;
                if (proc->state == PROC_ZOMBIE)
                    break;
            }
        } else {
            proc = g_curr_proc->child;
            for ( ; proc; proc = proc->older) {
                has_child = true;
                if (proc->state == PROC_ZOMBIE) 
                    break;
            }
            if (proc && proc->state == PROC_ZOMBIE)
                break;
        }

        if (has_child) {
            if (g_curr_proc->flags & PROC_FLAG_EXIT)
                do_exit(-E_KILLED);
            g_curr_proc->state = PROC_SLEEPING;
            g_curr_proc->wait_state = WAIT_CHILD;
            schedule();
            if (g_curr_proc->flags & PROC_FLAG_EXIT) 
                do_exit(-E_KILLED);
            continue;
        }

        return -E_BAD_PROC;
    }

    if (proc == g_idle_proc || proc == g_init_proc)
        PANIC("wait idle proc or init proc");

    // 写回失败时保留僵尸子进程，父进程可以再次等待。
    if (exit_code) {
        lock_vmm(vmm);
        bool copied = copy_to_user(vmm, exit_code, &proc->exit_code, sizeof(proc->exit_code));
        unlock_vmm(vmm);
        if (!copied)
            return -E_INVAL;
    }

    bool intr_flag = local_intr_save();
    {
        unhash_proc(proc);
        remove_links(proc);
    }
    local_intr_restore(intr_flag);
        
    free_kernel_stack(proc);
    free(proc, sizeof(struct pcb));

    return 0;
}

// do_exit - called by sys_exit
//   1. call del_vmas & free_gpt & del_vmm to free the almost all memory space of process
//   2. set process state as PROC_ZOMBIE, then call wakeup_proc(parent) to ask parent reclaim itself
//   3. call schedule to switch to other process
i32 do_exit(i32 errno) {
    if (g_curr_proc == g_idle_proc)
        PANIC("idle proc can not exit\n");
    if (g_curr_proc == g_init_proc) {
        // init 负责收养孤儿，只能在所有子进程回收后正常退出。
        ASSERT(g_curr_proc->child == NULL);
        putstr("init proc exit.\nBye Bye!\n\n");
    }

    struct vm_manager* vmm = g_curr_proc->vmm;
    if (vmm) {
        write_satp(va2pa(((u64) g_bpt)));
        flush_tlb();
        vmm->use_count--;
        if (!vmm->use_count) {
            del_vmas(vmm);
            free_gpt(vmm);
            del_vmm(vmm);
        }
        g_curr_proc->vmm = NULL;
    }

    put_fm(g_curr_proc);

    g_curr_proc->state = PROC_ZOMBIE;
    g_curr_proc->exit_code = errno;

    struct pcb* proc;
    bool intr_flag = local_intr_save();
    {
        proc = g_curr_proc->parent;
        if (proc->wait_state == WAIT_CHILD)
            wakeup_proc(proc);
        while (g_curr_proc->child) {
            proc = g_curr_proc->child;
            g_curr_proc->child = proc->older;
            proc->younger = NULL;

            if ((proc->older = g_init_proc->child))
                g_init_proc->child->younger = proc;

            proc->parent = g_init_proc;
            g_init_proc->child = proc;

            if (proc->state == PROC_ZOMBIE)
                if (g_init_proc->wait_state == WAIT_CHILD)
                    wakeup_proc(g_init_proc);
        }
    }
    local_intr_restore(intr_flag);
    schedule();
    putstr("pid = "); put_i64(g_curr_proc->pid, 10);
    PANIC(" -- do_exit will not return!!");
    return 0;
}

// 加载器独占 fd。按文件偏移读取 ELF，成功时必须读满 len 字节。
static i32 read_bin(i32 fd, void* buf, u64 len, u64 offset) {
    if (!len)
        return 0;
    if (!buf)
        return -E_INVAL;
    if (offset > INT64_MAX || len > INT64_MAX - offset)
        return -E_TOO_BIG;

    i32 ret = seek_file(fd, (i64) offset, SEEK_SET);
    if (ret)
        return ret;

    u64 copied;
    ret = read_file(fd, buf, len, &copied);
    if (ret)
        return ret;
    return copied == len ? 0 : -E_INVAL_ELF;
}

// 新映像和参数栈均已就绪，切换页表后才能释放原地址空间。
static void replace_curr_vmm(struct vm_manager* vmm) {
    struct vm_manager* old_vmm = g_curr_proc->vmm;
    vmm->use_count++;
    g_curr_proc->vmm = vmm;
    g_curr_proc->p_gpt = vmm->p_gpt;
    write_satp(va2pa((u64) vmm->p_gpt));
    flush_tlb();

    if (!old_vmm)
        return;
    old_vmm->use_count--;
    if (!old_vmm->use_count) {
        del_vmas(old_vmm);
        free_gpt(old_vmm);
        del_vmm(old_vmm);
    }
}

// 加载期间独占 fd，只借用 kargv。两者均由 do_execve() 释放。
static i32 load_bin(i32 fd, i32 argc, char* const kargv[]) {
    ASSERT(argc >= 0 && argc <= MAX_EXEC_ARG_COUNT && kargv[argc] == NULL);

    // 从 sp 向高地址依次存放 argc、argv（含末尾 NULL）、字符串和对齐填充。
    u64 arg_len[MAX_EXEC_ARG_COUNT];
    u64 stack_args[MAX_EXEC_ARG_COUNT + 2] = { argc };
    u64 stack_args_size = (argc + 2) * sizeof(u64);
    u64 arg_size = stack_args_size;
    for (i32 i = 0; i < argc; i++) {
        arg_len[i] = strlen(kargv[i]) + 1;
        arg_size += arg_len[i];
    }
    arg_size = roundup(arg_size, USER_STACK_ALIGN);

    // 参数占满的整页不能用于向下压栈。栈底的第一页留作保护页。
    u64 num_stack_pages = USER_STACK_INIT_PAGES + arg_size / PAGE_SIZE;
    if (num_stack_pages >= USER_PAGE)
        return -E_TOO_BIG;
    u64 sp = USER_STACK_END - arg_size;

    struct stat stat;
    i32 ret = fstat_file(fd, &stat);
    if (ret)
        return ret;
    if ((stat.st_mode & S_IFMT) != S_IFREG ||
            stat.st_size < sizeof(struct elf_header))
        return -E_INVAL_ELF;

    struct elf_header elf;
    ret = read_bin(fd, &elf, sizeof(elf), 0);
    if (ret)
        return ret;

    // e_elf 从 ELF 魔数之后开始，前三字节依次是位宽、字节序和版本。
    if (elf.e_magic != ELF_MAGIC || elf.e_elf[0] != ELF_CLASS_64 ||
            elf.e_elf[1] != ELF_DATA_LSB || elf.e_elf[2] != ELF_EV_CURRENT ||
            elf.e_type != ELF_ET_EXEC || elf.e_machine != ELF_EM_RISCV ||
            elf.e_version != ELF_EV_CURRENT || elf.e_ehsize != sizeof(elf))
        return -E_INVAL_ELF;

    // 启用压缩指令时入口仍须按 2 字节对齐，写入 sepc 会丢失最低位。
    if (elf.e_entry & 1)
        return -E_INVAL_ELF;

    // 先检查表起点，再用剩余字节数检查整张表，避免加法溢出。
    if (!elf.e_phnum || elf.e_phentsize != sizeof(struct prog_header) ||
            elf.e_phoff < sizeof(elf) || elf.e_phoff > stat.st_size ||
            elf.e_phnum > (stat.st_size - elf.e_phoff) / sizeof(struct prog_header))
        return -E_INVAL_ELF;

    struct vm_manager* vmm = init_vmm();
    if (!vmm)
        return -E_NO_MEM;

    ret = alloc_gpt(vmm);
    if (ret) {
        del_vmm(vmm);
        return ret;
    }

    bool is_valid = false;
    for (u32 i = 0; i < elf.e_phnum; i++) {
        struct prog_header prog;
        u64 phoff = elf.e_phoff + i * sizeof(prog);
        ret = read_bin(fd, &prog, sizeof(prog), phoff);
        if (ret)
            break;
        if (prog.p_type != ELF_PT_LOAD)
            continue;

        if (prog.p_file_size > prog.p_mem_size ||
                prog.p_offset > stat.st_size ||
                prog.p_file_size > stat.st_size - prog.p_offset) {
            ret = -E_INVAL_ELF;
            break;
        }
        if (!prog.p_mem_size)
            continue;
        if (prog.p_va < USER_BEGIN || prog.p_va >= USER_STACK_BEGIN ||
                prog.p_mem_size > USER_STACK_BEGIN - prog.p_va) {
            ret = -E_INVAL_ELF;
            break;
        }

        if ((prog.p_flags & ELF_PF_X) && elf.e_entry >= prog.p_va &&
                elf.e_entry - prog.p_va < prog.p_file_size)
            is_valid = true;

        struct page* page;
        u32 vm_flags = 0;

        // call vm_map fun to setup the new vma (prog.p_va, ph.p_mem_size)
        u32 pte_flags = PTE_U | PTE_V;
        if (prog.p_flags & ELF_PF_X) vm_flags |= VMA_EXEC;
        if (prog.p_flags & ELF_PF_W) vm_flags |= VMA_WRITE;
        if (prog.p_flags & ELF_PF_R) vm_flags |= VMA_READ;
        // modify the perm bits here for RISC-V
        if (vm_flags & VMA_READ) pte_flags |= PTE_R;
        if (vm_flags & VMA_WRITE) pte_flags |= (PTE_W | PTE_R);
        if (vm_flags & VMA_EXEC) pte_flags |= PTE_X;

        ret = vm_map(vmm, prog.p_va, prog.p_mem_size, vm_flags, NULL);
        if (ret) {
            if (ret == -E_INVAL)
                ret = -E_INVAL_ELF;
            break;
        }

        u64 offset = prog.p_offset;
        u64 to_begin = prog.p_va;
        u64 to_end = prog.p_va + prog.p_file_size;
        u64 p_va = rounddown(to_begin, PAGE_SIZE);

        // 按页读取 TEXT/DATA，首尾页可能只占一部分。
        while (to_begin < to_end) {
            page = alloc_page_gpte(vmm->p_gpt, p_va, pte_flags);
            if (!page) {
                ret = -E_NO_MEM;
                break;
            }

            u64 p_off = to_begin - p_va;
            u64 size = PAGE_SIZE - p_off;
            if (size > to_end - to_begin)
                size = to_end - to_begin;

            if (size < PAGE_SIZE)
                memset((void*) page2va(page), 0, PAGE_SIZE);
            ret = read_bin(fd, (void*) (page2va(page) + p_off), size, offset);
            if (ret)
                break;

            to_begin += size;
            offset += size;
            p_va += PAGE_SIZE;
        }
        if (ret)
            break;
        
        // build BSS section of binary program
        to_end = prog.p_va + prog.p_mem_size;
        if (to_begin < p_va) {
            // prog.p_mem_size == prog.p_file_size
            if (to_begin == to_end)
                continue;
            u64 p_off = to_begin + PAGE_SIZE - p_va;
            u64 size = PAGE_SIZE - p_off;
            if (to_end < p_va)
                size -= p_va - to_end;
            memset((void*) (page2va(page) + p_off), 0, size);
            to_begin += size;
            ASSERT((to_end < p_va && to_begin == to_end) || (to_end >= p_va && to_begin == p_va));
        }
        while (to_begin < to_end) {
            if (!(page = alloc_page_gpte(vmm->p_gpt, p_va, pte_flags))) {
                del_vmas(vmm);
                free_gpt(vmm);
                del_vmm(vmm);
                return -E_NO_MEM;
            }
            u64 p_off = to_begin - p_va;
            u64 size = PAGE_SIZE - p_off;
            p_va += PAGE_SIZE;
            if (to_end < p_va)
                size -= p_va - to_end;
            memset((void*) page2va(page), 0, PAGE_SIZE);
            to_begin += size;
        }
    }
    
    if (ret || !is_valid) {
        del_vmas(vmm);
        free_gpt(vmm);
        del_vmm(vmm);
        return ret ? ret : -E_INVAL_ELF;
    }

    // build user stack memory
    u32 vm_flags = VMA_READ | VMA_WRITE | VMA_STACK;

    ret = vm_map(vmm, USER_STACK_BEGIN, USER_STACK_SIZE, vm_flags, NULL);
    for (u64 i = 1; !ret && i <= num_stack_pages; i++) {
        u64 addr = USER_STACK_END - i * PAGE_SIZE;
        struct page* page = alloc_page_gpte(vmm->p_gpt, addr, PTE_USER & ~PTE_X);
        if (!page) {
            ret = -E_NO_MEM;
            break;
        }
        memset((void*) page2va(page), 0, PAGE_SIZE);
    }
    if (ret) {
        del_vmas(vmm);
        free_gpt(vmm);
        del_vmm(vmm);
        return ret;
    }

    // 先复制字符串，再一次写入 argc、各字符串的用户地址和末尾 NULL。
    u64 dst = sp + stack_args_size;
    lock_vmm(vmm);
    for (i32 i = 0; i < argc; i++) {
        stack_args[i + 1] = dst;
        if (!copy_to_vmm(vmm, (void*) dst, kargv[i], arg_len[i])) {
            ret = -E_INVAL;
            break;
        }
        dst += arg_len[i];
    }
    if (!ret && !copy_to_vmm(vmm, (void*) sp, stack_args, stack_args_size))
        ret = -E_INVAL;
    unlock_vmm(vmm);
    if (ret) {
        del_vmas(vmm);
        free_gpt(vmm);
        del_vmm(vmm);
        return ret;
    }

    replace_curr_vmm(vmm);
    flush_icache();

    // setup trapframe for user environment
    struct trapframe* tf = g_curr_proc->tf;
    // keep sstatus;
    u64 sstatus = tf->sstatus;
    memset(tf, 0, sizeof(struct trapframe));

    tf->gpr.sp = sp;
    tf->sepc = elf.e_entry;
    tf->sstatus = sstatus & ~(SSTATUS_SPP | SSTATUS_SPIE);

    return 0;
}

// 调用者持有 vmm 锁。只有 kernel_execve() 从没有用户地址空间的内核线程传入内核指针。
static bool copy_exec_data(struct vm_manager* vmm, void* dst, const void* src, u64 len) {
    if (vmm)
        return copy_from_user(vmm, dst, src, len, false);

    u64 addr = (u64) src;
    if (!kernel_access(addr, addr + len))
        return false;
    memcpy(dst, src, len);
    return true;
}

static i32 copy_exec_arg(struct vm_manager* vmm, char* dst, const char* src) {
    u64 remaining = MAX_EXEC_ARG_LEN + 1;
    while (remaining) {
        u64 len = PAGE_SIZE - get_offset((u64) src);
        if (len > remaining)
            len = remaining;
        if (!copy_exec_data(vmm, dst, src, len))
            return -E_INVAL;

        for (u64 i = 0; i < len; i++) {
            if (dst[i] == '\0')
                return 0;
        }
        src += len;
        dst += len;
        remaining -= len;
    }
    return -E_TOO_BIG;
}

// kargv 由调用者清零并释放，只保存内核分配的字符串。
static i32 copy_exec_args(struct vm_manager* vmm, i32 argc, const char* const argv[], char* kargv[]) {
    const char* args[MAX_EXEC_ARG_COUNT + 1];
    u64 size = (argc + 1) * sizeof(*argv);
    if (!copy_exec_data(vmm, args, argv, size))
        return -E_INVAL;
    if (args[argc])
        return -E_INVAL;

    for (i32 i = 0; i < argc; i++) {
        if (!args[i])
            return -E_INVAL;
        kargv[i] = malloc(MAX_EXEC_ARG_LEN + 1);
        if (!kargv[i])
            return -E_NO_MEM;

        i32 ret = copy_exec_arg(vmm, kargv[i], args[i]);
        if (ret)
            return ret;
    }
    return 0;
}

static void free_exec_args(char* kargv[]) {
    for (i32 i = 0; kargv[i]; i++)
        free(kargv[i], MAX_EXEC_ARG_LEN + 1);
}

// 加载失败时保留原映像和文件表，让调用者处理错误。
i32 do_execve(const char* name, u64 len, i64 argc, const char* const argv[]) {
    if (!name || !len || argc < 0 || (argc == 0) != (argv == NULL))
        return -E_INVAL;
    if (len > MAX_FILE_PATH_LEN || argc > MAX_EXEC_ARG_COUNT)
        return -E_TOO_BIG;

    char* path = malloc(len + 1);
    if (!path)
        return -E_NO_MEM;

    char* kargv[MAX_EXEC_ARG_COUNT + 1] = { NULL };
    struct vm_manager* vmm = g_curr_proc->vmm;
    i32 ret = -E_INVAL;
    lock_vmm(vmm);
    if (copy_exec_data(vmm, path, name, len)) {
        path[len] = '\0';
        if (strlen(path) == len)
            ret = argc ? copy_exec_args(vmm, argc, argv, kargv) : 0;
    }
    unlock_vmm(vmm);

    // 保留旧表的引用，直到 exec 成功。只在私有副本中关闭非标准描述符。
    struct file_manager* old_fm = g_curr_proc->fm;
    if (!ret)
        ret = copy_fm(g_curr_proc, 0);
    if (ret) {
        free_exec_args(kargv);
        free(path, len + 1);
        return ret;
    }

    char temp_name[PROC_NAME_LEN] = { 0 };
    u64 name_len = len < PROC_NAME_LEN ? len : PROC_NAME_LEN - 1;
    memcpy(temp_name, path, name_len);

    close_files(g_curr_proc->fm);
    i32 fd = open_file(path, O_RDONLY);
    free(path, len + 1);
    if (fd < 0)
        ret = fd;
    else {
        ret = load_bin(fd, argc, kargv);
        if (close_file(fd))
            WARN("close executable failed.");
    }
    free_exec_args(kargv);

    if (ret) {
        put_fm(g_curr_proc);
        g_curr_proc->fm = old_fm;
        return ret;
    }

    dec_fm_use_count(old_fm);
    memcpy(g_curr_proc->name, temp_name, sizeof(temp_name));
    return 0;
}

// do_yield - ask the scheduler to need_reschedule
i32 do_yield() {
    g_curr_proc->need_reschedule = true;
    return 0;
}

// do_kill - kill process with pid by set this process flags with PROC_FLAG_EXIT
i32 do_kill(i32 pid) {
    struct pcb* proc = get_proc(pid);
    if (!proc || proc == g_init_proc || proc == g_idle_proc)
        return -E_INVAL;
    if (proc->flags & PROC_FLAG_EXIT)
        return -E_KILLED;

    proc->flags |= PROC_FLAG_EXIT;
    if (proc->wait_state & WAIT_INT)
        wakeup_proc(proc);
    return 0;
}

void init_proc() {
    init_list(&g_proc_list);
    for (i32 i = 0; i < HASH_LIST_SIZE; i++)
        init_list(&g_hash_list[i]);
    
    ASSERT(g_idle_proc = alloc_proc());

    g_idle_proc->pid = 0;
    g_idle_proc->state = PROC_RUNNABLE;
    extern u8 boot_stack[];
    g_idle_proc->kernel_stack = (u64) boot_stack;
    g_idle_proc->need_reschedule = true;
    g_idle_proc->fm = init_fm();
    if (!g_idle_proc->fm)
        PANIC("init_fm for idle proc failed.");
    g_idle_proc->fm->use_count++;
    strcpy(g_idle_proc->name, "idle");

    g_num_proc++;
    g_curr_proc = g_idle_proc;

    i32 pid = kernel_proc(init_main, "Garret-OS - init_main arg", 0);
    if (pid <= 0) 
        PANIC("create init_main failed.");
    
    g_init_proc = get_proc(pid);
    strcpy(g_init_proc->name, "init");

    ASSERT(g_idle_proc != NULL && g_idle_proc->pid == 0);
    ASSERT(g_curr_proc != NULL && g_curr_proc->pid == 0);
    ASSERT(g_init_proc != NULL && g_init_proc->pid == 1);
    putstr("init process!\n\n");
}

// run_proc - make process "proc" running on cpu
// NOTE: before call switch, should load base addr of "proc"'s new PDT
void run_proc(struct pcb* proc) {
    if (proc != g_curr_proc) {
        struct pcb* prev = g_curr_proc;
        g_curr_proc = proc;
        bool intr_flag = local_intr_save();
        {
            g_curr_proc = proc;
            write_satp(va2pa((u64) proc->p_gpt));
            flush_tlb();
            switch_proc(&prev->context, &g_curr_proc->context);
        }
        local_intr_restore(intr_flag);
    }
}

void run_idle() {
    while (true)
        if (g_curr_proc->need_reschedule)
            schedule();
}

// set the process's priority (bigger value will get more CPU time)
void set_priority(u64 priority) {
    // 保证 BIG_STRIDE / priority 至少为 1，每次被选中后都能推进 stride。
    if (!priority)
        priority = 1;
    if (priority > BIG_STRIDE)
        priority = BIG_STRIDE;
    putstr("set priority to "); put_u64(priority, 10); putch('\n');
    g_curr_proc->priority = priority;
}

// do_sleep - set current process state to sleep and add timer with "time"
//          - then cal scheduler. if process run again, delete timer first.
i32 do_sleep(u64 time) {
    if (g_curr_proc->flags & PROC_FLAG_EXIT)
        return -E_KILLED;
    if (!time)
        return 0;

    struct timer timer;
    bool intr_flag = local_intr_save();
    {
        timer.proc = g_curr_proc;
        timer.expires = time;
        init_list(&(timer.timer_link));

        g_curr_proc->state = PROC_SLEEPING;
        g_curr_proc->wait_state = WAIT_TIMER;

        add_timer(&timer);
    }
    local_intr_restore(intr_flag);

    schedule();

    del_timer(&timer);
    return 0;
}
