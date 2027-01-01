#include "vfs.h"

#include "errno.h"
#include "inode.h"
#include "unistd.h"
#include "assert.h"
#include "string.h"


i32 open_vfs_file(char* path, u32 open_flags, struct inode** node_store) {
    if (!path || !node_store)
        return -E_INVAL;

    u32 mode = open_flags & O_ACCMODE;
    if (mode != O_RDONLY && mode != O_WRONLY && mode != O_RDWR)
        return -E_INVAL;

    if ((open_flags & O_TRUNC) && mode == O_RDONLY)
        return -E_INVAL;

    bool create = (open_flags & O_CREATE) != 0;
    bool excl = (open_flags & O_EXCL) != 0;

    struct inode* node;
    i32 ret = lookup_path(path, &node);
    if (ret) {
        if (ret != -E_NOENT || !create)
            return ret;

        struct inode* dir;
        char* name;
        ret = lookup_parent(path, &dir, &name);
        if (ret)
            return ret;

        if (!dir->ops->create)
            ret = -E_UNIMP;
        else
            ret = create_inode(dir, name, excl, &node);

        dec_inode_ref_count(dir);
        if (ret)
            return ret;
    } else if (create && excl) {
        dec_inode_ref_count(node);
        return -E_EXISTS;
    }

    ASSERT(node != NULL);

    ret = open_inode(node, open_flags);
    if (ret) {
        dec_inode_ref_count(node);
        return ret;
    }

    inc_inode_open_count(node);

    if (open_flags & O_TRUNC) {
        if (!node->ops->truncate)
            ret = -E_UNIMP;
        else
            ret = truncate_inode(node, 0);

        if (ret) {
            close_vfs_file(node);
            return ret;
        }
    }

    *node_store = node;
    return 0;
}

i32 close_vfs_file(struct inode* node) {
    dec_inode_open_count(node);
    dec_inode_ref_count(node);
    return 0;
}

i32 link_vfs_file(char* old_path, char* new_path) {
    struct inode* target;
    i32 ret = lookup_path(old_path, &target);
    if (ret)
        return ret;

    struct inode* dir;
    char* name;
    ret = lookup_parent(new_path, &dir, &name);
    if (!ret) {
        if (!strcmp(name, ".") || !strcmp(name, ".."))
            ret = -E_INVAL;
        else if (!target->fs || target->fs != dir->fs)
            ret = -E_XDEV;
        else if (!dir->ops->link)
            ret = -E_UNIMP;
        else
            ret = link_inode(dir, name, target);
        dec_inode_ref_count(dir);
    }
    dec_inode_ref_count(target);
    return ret;
}

i32 unlink_vfs_file(char* path) {
    struct inode* dir;
    char* name;
    i32 ret = lookup_parent(path, &dir, &name);
    if (ret)
        return ret;

    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        ret = -E_INVAL;
    else if (!dir->ops->unlink)
        ret = -E_UNIMP;
    else
        ret = unlink_inode(dir, name);

    dec_inode_ref_count(dir);
    return ret;
}
