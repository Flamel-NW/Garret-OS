#include "dev.h"

#include "errno.h"
#include "inode.h"
#include "unistd.h"
#include "stat.h"
#include "string.h"
#include "assert.h"


static i32 dev_open(struct inode* node, u32 open_flags) {
    if (open_flags & (O_CREATE | O_TRUNC | O_EXCL | O_APPEND))
        return -E_INVAL;

    struct device* dev = inode2dev(node);
    return open_dev(dev, open_flags);
}

static i32 dev_close(struct inode* node) {
    struct device* dev = inode2dev(node);
    return close_dev(dev);
}

static i32 dev_read(struct inode* node, struct iobuf* iob) {
    struct device* dev = inode2dev(node);
    return io_dev(dev, iob, false);
}

static i32 dev_write(struct inode* node, struct iobuf* iob) {
    struct device* dev = inode2dev(node);
    return io_dev(dev, iob, true);
}

static i32 dev_ioctl(struct inode* node, i32 op, void* data) {
    struct device* dev = inode2dev(node);
    return ioctl_dev(dev, op, data);
}

static i32 dev_fstat(struct inode* node, struct stat* stat) {
    memset(stat, 0, sizeof(struct stat));

    i32 ret = get_inode_type(node, &stat->st_mode);
    if (ret)
        return ret;

    struct device* dev = inode2dev(node);
    stat->st_nlinks = 1;
    stat->st_blocks = dev->num_blocks;
    stat->st_size = stat->st_blocks * dev->block_size;
    return 0;
}

static i32 dev_get_type(struct inode* node, u32* type_store) {
    struct device* dev = inode2dev(node);
    *type_store = dev->num_blocks > 0 ? S_IFBLK : S_IFCHR;
    return 0;
}

static i32 dev_try_seek(struct inode* node, i64 offset) {
    struct device* dev = inode2dev(node);
    if (!dev->num_blocks || offset < 0)
        return -E_INVAL;

    ASSERT(dev->block_size > 0);
    if (offset % dev->block_size || offset / dev->block_size >= dev->num_blocks)
        return -E_INVAL;

    return 0;
}

static i32 dev_lookup(struct inode* node, char* path, struct inode** node_store) {
    if (*path != '\0')
        return -E_NOENT;

    if (!inc_inode_ref_count(node))
        return -E_MAX_OPEN;
    *node_store = node;
    return 0;
}

static const struct inode_ops g_dev_inode_ops = {
    .magic = INODE_OPS_MAGIC,
    .open = dev_open,
    .close = dev_close,
    .read = dev_read,
    .write = dev_write,
    .fstat = dev_fstat,
    .ioctl = dev_ioctl,
    .get_type = dev_get_type,
    .try_seek = dev_try_seek,
    .lookup = dev_lookup,
};

struct inode* init_dev_inode() {
    struct inode* node = alloc_inode(INODE_DEV);
    if (node)
        init_inode(node, &g_dev_inode_ops, NULL);
    return node;
}
