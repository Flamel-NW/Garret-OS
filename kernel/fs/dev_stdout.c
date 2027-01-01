#include "dev.h"

#include "assert.h"
#include "errno.h"
#include "inode.h"
#include "iobuf.h"
#include "stdio.h"
#include "unistd.h"
#include "vfs.h"


static i32 stdout_open(struct device* dev, u32 open_flags) {
    return open_flags == O_WRONLY ? 0 : -E_INVAL;
}

static i32 stdout_close(struct device* dev) {
    return 0;
}

static i32 stdout_io(struct device* dev, struct iobuf* iob, bool write) {
    if (!dev || !iob || !write)
        return -E_INVAL;

    u64 len = iob->remaining;
    if ((len && !iob->base) || len > UINT64_MAX - iob->offset)
        return -E_INVAL;

    for (u64 i = 0; i < len; i++)
        putch(iob->base[i]);

    skip_iobuf(iob, len);
    return 0;
}

static i32 stdout_ioctl(struct device* dev, i32 op, void* data) {
    return -E_INVAL;
}

static void init_stdout_device(struct device* dev) {
    dev->num_blocks = 0;
    dev->block_size = 1;
    dev->open = stdout_open;
    dev->close = stdout_close;
    dev->io = stdout_io;
    dev->ioctl = stdout_ioctl;
}

void init_dev_stdout() {
    struct inode* node = init_dev_inode();
    if (!node)
        PANIC("init stdout inode failed.");

    init_stdout_device(inode2dev(node));

    if (add_vfs_dev("stdout", node, false))
        PANIC("add stdout to VFS failed.");
}
