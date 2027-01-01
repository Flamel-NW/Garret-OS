#include "inode.h"

#include "assert.h"
#include "pmm.h"
#include "errno.h"


struct inode* alloc_inode(u32 type) {
    struct inode* node = malloc(sizeof(struct inode));
    if (node)
        node->type = type;
    return node;
}

void init_inode(struct inode* node, const struct inode_ops* ops, struct fs* fs) {
    node->ref_count = 1;
    node->open_count = 0;
    init_sem(&node->write_sem, 1);
    node->ops = ops;
    node->fs = fs;
}

void free_inode(struct inode* node) {
    ASSERT(node->ref_count == 0);
    ASSERT(node->open_count == 0);
    free(node, sizeof(struct inode));
}

u32 inc_inode_ref_count(struct inode* node) {
    if (node->ref_count >= MAX_INODE_COUNT - 1)
        return 0;
    node->ref_count++;
    return node->ref_count;
}

u32 dec_inode_ref_count(struct inode* node) {
    ASSERT(node->ref_count > 0);
    node->ref_count--;

    u32 ref_count = node->ref_count;
    if (!ref_count) {
        i32 ret = reclaim_inode(node);
        if (ret && ret != -E_BUSY)
            WARN("reclaim_inode failed.");
    }
    return ref_count;
}

u32 inc_inode_open_count(struct inode* node) {
    ASSERT(node->open_count < node->ref_count);
    node->open_count++;
    return node->open_count;
}

u32 dec_inode_open_count(struct inode* node) {
    ASSERT(node->open_count > 0);
    node->open_count--;

    u32 open_count = node->open_count;
    if (!open_count) {
        i32 ret = close_inode(node);
        if (ret)
            WARN("close_inode failed.");
    }
    return open_count;
}

void check_inode(struct inode* node) {
    ASSERT(node != NULL && node->ops != NULL);
    ASSERT(node->ops->magic == INODE_OPS_MAGIC);
    ASSERT(node->ref_count >= node->open_count);
    ASSERT(node->ref_count < MAX_INODE_COUNT && node->open_count < MAX_INODE_COUNT);
}
