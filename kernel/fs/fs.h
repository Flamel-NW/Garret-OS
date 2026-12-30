#ifndef __KERNEL_FS_FS_H__
#define __KERNEL_FS_FS_H__

#include "defs.h"

#include "sem.h"
#include "file.h"
#include "memlayout.h"

#define FS_SFS          0
#define FD_BUF_SIZE     (PAGE_SIZE - sizeof(struct file_manager))
#define MAX_FD_COUNT    (FD_BUF_SIZE / sizeof(struct file))


struct inode;

struct fs {
    u32 type;           // filesystem type

    i32 (*sync) (struct fs* fs);
    struct inode* (*get_root) (struct fs* fs);
    i32 (*unmount) (struct fs* fs);
    void (*cleanup) (struct fs* fs);
};

struct file_manager {
    struct inode* curr_dir;     // current working directory
    struct file* fd_array;      // file descriptor table
    u32 use_count;              // number of processes sharing this table
    struct semaphore sem;       // protect curr_dir and fd_array
};

void init_fs();
struct fs* alloc_fs(u32 type);

struct file_manager* init_fm();
void del_fm(struct file_manager* fm);
void close_files(struct file_manager* fm);
i32 dup_fm(struct file_manager* from, struct file_manager* to);

#endif // __KERNEL_FS_FS_H__