#include "syscall.h"
#include "stdio.h"
#include "unistd.h"


static inline i64 syscall(u64 num, u64 arg0, u64 arg1, u64 arg2,
        u64 arg3, u64 arg4) {
    register u64 a0 __asm__ ("a0") = num;
    register u64 a1 __asm__ ("a1") = arg0;
    register u64 a2 __asm__ ("a2") = arg1;
    register u64 a3 __asm__ ("a3") = arg2;
    register u64 a4 __asm__ ("a4") = arg3;
    register u64 a5 __asm__ ("a5") = arg4;

    __asm__ volatile ("ecall"
        : "+r" (a0)
        : "r" (a1), "r" (a2), "r" (a3), "r" (a4), "r" (a5)
        : "memory");

    return (i64) a0;
}

i32 sys_yield() {
    return syscall(SYS_YIELD, 0, 0, 0, 0, 0);
}

i32 sys_exit(i32 status) {
    i32 ret = syscall(SYS_EXIT, status, 0, 0, 0, 0);
    puterr("BUG: exit failed.\n");
    while (true)
        continue;
    return ret;
}

i32 sys_exec(const char* path, u64 len, i32 argc, const char* const argv[]) {
    return syscall(SYS_EXEC, (u64) path, len, (u64) argc, (u64) argv, 0);
}

i32 sys_fork() {
    return syscall(SYS_FORK, 0, 0, 0, 0, 0);
}

i32 sys_wait(i32 pid, i32* wait_status) {
    return syscall(SYS_WAIT, pid, (u64) wait_status, 0, 0, 0);
}

i32 sys_getpid() {
    return syscall(SYS_GETPID, 0, 0, 0, 0, 0);
}

i32 sys_kill(i32 pid) {
    return syscall(SYS_KILL, pid, 0, 0, 0, 0);
}

u64 sys_gettime(void) {
    return syscall(SYS_GETTIME, 0, 0, 0, 0, 0);
}

void sys_set_priority(u64 priority) {
    syscall(SYS_SET_PRIORITY, priority, 0, 0, 0, 0);
}

i32 sys_sleep(u64 time) {
    return syscall(SYS_SLEEP, time, 0, 0, 0, 0);
}

i32 sys_open(const char* path, u32 open_flags) {
    return syscall(SYS_OPEN, (u64) path, open_flags, 0, 0, 0);
}

i32 sys_close(i32 fd) {
    return syscall(SYS_CLOSE, fd, 0, 0, 0, 0);
}

i32 sys_read(i32 fd, void* buf, u64 len) {
    return syscall(SYS_READ, fd, (u64) buf, len, 0, 0);
}

i32 sys_write(i32 fd, const void* buf, u64 len) {
    return syscall(SYS_WRITE, fd, (u64) buf, len, 0, 0);
}

i32 sys_seek(i32 fd, i64 offset, i32 whence) {
    return syscall(SYS_SEEK, fd, offset, whence, 0, 0);
}

i32 sys_fstat(i32 fd, struct stat* stat) {
    return syscall(SYS_FSTAT, fd, (u64) stat, 0, 0, 0);
}

i32 sys_fsync(i32 fd) {
    return syscall(SYS_FSYNC, fd, 0, 0, 0, 0);
}

i32 sys_ftruncate(i32 fd, i64 len) {
    return syscall(SYS_FTRUNCATE, fd, (u64) len, 0, 0, 0);
}

i32 sys_set_append(i32 fd, bool append) {
    return syscall(SYS_SET_APPEND, fd, append, 0, 0, 0);
}

i32 sys_chdir(const char* path) {
    return syscall(SYS_CHDIR, (u64) path, 0, 0, 0, 0);
}

i32 sys_getcwd(char* buf, u64 len) {
    return syscall(SYS_GETCWD, (u64) buf, len, 0, 0, 0);
}

i32 sys_mkdir(const char* path) {
    return syscall(SYS_MKDIR, (u64) path, 0, 0, 0, 0);
}

i32 sys_rmdir(const char* path) {
    return syscall(SYS_RMDIR, (u64) path, 0, 0, 0, 0);
}

i32 sys_unlink(const char* path) {
    return syscall(SYS_UNLINK, (u64) path, 0, 0, 0, 0);
}

i32 sys_unlink_if_same(const char* path, i32 fd) {
    return syscall(SYS_UNLINK_IF_SAME, (u64) path, (u64) fd, 0, 0, 0);
}

i32 sys_rename(const char* old_path, const char* new_path) {
    return syscall(SYS_RENAME, (u64) old_path, (u64) new_path, 0, 0, 0);
}

i32 sys_link(const char* old_path, const char* new_path) {
    return syscall(SYS_LINK, (u64) old_path, (u64) new_path, 0, 0, 0);
}

i32 sys_symlink(const char* target, const char* path) {
    return syscall(SYS_SYMLINK, (u64) target, (u64) path, 0, 0, 0);
}

i32 sys_readlink(const char* path, char* buf, u64 len) {
    return syscall(SYS_READLINK, (u64) path, (u64) buf, len, 0, 0);
}

i32 sys_get_dir_entry(i32 fd, struct dirent* dirent) {
    return syscall(SYS_GET_DIR_ENTRY, fd, (u64) dirent, 0, 0, 0);
}

i32 sys_dup(i32 from_fd, i32 to_fd) {
    return syscall(SYS_DUP, from_fd, to_fd, 0, 0, 0);
}

i32 sys_pipe(i32 fds[2]) {
    return syscall(SYS_PIPE, (u64) fds, 0, 0, 0, 0);
}
