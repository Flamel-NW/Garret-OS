#include "defs.h"

#include "errno.h"
#include "proc.h"
#include "riscv.h"
#include "timer.h"
#include "trap.h"
#include "unistd.h"
#include "sysfile.h"
#include "vfs.h"
#include "file.h"


static i64 sys_exit(u64 arg[]) {
    i32 errno = (i32) arg[0];
    return do_exit(errno);
}

static i64 sys_exec(u64 arg[]) {
    const char* path = (const char*) arg[0];
    u64 len = arg[1];
    i64 argc = (i64) arg[2];
    const char* const* argv = (const char* const*) arg[3];

    return do_execve(path, len, argc, argv);
}

static i64 sys_fork(u64 arg[]) {
    struct trapframe* tf = g_curr_proc->tf;
    u64 stack = tf->gpr.sp;
    return do_fork(stack, tf, 0);
}

static i64 sys_wait(u64 arg[]) {
    i32 pid = (i32) arg[0];
    i32* store = (i32*) arg[1];
    return do_wait(pid, store);
}

static i64 sys_yield(u64 arg[]) {
    return do_yield();
}

static i64 sys_kill(u64 arg[]) {
    i32 pid = (i32) arg[0];
    return do_kill(pid);
}

static i64 sys_getpid(u64 arg[]) {
    return g_curr_proc->pid;
}

static i64 sys_gettime(u64 arg[]) {
    return g_ticks * 10;
}

static i64 sys_set_priority(u64 arg[]) {
    set_priority(arg[0]);
    return 0;
}

static i64 sys_sleep(u64 arg[]) {
    return do_sleep(arg[0]);
}

static i64 sys_open(u64 arg[]) {
    const char* user_path = (const char*) arg[0];
    u32 open_flags = (u32) arg[1];
    return do_open(user_path, open_flags);
}

static i64 sys_close(u64 arg[]) {
    i32 fd = (i32) arg[0];
    return close_file(fd);
}

static i64 sys_read(u64 arg[]) {
    i32 fd = (i32) arg[0];
    void* user_buf = (void*) arg[1];
    u64 len = arg[2];
    return do_read(fd, user_buf, len);
}

static i64 sys_write(u64 arg[]) {
    i32 fd = (i32) arg[0];
    const void* user_buf = (const void*) arg[1];
    u64 len = arg[2];
    return do_write(fd, user_buf, len);
}

static i64 sys_seek(u64 arg[]) {
    i32 fd = (i32) arg[0];
    i64 offset = (i64) arg[1];
    i32 whence = (i32) arg[2];
    return seek_file(fd, offset, whence);
}

static i64 sys_fstat(u64 arg[]) {
    i32 fd = (i32) arg[0];
    struct stat* user_stat = (struct stat*) arg[1];
    return do_fstat(fd, user_stat);
}

static i64 sys_fsync(u64 arg[]) {
    i32 fd = (i32) arg[0];
    return fsync_file(fd);
}

static i64 sys_ftruncate(u64 arg[]) {
    i32 fd = (i32) arg[0];
    i64 len = (i64) arg[1];
    return truncate_file(fd, len);
}

static i64 sys_set_append(u64 arg[]) {
    i32 fd = (i32) arg[0];
    return set_file_append(fd, arg[1] != 0);
}

static i64 sys_chdir(u64 arg[]) {
    const char* user_path = (const char*) arg[0];
    return do_path(user_path, change_dir);
}

static i64 sys_getcwd(u64 arg[]) {
    char* user_buf = (char*) arg[0];
    u64 len = arg[1];
    return do_getcwd(user_buf, len);
}

static i64 sys_mkdir(u64 arg[]) {
    const char* user_path = (const char*) arg[0];
    return do_path(user_path, make_vfs_dir);
}

static i64 sys_rmdir(u64 arg[]) {
    const char* user_path = (const char*) arg[0];
    return do_path(user_path, remove_vfs_dir);
}

static i64 sys_unlink(u64 arg[]) {
    const char* user_path = (const char*) arg[0];
    return do_path(user_path, unlink_vfs_file);
}

static i64 sys_unlink_if_same(u64 arg[]) {
    const char* user_path = (const char*) arg[0];
    i32 fd = (i32) arg[1];
    return do_unlink_if_same(user_path, fd);
}

static i64 sys_link(u64 arg[]) {
    const char* user_old_path = (const char*) arg[0];
    const char* user_new_path = (const char*) arg[1];
    return do_paths(user_old_path, user_new_path, link_vfs_file);
}

static i64 sys_symlink(u64 arg[]) {
    const char* user_target = (const char*) arg[0];
    const char* user_path = (const char*) arg[1];
    return do_paths(user_target, user_path, symlink_vfs_file);
}

static i64 sys_rename(u64 arg[]) {
    const char* user_old_path = (const char*) arg[0];
    const char* user_new_path = (const char*) arg[1];
    return do_paths(user_old_path, user_new_path, rename_vfs_file);
}

static i64 sys_readlink(u64 arg[]) {
    const char* user_path = (const char*) arg[0];
    char* user_buf = (char*) arg[1];
    u64 len = arg[2];
    return do_readlink(user_path, user_buf, len);
}

static i64 sys_get_dir_entry(u64 arg[]) {
    i32 fd = (i32) arg[0];
    struct dirent* user_dirent = (struct dirent*) arg[1];
    return do_get_dir_entry(fd, user_dirent);
}

static i64 sys_dup(u64 arg[]) {
    i32 from_fd = (i32) arg[0];
    i32 to_fd = (i32) arg[1];
    return dup_file(from_fd, to_fd);
}

static i64 sys_pipe(u64 arg[]) {
    i32* user_fds = (i32*) arg[0];
    return do_pipe(user_fds);
}

static i64 (*syscalls[]) (u64 arg[]) = {
    [SYS_EXIT]          = sys_exit,
    [SYS_FORK]          = sys_fork,
    [SYS_WAIT]          = sys_wait,
    [SYS_EXEC]          = sys_exec,
    [SYS_YIELD]         = sys_yield,
    [SYS_KILL]          = sys_kill,
    [SYS_GETPID]        = sys_getpid,
    [SYS_GETTIME]       = sys_gettime,
    [SYS_SET_PRIORITY]  = sys_set_priority,
    [SYS_SLEEP]         = sys_sleep,
    [SYS_OPEN]          = sys_open,
    [SYS_CLOSE]         = sys_close,
    [SYS_READ]          = sys_read,
    [SYS_WRITE]         = sys_write,
    [SYS_SEEK]          = sys_seek,
    [SYS_FSTAT]         = sys_fstat,
    [SYS_FSYNC]         = sys_fsync,
    [SYS_FTRUNCATE]     = sys_ftruncate,
    [SYS_SET_APPEND]    = sys_set_append,
    [SYS_CHDIR]         = sys_chdir,
    [SYS_GETCWD]        = sys_getcwd,
    [SYS_UNLINK]        = sys_unlink,
    [SYS_LINK]          = sys_link,
    [SYS_SYMLINK]       = sys_symlink,
    [SYS_READLINK]      = sys_readlink,
    [SYS_MKDIR]         = sys_mkdir,
    [SYS_RMDIR]         = sys_rmdir,
    [SYS_GET_DIR_ENTRY] = sys_get_dir_entry,
    [SYS_RENAME]        = sys_rename,
    [SYS_DUP]           = sys_dup,
    [SYS_PIPE]          = sys_pipe,
    [SYS_UNLINK_IF_SAME] = sys_unlink_if_same,
};

void syscall() {
    struct trapframe* tf = g_curr_proc->tf;
    // 保留完整的调用号，避免截断高 32 位后误匹配合法表项。
    u64 num = tf->gpr.a0;
    u64 num_syscalls = sizeof(syscalls) / sizeof(syscalls[0]);
    if (num < num_syscalls && syscalls[num]) {
        u64 arg[5];
        arg[0] = tf->gpr.a1;
        arg[1] = tf->gpr.a2;
        arg[2] = tf->gpr.a3;
        arg[3] = tf->gpr.a4;
        arg[4] = tf->gpr.a5;
        tf->gpr.a0 = syscalls[num](arg);
        return;
    }

    if (!(tf->sstatus & SSTATUS_SPP)) {
        tf->gpr.a0 = -E_UNIMP;
        return;
    }

    print_trapframe(tf);
    putstr("undefined syscall "); put_u64(num, 10);
    putstr(", pid = "); put_i64(g_curr_proc->pid, 10);
    putstr(", name = "); putstr(g_curr_proc->name); putstr(".\n");
    PANIC("");
}
