#include "vfs.h"

#include "errno.h"
#include "inode.h"
#include "unistd.h"
#include "assert.h"
#include "string.h"
#include "stat.h"


i32 open_vfs_file(char* path, u32 open_flags, struct inode** node_store) {
    if (!path || !node_store)
        return -E_INVAL;

    u32 mode = open_flags & O_ACCMODE;
    if (mode != O_RDONLY && mode != O_WRONLY && mode != O_RDWR)
        return -E_INVAL;

    if ((open_flags & O_TRUNC) && mode == O_RDONLY)
        return -E_INVAL;

    struct inode* node;
    i32 ret = lookup_path(path, open_flags, &node);
    if (ret)
        return ret;

    ASSERT(node != NULL);

    ret = open_inode(node, open_flags & ~O_NOFOLLOW);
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

static i32 lookup_dir_parent(char* path, struct inode** dir_store, char** name_store) {
    if (!path)
        return -E_INVAL;

    // mkdir 和 rmdir 允许末尾斜杠，但都只解析父目录，不跟随末级软链接。
    u64 len = strlen(path);
    if (len > MAX_FILE_PATH_LEN)
        return -E_TOO_BIG;
    while (len && path[len - 1] == '/')
        path[--len] = '\0';

    struct inode* dir;
    char* name;
    i32 ret = lookup_parent(path, &dir, &name);
    if (ret)
        return ret;
    if (!strcmp(name, ".") || !strcmp(name, "..")) {
        dec_inode_ref_count(dir);
        return -E_INVAL;
    }

    *dir_store = dir;
    *name_store = name;
    return 0;
}

i32 make_vfs_dir(char* path) {
    struct inode* dir;
    char* name;
    i32 ret = lookup_dir_parent(path, &dir, &name);
    if (ret)
        return ret;

    ret = dir->ops->mkdir ? mkdir_inode(dir, name) : -E_UNIMP;
    dec_inode_ref_count(dir);
    return ret;
}

i32 remove_vfs_dir(char* path) {
    struct inode* dir;
    char* name;
    i32 ret = lookup_dir_parent(path, &dir, &name);
    if (ret)
        return ret;

    ret = dir->ops->rmdir ? rmdir_inode(dir, name) : -E_UNIMP;
    dec_inode_ref_count(dir);
    return ret;
}

i32 link_vfs_file(char* old_path, char* new_path) {
    struct inode* target;
    i32 ret = lookup_path(old_path, O_NOFOLLOW, &target);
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

i32 symlink_vfs_file(char* target, char* path) {
    if (!target || !*target)
        return -E_INVAL;

    struct inode* dir;
    char* name;
    i32 ret = lookup_parent(path, &dir, &name);
    if (ret)
        return ret;

    if (!strcmp(name, ".") || !strcmp(name, ".."))
        ret = -E_INVAL;
    else if (!dir->ops->symlink)
        ret = -E_UNIMP;
    else
        ret = symlink_inode(dir, name, target);

    dec_inode_ref_count(dir);
    return ret;
}

i32 rename_vfs_file(char* old_path, char* new_path) {
    // 两边都只解析到父目录，移动软链接时保留其目标文本。
    struct inode* old_dir;
    char* old_name;
    i32 ret = lookup_parent(old_path, &old_dir, &old_name);
    if (ret)
        return ret;

    struct inode* new_dir;
    char* new_name;
    ret = lookup_parent(new_path, &new_dir, &new_name);
    if (!ret) {
        if (!strcmp(old_name, ".") || !strcmp(old_name, "..") ||
                !strcmp(new_name, ".") || !strcmp(new_name, ".."))
            ret = -E_INVAL;
        else if (!old_dir->fs || old_dir->fs != new_dir->fs)
            ret = -E_XDEV;
        else if (!old_dir->ops->rename)
            ret = -E_UNIMP;
        else
            ret = rename_inode(old_dir, old_name, new_dir, new_name);
        dec_inode_ref_count(new_dir);
    }
    dec_inode_ref_count(old_dir);
    return ret;
}

i32 readlink_vfs_file(char* path, struct iobuf* iob) {
    struct inode* node;
    i32 ret = lookup_path(path, O_NOFOLLOW, &node);
    if (ret)
        return ret;

    u32 type;
    ret = get_inode_type(node, &type);
    if (!ret)
        ret = (type & S_IFMT) == S_IFLNK ? read_inode(node, iob) : -E_INVAL;
    dec_inode_ref_count(node);
    return ret;
}

i32 unlink_vfs_file(char* path) {
    return unlink_vfs_file_if_same(path, NULL);
}

i32 unlink_vfs_file_if_same(char* path, struct inode* expected) {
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
        ret = unlink_inode(dir, name, expected);

    dec_inode_ref_count(dir);
    return ret;
}
