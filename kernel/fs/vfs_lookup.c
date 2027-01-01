#include "vfs.h"

#include "assert.h"
#include "fs.h"
#include "inode.h"
#include "errno.h"
#include "stat.h"
#include "string.h"
#include "unistd.h"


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
        struct inode* root = dir->fs->get_root(dir->fs);
        dec_inode_ref_count(dir);
        if (!root)
            return -E_NA_DEV;
        *node_store = root;
    } else if (*sep == ':') {
        u64 len = sep - path;
        if (len > MAX_DEV_NAME_LEN)
            return -E_TOO_BIG;

        char name[MAX_DEV_NAME_LEN + 1];
        memcpy(name, path, len);
        name[len] = '\0';

        i32 ret = get_dev_root(name, node_store);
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

// name_store 非空时停在父目录，末级名称指向原路径。
static i32 walk_path(char* path, struct inode** node_store, char** name_store) {
    if (!path || !*path || !node_store)
        return -E_INVAL;

    u64 len = strlen(path);
    if (len > MAX_FILE_PATH_LEN)
        return -E_TOO_BIG;

    bool need_dir = path[len - 1] == '/';
    if (name_store && (need_dir || path[len - 1] == ':'))
        return -E_INVAL;

    char* sub_path;
    struct inode* node;
    i32 ret = get_start_inode(path, &sub_path, &node);
    if (ret)
        return ret;

    while (*sub_path || need_dir) {
        u32 type;
        ret = get_inode_type(node, &type);
        if (ret)
            break;

        if ((type & S_IFMT) != S_IFDIR) {
            ret = -E_NOT_DIR;
            break;
        }

        if (!*sub_path)
            break;

        char* end = sub_path;
        while (*end && *end != '/')
            end++;

        u64 name_len = end - sub_path;
        if (name_len > MAX_FILE_NAME_LEN) {
            ret = -E_TOO_BIG;
            break;
        }

        char name[MAX_FILE_NAME_LEN + 1];
        memcpy(name, sub_path, name_len);
        name[name_len] = '\0';

        if (strchr(name, ':')) {
            ret = -E_INVAL;
            break;
        }

        // 查找父目录时，保留最后一级名称
        if (name_store && !*end) {
            *name_store = sub_path;
            break;
        }

        if (!node->ops->lookup) {
            ret = -E_UNIMP;
            break;
        }

        struct inode* next;
        ret = lookup_inode(node, name, &next);
        if (ret)
            break;

        dec_inode_ref_count(node);
        node = next;

        sub_path = end;
        while (*sub_path == '/')
            sub_path++;
    }

    if (ret) {
        dec_inode_ref_count(node);
        return ret;
    }

    *node_store = node;
    return 0;
}

i32 lookup_path(char* path, struct inode** node_store) {
    return walk_path(path, node_store, NULL);
}

i32 lookup_parent(char* path, struct inode** node_store, char** sub_path_store) {
    if (!sub_path_store)
        return -E_INVAL;

    return walk_path(path, node_store, sub_path_store);
}
