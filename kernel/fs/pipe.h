#ifndef __KERNEL_FS_PIPE_H__
#define __KERNEL_FS_PIPE_H__

#include "defs.h"
#include "list.h"

#define PIPE_BUF_SIZE   512


struct inode;

// 读写端共享环形缓冲区，write_pos - read_pos 是当前可读字节数。
struct pipe {
    u8 buf[PIPE_BUF_SIZE];
    u64 read_pos;
    u64 write_pos;
    bool read_open;
    bool write_open;
    u32 ref_count;          // 仍持有管道的端点 inode 数，dup 和 fork 不增加此计数
    struct list read_wait_queue;
    struct list write_wait_queue;
};

struct pipe_inode {
    struct pipe* pipe;
    bool writable;          // false 为读端，true 为写端
};

// 成功时返回两个已打开的匿名 inode，调用方分别用 close_vfs_file() 释放。
i32 create_pipe(struct inode** read_store, struct inode** write_store);

#endif // __KERNEL_FS_PIPE_H__
