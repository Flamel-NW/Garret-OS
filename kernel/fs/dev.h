#ifndef __KERNEL_FS_DEV_H__
#define __KERNEL_FS_DEV_H__

#include "defs.h"

#define IOCTL_FLUSH     1       // 等待此前的块设备写入持久化

struct inode;
struct iobuf;

struct device {
    u64 num_blocks;         // total number of blocks
    u64 block_size;         // bytes per block

    i32 (*open) (struct device* dev, u32 open_flags);
    i32 (*close) (struct device* dev);
    i32 (*io) (struct device* dev, struct iobuf* iob, bool write);
    i32 (*ioctl) (struct device* dev, i32 op, void* data);
};

static inline i32 open_dev(struct device* dev, u32 open_flags) {
    return dev->open(dev, open_flags);
}

static inline i32 close_dev(struct device* dev) {
    return dev->close(dev);
}

static inline i32 io_dev(struct device* dev, struct iobuf* iob, bool write) {
    return dev->io(dev, iob, write);
}

static inline i32 ioctl_dev(struct device* dev, i32 op, void* data) {
    return dev->ioctl(dev, op, data);
}

void write_dev_stdin(char c);
void init_dev_stdin();
void init_dev_stdout();
void init_dev_disk();
struct inode* init_dev_inode();

#endif // __KERNEL_FS_DEV_H__
