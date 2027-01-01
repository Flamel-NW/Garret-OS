#include "vmm.h"

#include "assert.h"
#include "list.h"
#include "pmm.h"
#include "defs.h"
#include "errno.h"
#include "memlayout.h"
#include "page.h"
#include "riscv.h"
#include "stdio.h"
#include "stdlib.h"
#include "swap.h"
#include "string.h"


struct vm_manager* g_test_vmm;

volatile u32 g_num_page_fault = 0;

static void test_vma_struct();
static void test_page_fault();

// init_vmm - alloc a vm_manager & initialize it
struct vm_manager* init_vmm() {
    struct vm_manager* vmm = malloc(sizeof(struct vm_manager));
    if (vmm) {
        init_list(&vmm->vma_list);
        vmm->vma_curr = NULL;
        vmm->p_gpt = NULL;
        vmm->vma_count = 0;

        if (g_swap_init_flag)
            swap_init_vmm(vmm);
        else
            init_list(&vmm->pra_list);

        vmm->use_count = 0;
        init_sem(&(vmm->sem), 1);
    }
    return vmm;
}

// del_vmm - free vmm and vmm internal fields
void del_vmm(struct vm_manager* vmm) {
    struct list* head = &vmm->vma_list;
    while (!list_empty(head)) {
        struct list* list = head->next;
        del_list(list);
        free(LIST2VMA(list_link, list), sizeof(struct vm_area));
    }
    free(vmm, sizeof(struct vm_manager));
}

// 两个启动自测独占 g_bpt[0]，测试地址都在第一张末级页表内。
void del_test_vmm(struct vm_manager* vmm) {
    ASSERT(vmm != NULL && vmm == g_test_vmm);
    ASSERT(vmm->p_gpt == g_bpt && vmm->vma_count == 1);
    struct vm_area* vma = LIST2VMA(list_link, vmm->vma_list.next);
    ASSERT(vma->vm_end <= MP_SIZE);

    g_test_vmm = NULL;
    while (!list_empty(&vmm->pra_list)) {
        struct page* page = LIST2PAGE(pra_link, vmm->pra_list.next);
        swap_set_unswappable(vmm, page);
    }

    // del_page() 只回收驻留页，已换出的页表项没有对应的物理页。
    for (u64 addr = vma->vm_start; addr < vma->vm_end; addr += PAGE_SIZE)
        del_page(g_bpt, addr);

    free_test_page_table();
    vmm->p_gpt = NULL;
    del_vmm(vmm);
}

i32 vm_map(struct vm_manager* vmm, u64 addr, u64 len, u32 vm_flags, struct vm_area** vma_store) {
    if (!len || addr < USER_BEGIN || addr >= USER_END || len > USER_END - addr)
        return -E_INVAL;

    u64 start = rounddown(addr, PAGE_SIZE);
    u64 end = roundup(addr + len, PAGE_SIZE);
    ASSERT(vmm != NULL);

    // 起点可能落在空洞中，仍需检查新区间是否跨入后面的映射。
    struct list* list = &vmm->vma_list;
    while ((list = list->next) != &vmm->vma_list) {
        struct vm_area* curr = LIST2VMA(list_link, list);
        if (curr->vm_start >= end)
            break;
        if (curr->vm_end > start)
            return -E_INVAL;
    }

    struct vm_area* vma = init_vma(start, end, vm_flags);
    if (!vma)
        return -E_NO_MEM;

    add_vma(vmm, vma);
    if (vma_store)
        *vma_store = vma;

    return 0;
}

i32 dup_vmm(struct vm_manager* from, struct vm_manager* to) {
    ASSERT(to != NULL && from != NULL);
    struct list* list = &from->vma_list;
    while ((list = list->prev) != &from->vma_list) {
        struct vm_area* vma = LIST2VMA(list_link, list);
        struct vm_area* new_vma = init_vma(vma->vm_start, vma->vm_end, vma->vm_flags);
        if (!new_vma)
            return -E_NO_MEM;

        add_vma(to, new_vma);
        if (copy_range(from->p_gpt, to->p_gpt, vma->vm_start, vma->vm_end))
            return -E_NO_MEM;
    }
    return 0;
}

// cleanup all vm_areas in the vmm
void del_vmas(struct vm_manager* vmm) {
    ASSERT(vmm != NULL && vmm->use_count == 0);
    pte_t* p_gpt = vmm->p_gpt;
    struct list* list = &vmm->vma_list;
    while ((list = list->next) != &vmm->vma_list) {
        struct vm_area* vma = LIST2VMA(list_link, list);
        del_range(p_gpt, vma->vm_start, vma->vm_end);
    }
    free_range(p_gpt, USER_BEGIN, USER_END);
}

struct vm_area* init_vma(u64 vm_start, u64 vm_end, u32 vm_flags) {
    struct vm_area* vma = malloc(sizeof(struct vm_area));
    if (vma) {
        vma->vm_start = vm_start;
        vma->vm_end = vm_end;
        vma->vm_flags = vm_flags;
    }
    return vma;
}

struct vm_area *find_vma(struct vm_manager *vmm, u64 addr) {
    struct vm_area* vma = NULL;
    if (vmm) {
        vma = vmm->vma_curr;
        if (!(vma && vma->vm_start <= addr && vma->vm_end > addr)) {
            bool is_found = false;
            struct list* list = &(vmm->vma_list);
            while ((list = list->next) != &(vmm->vma_list)) {
                vma = LIST2VMA(list_link, list);
                if (vma->vm_start <= addr && vma->vm_end > addr) {
                    is_found = true;
                    break;
                }
            }
            if (!is_found)
                vma = NULL;
        }
        if (vma)
            vmm->vma_curr = vma;
    }
    return vma;
}

static inline void test_vma_overlap(struct vm_area* vma_prev, struct vm_area* vma_next) {
    ASSERT(vma_prev->vm_start < vma_prev->vm_end);
    ASSERT(vma_prev->vm_end <= vma_next->vm_start);
    ASSERT(vma_next->vm_start < vma_next->vm_end);
}

// add_vma - insert vma in vmm's vma_list
void add_vma(struct vm_manager* vmm, struct vm_area* vma) {
    ASSERT(vma->vm_start < vma->vm_end);
    struct list* list = &vmm->vma_list;
    while ((list = list->next) != &vmm->vma_list &&
            ((LIST2VMA(list_link, list))->vm_start < vma->vm_start)) 
        continue;

    if (list->prev != &vmm->vma_list)
        test_vma_overlap(LIST2VMA(list_link, list->prev), vma);
    if (list != &vmm->vma_list)
        test_vma_overlap(vma, LIST2VMA(list_link, list));

    vma->vmm = vmm;
    add_list(list->prev, list, &vma->list_link);
    vmm->vma_count++;
}

void test_vmm() {
    u64 num_free_pages = count_free_pages();
    test_vma_struct();
    test_page_fault();

    ASSERT(num_free_pages == count_free_pages());

    putstr("test_vmm succeed!\n\n");
}

// 用户栈向低地址增长，栈 VMA 的最低一页始终留作保护页。
static inline bool check_stack_guard_page(const struct vm_area* vma, u64 addr) {
    return (vma->vm_flags & VMA_STACK) && addr - vma->vm_start < PAGE_SIZE;
}

i32 handle_page_fault(struct vm_manager* vmm, u64 scause, u64 addr) {
    // try to find a vma which include addr
    struct vm_area* vma = find_vma(vmm, addr);

    g_num_page_fault++;
    // If the addr is in the range of a vmm's vma
    if (!vma || vma->vm_start > addr) {
        putstr("invalid addr 0x"); put_u64(addr, 16);
        putstr(", and can not find it in vma\n");
        return -E_INVAL;
    }

    // 先检查本次访问的权限，避免为非法访问分配页表或换入页面。
    u32 vm_flags;
    switch (scause) {
        case SCAUSE_LPF:
            vm_flags = VMA_READ;
            break;
        case SCAUSE_SPF:
            vm_flags = VMA_WRITE;
            break;
        case SCAUSE_IPF:
            vm_flags = VMA_EXEC;
            break;
        default:
            return -E_INVAL;
    }
    if (!(vma->vm_flags & vm_flags) || check_stack_guard_page(vma, addr))
        return -E_INVAL;

    // 启动自测使用内核页表，只有进程的映射需要允许用户态访问。
    u32 pte_flags = vmm == g_test_vmm ? 0 : PTE_U;
    if (vma->vm_flags & VMA_READ)
        pte_flags |= PTE_R;
    // Sv39 不允许只写不可读的页表项。
    if (vma->vm_flags & VMA_WRITE)
        pte_flags |= PTE_R | PTE_W;
    if (vma->vm_flags & VMA_EXEC)
        pte_flags |= PTE_X;
    addr = rounddown(addr, PAGE_SIZE);

    pte_t* p_pte = get_pte(vmm->p_gpt, addr, true);
    if (!p_pte)
        return -E_NO_MEM;

    pte_t pte = *p_pte;
    if (!pte) {
        struct page* page = alloc_page_gpte(vmm->p_gpt, addr, pte_flags);
        if (!page) {
            WARN("alloc_page_gpte fail");
            return -E_NO_MEM;
        }
        memset((void*) page2va(page), 0, PAGE_SIZE);
        if (pte_flags & PTE_X)
            flush_icache();
        return 0;
    }

    // 已有映射上的缺页不能通过换入解决，保留原页和权限。
    if (pte & PTE_V)
        return -E_INVAL;

    // swap_out() 用虚拟页号作为槽号，换入前核对编码和设备范围。
    u64 offset = pte >> SWAP_SHIFT;
    if (!g_swap_init_flag || pte != addr2swap(addr) ||
            offset >= count_ide_sects(DEV_SWAP) / PAGE_SECT || offset > UINT32_MAX / PAGE_SECT)
        return -E_SWAP_FAULT;

    struct page* page = NULL;
    swap_in(vmm, addr, &page);
    i32 ret = add_page(vmm->p_gpt, page, addr, pte_flags);
    if (ret) {
        free_page(page);
        return ret;
    }
    page->pra_addr = addr;
    swap_set_swappable(vmm, page);
    if (pte_flags & PTE_X)
        flush_icache();
    return 0;
}

static void test_vma_struct() {
    u64 num_free_pages = count_free_pages();

    struct vm_manager* vmm = init_vmm();
    ASSERT(vmm != NULL);

    i32 step1 = 10;
    i32 step2 = step1 * 10;

    for (i32 i = step1; i >= 1; i--) {
        struct vm_area* vma = init_vma(i * 5, i * 5 + 2, 0);
        ASSERT(vma != NULL);
        add_vma(vmm, vma);
    }

    for (i32 i = step1 + 1; i <= step2; i++) {
        struct vm_area* vma = init_vma(i * 5, i * 5 + 2, 0);
        ASSERT(vma != NULL);
        add_vma(vmm, vma);
    }

    struct list* list = vmm->vma_list.next;

    for (i32 i = 1; i <= step2; i++) {
        ASSERT(list != &vmm->vma_list);
        struct vm_area* vma = LIST2VMA(list_link, list);
        ASSERT(vma->vm_start == i * 5 && vma->vm_end == i * 5 + 2);
        list = list->next;
    }

    for (i32 i = 5; i <= 5 * step2; i += 5) {
        struct vm_area *vma1 = find_vma(vmm, i);
        ASSERT(vma1 != NULL);
        struct vm_area *vma2 = find_vma(vmm, i+1);
        ASSERT(vma2 != NULL);
        struct vm_area *vma3 = find_vma(vmm, i+2);
        ASSERT(vma3 == NULL);
        struct vm_area *vma4 = find_vma(vmm, i+3);
        ASSERT(vma4 == NULL);
        struct vm_area *vma5 = find_vma(vmm, i+4);
        ASSERT(vma5 == NULL);

        ASSERT(vma1->vm_start == i  && vma1->vm_end == i  + 2);
        ASSERT(vma2->vm_start == i  && vma2->vm_end == i  + 2);
    }

    for (i32 i = 4; i >= 0; i--) {
        struct vm_area *vma_below_5= find_vma(vmm,i);
        if (vma_below_5) {
           putstr("vma_below_5: i 0x"); put_i64(i, 16);
           putstr(", start 0x"); put_u64(vma_below_5->vm_start, 16);
           putstr(", end 0x"); put_u64(vma_below_5->vm_end, 16);
           putch('\n');
        }
        ASSERT(vma_below_5 == NULL);
    }

    del_vmm(vmm);

    ASSERT(num_free_pages == count_free_pages());

    putstr("test_vma_struct() succeed!\n\n");
}

// test_page_fault - test correctness of page_fault handler
static void test_page_fault() {
	// char *name = "test_page_fault";
    u64 num_free_pages = count_free_pages();

    g_test_vmm = init_vmm();

    ASSERT(g_test_vmm != NULL);
    struct vm_manager *vmm = g_test_vmm;
    pte_t* p_gpt = vmm->p_gpt = g_bpt;
    ASSERT(p_gpt[0] == 0);

    struct vm_area *vma = init_vma(0, MP_SIZE, VMA_WRITE);

    ASSERT(vma != NULL);

    add_vma(vmm, vma);

    u64 addr = 0x100;
    ASSERT(find_vma(vmm, addr) == vma);

    i32 sum = 0;
    for (i32 i = 0; i < 100; i++) {
        *(char *)(addr + i) = i;
        sum += i;
    }
    for (i32 i = 0; i < 100; i++) {
        sum -= *(char *)(addr + i);
    }
    ASSERT(sum == 0);

    del_test_vmm(vmm);
    ASSERT(g_bpt[0] == 0);
    ASSERT(num_free_pages == count_free_pages());

    putstr("\ntest_page_fault() succeed!\n\n");
}

bool check_vmm(struct vm_manager* vmm, u64 addr, u64 len, bool write) {
    if (vmm) {
        if (!user_access(addr, addr + len))
            return false;
        struct vm_area* vma;
        u64 begin = addr;
        u64 end = addr + len;
        while (begin < end) {
            if (!(vma = find_vma(vmm, begin)) ||
                    begin < vma->vm_start ||
                    !(vma->vm_flags & (write ? VMA_WRITE : VMA_READ)) ||
                    check_stack_guard_page(vma, begin))
                return false;
            begin = vma->vm_end;
        }
        return true;
    } else {
        return kernel_access(addr, addr + len);
    }
}

// 调用者持有 vmm 锁。返回的页仅供锁内复制使用，不增加引用计数。
struct page* get_user_page(struct vm_manager* vmm, u64 addr, bool write) {
    if (!vmm || !vmm->p_gpt || !check_vmm(vmm, addr, 1, write))
        return NULL;

    // 只为缺失的映射补页，不能通过补页放宽已有映射的权限。
    pte_t* p_pte = get_pte(vmm->p_gpt, addr, false);
    if (!p_pte || !(*p_pte & PTE_V)) {
        if (handle_page_fault(vmm, write ? SCAUSE_SPF : SCAUSE_LPF, addr))
            return NULL;
        p_pte = get_pte(vmm->p_gpt, addr, false);
    }

    // Sv39 的可写页也必须可读。
    u32 flags = PTE_V | PTE_U | PTE_R;
    if (write)
        flags |= PTE_W;
    if (!p_pte || (*p_pte & flags) != flags)
        return NULL;

    // 只有物理页分配器管理的页才能通过 page2va() 访问。
    ppn_t ppn = pte2ppn(*p_pte);
    ppn_t first_ppn = g_num_qemu_pages + g_num_kernel_pages;
    if (ppn < first_ppn || ppn >= first_ppn + g_num_free_pages)
        return NULL;
    return pte2page(*p_pte);
}

// 两个方向都先检查整个用户区间。逐页复制中途失败时，已复制的部分不回滚。
bool copy_from_user(struct vm_manager* vmm, void* dst, const void* src, u64 len, bool writable) {
    if (!len)
        return true;
    if (!vmm || !g_curr_proc || vmm != g_curr_proc->vmm || !dst)
        return false;

    u64 addr = (u64) src;
    if (!check_vmm(vmm, addr, len, false))
        return false;
    if (writable && !check_vmm(vmm, addr, len, true))
        return false;

    u8* buf = dst;
    while (len) {
        struct page* page = get_user_page(vmm, addr, writable);
        if (!page)
            return false;

        u64 offset = get_offset(addr);
        u64 size = PAGE_SIZE - offset;
        if (size > len)
            size = len;
        memcpy(buf, (const void*) (page2va(page) + offset), size);
        buf += size;
        addr += size;
        len -= size;
    }
    return true;
}

bool copy_to_user(struct vm_manager* vmm, void* dst, const void* src, u64 len) {
    if (!len)
        return true;
    if (!g_curr_proc || vmm != g_curr_proc->vmm)
        return false;
    return copy_to_vmm(vmm, dst, src, len);
}

bool copy_to_vmm(struct vm_manager* vmm, void* dst, const void* src, u64 len) {
    if (!len)
        return true;
    if (!vmm || !src)
        return false;

    u64 addr = (u64) dst;
    if (!check_vmm(vmm, addr, len, true))
        return false;

    const u8* buf = src;
    while (len) {
        struct page* page = get_user_page(vmm, addr, true);
        if (!page)
            return false;

        u64 offset = get_offset(addr);
        u64 size = PAGE_SIZE - offset;
        if (size > len)
            size = len;
        memcpy((void*) (page2va(page) + offset), buf, size);
        buf += size;
        addr += size;
        len -= size;
    }
    return true;
}
