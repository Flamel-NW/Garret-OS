#ifndef __KERNEL_FS_INODE_H__
#define __KERNEL_FS_INODE_H__

#include "defs.h"

#include "dev.h"
#include "assert.h"
#include "ifat.h"
#include "pipe.h"
#include "sem.h"

struct inode;
struct iobuf;
struct stat;

#define INODE_OPS_MAGIC     0x8c4ba476ULL
#define INODE_DEV           1
#define INODE_IFAT          2
#define INODE_PIPE          3
#define MAX_INODE_COUNT     0x10000

struct inode_ops {
    u64 magic;

    i32 (*open) (struct inode* node, u32 open_flags);
    i32 (*close) (struct inode* node);

    i32 (*read) (struct inode* node, struct iobuf* iob);
    i32 (*write) (struct inode* node, struct iobuf* iob);

    i32 (*fstat) (struct inode* node, struct stat* stat);
    i32 (*fsync) (struct inode* node);

    i32 (*get_path) (struct inode* node, struct iobuf* iob);
    i32 (*get_dir_entry) (struct inode* node, struct iobuf* iob);

    i32 (*reclaim) (struct inode* node);
    i32 (*get_type) (struct inode* node, u32* type_store);

    i32 (*try_seek) (struct inode* node, i64 offset);
    i32 (*truncate) (struct inode* node, i64 len);

    i32 (*create) (struct inode* node, const char* name, bool excl, struct inode** node_store);
    i32 (*mkdir) (struct inode* node, const char* name);
    i32 (*rmdir) (struct inode* node, const char* name);
    i32 (*link) (struct inode* node, const char* name, struct inode* target);
    i32 (*symlink) (struct inode* node, const char* name, const char* target);
    i32 (*unlink) (struct inode* node, const char* name, struct inode* expected);
    i32 (*rename) (struct inode* old_dir, const char* old_name,
                   struct inode* new_dir, const char* new_name);
    i32 (*lookup) (struct inode* node, char* path, struct inode** node_store);

    i32 (*ioctl) (struct inode* node, i32 op, void* data);
};

struct inode {
    union {
        struct device dev;
        struct ifat_inode ifat;
        struct pipe_inode pipe;
    } info;

    u32 type;                       // inode type
    u32 ref_count;                  // reference count
    u32 open_count;                 // open count
    struct semaphore write_sem;     // serialize writes and truncation across descriptors
    struct fs* fs;                  // filesystem containing this inode
    const struct inode_ops* ops;    // inode operations
};

static inline bool check_inode_type(struct inode* node, u32 type) {
    return node != NULL && node->type == type;
}

static inline struct device* inode2dev(struct inode* node) {
    ASSERT(check_inode_type(node, INODE_DEV));
    return &node->info.dev;
}

static inline struct ifat_inode* inode2ifat(struct inode* node) {
    ASSERT(check_inode_type(node, INODE_IFAT));
    return &node->info.ifat;
}

static inline struct pipe_inode* inode2pipe(struct inode* node) {
    ASSERT(check_inode_type(node, INODE_PIPE));
    return &node->info.pipe;
}

struct inode* alloc_inode(u32 type);
void init_inode(struct inode* node, const struct inode_ops* ops, struct fs* fs);
void free_inode(struct inode* node);

// 成功时返回新的引用数，达到上限时返回 0 且不修改计数。
u32 inc_inode_ref_count(struct inode* node);
u32 dec_inode_ref_count(struct inode* node);

u32 inc_inode_open_count(struct inode* node);
u32 dec_inode_open_count(struct inode* node);

void check_inode(struct inode* node);

static inline i32 open_inode(struct inode* node, u32 open_flags) {
    check_inode(node);
    ASSERT(node->ops->open != NULL);
    return node->ops->open(node, open_flags);
}

static inline i32 close_inode(struct inode* node) {
    check_inode(node);
    ASSERT(node->ops->close != NULL);
    return node->ops->close(node);
}

static inline i32 read_inode(struct inode* node, struct iobuf* iob) {
    check_inode(node);
    ASSERT(node->ops->read != NULL);
    return node->ops->read(node, iob);
}

static inline i32 write_inode(struct inode* node, struct iobuf* iob) {
    check_inode(node);
    ASSERT(node->ops->write != NULL);
    return node->ops->write(node, iob);
}

static inline i32 fstat_inode(struct inode* node, struct stat* stat) {
    check_inode(node);
    ASSERT(node->ops->fstat != NULL);
    return node->ops->fstat(node, stat);
}

static inline i32 fsync_inode(struct inode* node) {
    check_inode(node);
    ASSERT(node->ops->fsync != NULL);
    return node->ops->fsync(node);
}

static inline i32 get_inode_path(struct inode* node, struct iobuf* iob) {
    check_inode(node);
    ASSERT(node->ops->get_path != NULL);
    return node->ops->get_path(node, iob);
}

static inline i32 get_inode_dir_entry(struct inode* node, struct iobuf* iob) {
    check_inode(node);
    ASSERT(node->ops->get_dir_entry != NULL);
    return node->ops->get_dir_entry(node, iob);
}

static inline i32 reclaim_inode(struct inode* node) {
    check_inode(node);
    ASSERT(node->ops->reclaim != NULL);
    return node->ops->reclaim(node);
}

static inline i32 get_inode_type(struct inode* node, u32* type_store) {
    check_inode(node);
    ASSERT(node->ops->get_type != NULL);
    return node->ops->get_type(node, type_store);
}

static inline i32 try_seek_inode(struct inode* node, i64 offset) {
    check_inode(node);
    ASSERT(node->ops->try_seek != NULL);
    return node->ops->try_seek(node, offset);
}

static inline i32 truncate_inode(struct inode* node, i64 len) {
    check_inode(node);
    ASSERT(node->ops->truncate != NULL);
    down(&node->write_sem);
    i32 ret = node->ops->truncate(node, len);
    up(&node->write_sem);
    return ret;
}

static inline i32 create_inode(struct inode* node, const char* name,
        bool excl, struct inode** node_store) {
    check_inode(node);
    ASSERT(node->ops->create != NULL);
    return node->ops->create(node, name, excl, node_store);
}

static inline i32 mkdir_inode(struct inode* node, const char* name) {
    check_inode(node);
    ASSERT(node->ops->mkdir != NULL);
    return node->ops->mkdir(node, name);
}

static inline i32 rmdir_inode(struct inode* node, const char* name) {
    check_inode(node);
    ASSERT(node->ops->rmdir != NULL);
    return node->ops->rmdir(node, name);
}

static inline i32 link_inode(struct inode* node, const char* name, struct inode* target) {
    check_inode(node);
    check_inode(target);
    ASSERT(node->ops->link != NULL);
    return node->ops->link(node, name, target);
}

static inline i32 symlink_inode(struct inode* node, const char* name, const char* target) {
    check_inode(node);
    ASSERT(node->ops->symlink != NULL);
    return node->ops->symlink(node, name, target);
}

static inline i32 unlink_inode(struct inode* node, const char* name, struct inode* expected) {
    check_inode(node);
    ASSERT(node->ops->unlink != NULL);
    return node->ops->unlink(node, name, expected);
}

static inline i32 rename_inode(struct inode* old_dir, const char* old_name,
        struct inode* new_dir, const char* new_name) {
    check_inode(old_dir);
    check_inode(new_dir);
    ASSERT(old_dir->ops->rename != NULL);
    return old_dir->ops->rename(old_dir, old_name, new_dir, new_name);
}

static inline i32 lookup_inode(struct inode* node, char* path, struct inode** node_store) {
    check_inode(node);
    ASSERT(node->ops->lookup != NULL);
    return node->ops->lookup(node, path, node_store);
}

static inline i32 ioctl_inode(struct inode* node, i32 op, void* data) {
    check_inode(node);
    ASSERT(node->ops->ioctl != NULL);
    return node->ops->ioctl(node, op, data);
}

#endif // __KERNEL_FS_INODE_H__
