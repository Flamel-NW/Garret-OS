#ifndef __USER_LIB_SYSCALL_H__
#define __USER_LIB_SYSCALL_H__

#include "defs.h"


struct stat;
struct dirent;

i32 sys_yield();
i32 sys_exit(i32 status);
// len 不含路径末尾的 '\0'。仅按路径执行时传入 argc = 0、argv = NULL。
// 传参时 argc 包含程序名 argv[0]，argv[argc] 为 NULL。
i32 sys_exec(const char* path, u64 len, i32 argc, const char* const argv[]);
i32 sys_fork();
i32 sys_wait(i32 pid, i32* wait_status);
i32 sys_getpid();
i32 sys_kill(i32 pid);
u64 sys_gettime(void);
void sys_set_priority(u64 priority);
i32 sys_sleep(u64 time);

i32 sys_open(const char* path, u32 open_flags);
i32 sys_close(i32 fd);
i32 sys_read(i32 fd, void* buf, u64 len);
i32 sys_write(i32 fd, const void* buf, u64 len);
i32 sys_seek(i32 fd, i64 offset, i32 whence);
i32 sys_fstat(i32 fd, struct stat* stat);
i32 sys_fsync(i32 fd);
i32 sys_ftruncate(i32 fd, i64 len);
// 仅改变可写普通文件的追加标志，保留当前偏移和其他描述符的状态。
i32 sys_set_append(i32 fd, bool append);
i32 sys_chdir(const char* path);
i32 sys_getcwd(char* buf, u64 len);
i32 sys_mkdir(const char* path);
i32 sys_rmdir(const char* path);
i32 sys_unlink(const char* path);
// 仅当末级目录项仍指向 fd 打开的文件时删除，否则返回 -E_NOENT。
i32 sys_unlink_if_same(const char* path, i32 fd);
i32 sys_rename(const char* old_path, const char* new_path);
i32 sys_link(const char* old_path, const char* new_path);
i32 sys_symlink(const char* target, const char* path);
// 返回实际复制的字节数，缓冲区不足时截短，不追加 '\0'。
i32 sys_readlink(const char* path, char* buf, u64 len);
i32 sys_get_dir_entry(i32 fd, struct dirent* dirent);
i32 sys_dup(i32 from_fd, i32 to_fd);
// 成功返回 0，fds[0] 为读端，fds[1] 为写端。
i32 sys_pipe(i32 fds[2]);

#endif // __USER_LIB_SYSCALL_H__
