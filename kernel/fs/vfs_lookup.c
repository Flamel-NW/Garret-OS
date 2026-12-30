#include "vfs.h"

#include "assert.h"
#include "fs.h"
#include "inode.h"


static i32 get_start_inode(char* path, char** sub_path_store, struct inode** node_store) {
    char* sep = path;
    while (*sep && *sep != '/' && *sep != ':')
        sep++;

    if (*path == '/') {
        i32 ret = get_bootfs(node_store);
        if (ret)
            return ret;
    } else if (*path == ':') {
        struct inode* dir;
        i32 ret = get_curr_dir(&dir);
        if (ret)
            return ret;

        ASSERT(dir->fs != NULL);
        *node_store = dir->fs->get_root(dir->fs);
        dec_inode_ref_count(dir);
    } else if (*sep == ':') {
        *sep = '\0';
        i32 ret = get_dev_root(path, node_store);
        *sep = ':';
        if (ret)
            return ret;
    } else {
        *sub_path_store = path;
        return get_curr_dir(node_store);
    }

    char* sub_path = sep + 1;
    while (*sub_path == '/')
        sub_path++;
    *sub_path_store = sub_path;
    return 0;
}

i32 lookup_path(char* path, struct inode** node_store) {
    char* sub_path;
    struct inode* node;
    i32 ret = get_start_inode(path, &sub_path, &node);
    if (ret)
        return ret;

    if (*sub_path == '\0') {
        *node_store = node;
        return 0;
    }

    ret = lookup_inode(node, sub_path, node_store);
    dec_inode_ref_count(node);
    return ret;
}

i32 lookup_parent(char* path, struct inode** node_store, char** sub_path_store) {
    char* sub_path;
    struct inode* node;
    i32 ret = get_start_inode(path, &sub_path, &node);
    if (ret)
        return ret;

    *node_store = node;
    *sub_path_store = sub_path;
    return 0;
}
