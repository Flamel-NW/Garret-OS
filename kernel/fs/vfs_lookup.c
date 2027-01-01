#include "vfs.h"

#include "assert.h"
#include "fs.h"
#include "inode.h"
#include "errno.h"
#include "stat.h"
#include "string.h"
#include "unistd.h"
#include "iobuf.h"
#include "pmm.h"


// 展开软链接时，*node_store 持有链接所在目录。相对目标从这个目录继续解析。
static i32 get_start_inode(char* path, char** sub_path_store, struct inode** node_store) {
    struct inode* start;
    char* sep = path;
    while (*sep && *sep != '/' && *sep != ':')
        sep++;

    if (*path == '/') {
        i32 ret = get_bootfs(&start);
        if (ret)
            return ret;
    } else if (*path == ':') {
        struct inode* dir;
        i32 ret = get_curr_dir(&dir);
        if (ret)
            return ret;

        ASSERT(dir->fs != NULL);
        start = dir->fs->get_root(dir->fs);
        dec_inode_ref_count(dir);
        if (!start)
            return -E_NA_DEV;
    } else if (*sep == ':') {
        u64 len = sep - path;
        if (len > MAX_DEV_NAME_LEN)
            return -E_TOO_BIG;

        char name[MAX_DEV_NAME_LEN + 1];
        memcpy(name, path, len);
        name[len] = '\0';

        i32 ret = get_dev_root(name, &start);
        if (ret)
            return ret;
    } else {
        *sub_path_store = path;
        return *node_store ? 0 : get_curr_dir(node_store);
    }

    if (*node_store)
        dec_inode_ref_count(*node_store);
    *node_store = start;
    char* sub_path = sep + 1;
    while (*sub_path == '/')
        sub_path++;
    *sub_path_store = sub_path;
    return 0;
}

// 每次展开都复用同一页。先移动尚未解析的后缀，再把目标路径读到页首。
static i32 expand_symlink(struct inode* node, const char* suffix, struct page** page_store,
        bool* need_dir) {
    _Static_assert(MAX_FILE_PATH_LEN + 1 <= PAGE_SIZE, "path exceeds one page");
    struct stat stat;
    i32 ret = fstat_inode(node, &stat);
    if (ret)
        return ret;

    u64 len = stat.st_size;
    if (!len)
        return -E_INVAL;
    u64 rest = strlen(suffix);
    if (len > MAX_FILE_PATH_LEN - rest)
        return -E_TOO_BIG;

    if (!*page_store) {
        *page_store = alloc_page();
        if (!*page_store)
            return -E_NO_MEM;
    }
    char* buf = (char*) page2va(*page_store);
    memmove(buf + len, suffix, rest + 1);

    struct iobuf iob;
    init_iobuf(&iob, buf, len, 0);
    ret = read_inode(node, &iob);
    if (ret)
        return ret;
    if (iob.remaining)
        return -E_UNSPECIFIED;

    *need_dir = buf[len + rest - 1] == '/';
    return 0;
}

// name_store 非空时停在父目录，末级名称指向原路径。
static i32 walk_path(char* path, u32 open_flags, struct inode** node_store, char** name_store) {
    if (!path || !*path || !node_store)
        return -E_INVAL;

    u64 len = strlen(path);
    if (len > MAX_FILE_PATH_LEN)
        return -E_TOO_BIG;

    bool need_dir = path[len - 1] == '/';
    if (name_store && (need_dir || path[len - 1] == ':'))
        return -E_INVAL;

    char* sub_path;
    struct inode* node = NULL;
    i32 ret = get_start_inode(path, &sub_path, &node);
    if (ret)
        return ret;

    bool create = (open_flags & O_CREATE) != 0;
    bool excl = create && (open_flags & O_EXCL);
    struct page* page = NULL;
    u32 depth = 0;
    u32 type;
    ret = get_inode_type(node, &type);
    while (!ret && (*sub_path || need_dir)) {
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

        // 中间链接展开后 sub_path 可能位于临时页，末级名称始终来自原路径。
        if (name_store && !*end) {
            *name_store = path + len - name_len;
            break;
        }

        struct inode* next;
        if (create && !*end) {
            // 在实际父目录中查找或创建。独占创建遇到已有链接也必须失败。
            if (!node->ops->create) {
                ret = -E_UNIMP;
                break;
            }
            ret = create_inode(node, name, excl, &next);
            excl = false;
        } else if (node->ops->lookup) {
            ret = lookup_inode(node, name, &next);
        } else {
            ret = -E_UNIMP;
        }
        if (ret)
            break;

        ret = get_inode_type(next, &type);
        if (ret) {
            dec_inode_ref_count(next);
            break;
        }

        if ((type & S_IFMT) == S_IFLNK && (*end || !(open_flags & O_NOFOLLOW))) {
            ret = ++depth > MAX_SYMLINK_DEPTH ? -E_LOOP
                : expand_symlink(next, end, &page, &need_dir);
            dec_inode_ref_count(next);
            if (!ret)
                ret = get_start_inode((char*) page2va(page), &sub_path, &node);
            if (!ret)
                ret = get_inode_type(node, &type);
            continue;
        }

        dec_inode_ref_count(node);
        node = next;

        sub_path = end;
        while (*sub_path == '/')
            sub_path++;
    }

    if (page)
        free_page(page);
    // 根目录、设备名和带末尾斜杠的目录不经过 create_inode。
    if (!ret && excl)
        ret = -E_EXISTS;
    if (ret) {
        dec_inode_ref_count(node);
        return ret;
    }

    *node_store = node;
    return 0;
}

i32 lookup_path(char* path, u32 open_flags, struct inode** node_store) {
    return walk_path(path, open_flags, node_store, NULL);
}

i32 lookup_parent(char* path, struct inode** node_store, char** sub_path_store) {
    if (!sub_path_store)
        return -E_INVAL;

    return walk_path(path, 0, node_store, sub_path_store);
}
