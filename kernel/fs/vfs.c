#include "vfs.h"

#include "sem.h"
#include "inode.h"
#include "fs.h"
#include "pmm.h"
#include "errno.h"
#include "string.h"


static struct inode* g_bootfs_node;
static struct semaphore g_bootfs_sem;

void init_vfs() {
    init_sem(&g_bootfs_sem, 1);
    init_vfs_dev_list();
}

static void change_bootfs(struct inode* node) {
    struct inode* old_node;

    down(&g_bootfs_sem);
    old_node = g_bootfs_node;
    g_bootfs_node = node;
    up(&g_bootfs_sem);

    if (old_node)
        dec_inode_ref_count(old_node);
}

i32 get_bootfs(struct inode** node_store) {
    struct inode* node;

    down(&g_bootfs_sem);
    node = g_bootfs_node;
    if (node && !inc_inode_ref_count(node)) {
        up(&g_bootfs_sem);
        return -E_MAX_OPEN;
    }
    up(&g_bootfs_sem);

    if (!node)
        return -E_NOENT;

    *node_store = node;
    return 0;
}

i32 set_bootfs(char* fs_name) {
    struct inode* node = NULL;

    if (fs_name) {
        char* colon = strchr(fs_name, ':');
        if (!colon || colon[1] != '\0')
            return -E_INVAL;

        i32 ret = change_dir(fs_name);
        if (ret)
            return ret;

        ret = get_curr_dir(&node);
        if (ret)
            return ret;
    }

    change_bootfs(node);
    return 0;
}

struct fs* alloc_fs(u32 type) {
    struct fs* fs = malloc(sizeof(struct fs));
    if (fs)
        fs->type = type;
    return fs;
}
