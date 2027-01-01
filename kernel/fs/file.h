#ifndef __KERNEL_FS_FILE_H__
#define __KERNEL_FS_FILE_H__

#include "defs.h"

#define FD_NONE         0   // free slot
#define FD_INIT         1   // reserved, not yet open
#define FD_OPENED       2   // open for use
#define FD_CLOSED       3   // closed, pending release


struct inode;
struct stat;
struct dirent;

struct file {
    u32 state;
    bool readable;
    bool writable;
    bool append;
    i32 fd;                 // index in fd_array
    u32 open_count;         // open descriptor and active operations
    i64 offset;             // current byte offset
    struct inode* node;
};

void init_fd_array(struct file* fd_array);

void open_fd_entry(struct file* file);
void close_fd_entry(struct file* file);
i32 dup_fd_entry(struct file* from, struct file* to);

bool check_fd_access(i32 fd, bool readable, bool writable);

i32 open_file(char* path, u32 open_flags);
i32 open_pipe(i32 fds[2]);
i32 close_file(i32 fd);
i32 read_file(i32 fd, void* base, u64 len, u64* copied);
i32 write_file(i32 fd, void* base, u64 len, u64* copied);

// 分段写入共用一次文件引用，非管道还持有 inode 写锁，所有分段结束后统一释放。
i32 acquire_file_write(i32 fd, struct file** file_store);
i32 write_fd_entry(struct file* file, void* base, u64 len, u64* copied);
void release_file_write(struct file* file);

i32 seek_file(i32 fd, i64 offset, i32 whence);
i32 fstat_file(i32 fd, struct stat* stat);
i32 fsync_file(i32 fd);
i32 truncate_file(i32 fd, i64 len);
i32 set_file_append(i32 fd, bool append);
i32 unlink_file_if_same(char* path, i32 fd);

i32 get_file_dir_entry(i32 fd, struct dirent* dirent);

i32 dup_file(i32 from_fd, i32 to_fd);

#endif // __KERNEL_FS_FILE_H__
