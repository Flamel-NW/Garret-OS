#ifndef __KERNEL_FS_SYSFILE_H__
#define __KERNEL_FS_SYSFILE_H__

#include "defs.h"


struct stat;
struct dirent;

i32 do_open(const char* user_path, u32 open_flags);
i32 do_pipe(i32 user_fds[2]);
i32 do_paths(const char* user_target, const char* user_path, i32 (*op)(char*, char*));
i32 do_readlink(const char* user_path, char* user_buf, u64 len);
i32 do_path(const char* user_path, i32 (*op)(char* path));
i32 do_unlink_if_same(const char* user_path, i32 fd);
i32 do_read(i32 fd, void* user_buf, u64 len);
i32 do_write(i32 fd, const void* user_buf, u64 len);
i32 do_fstat(i32 fd, struct stat* user_stat);

i32 do_getcwd(char* user_buf, u64 len);
i32 do_get_dir_entry(i32 fd, struct dirent* user_dirent);

#endif // __KERNEL_FS_SYSFILE_H__
