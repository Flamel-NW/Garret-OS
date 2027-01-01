#include "vfs.h"

#include "errno.h"
#include "fs.h"
#include "inode.h"
#include "proc.h"
#include "sem.h"
#include "stat.h"
#include "iobuf.h"
#include "string.h"


i32 get_curr_dir(struct inode** dir_store) {
    struct file_manager* fm = g_curr_proc->fm;
    struct inode* dir;

    down(&fm->sem);
    dir = fm->curr_dir;
    if (dir && !inc_inode_ref_count(dir)) {
        up(&fm->sem);
        return -E_MAX_OPEN;
    }
    up(&fm->sem);

    if (!dir)
        return -E_NOENT;

    *dir_store = dir;
    return 0;
}

i32 set_curr_dir(struct inode* dir) {
    struct file_manager* fm = g_curr_proc->fm;
    struct inode* old_dir;

    down(&fm->sem);
    old_dir = fm->curr_dir;
    if (old_dir == dir) {
        up(&fm->sem);
        return 0;
    }

    if (dir) {
        u32 type;
        i32 ret = get_inode_type(dir, &type);
        if (ret || (type & S_IFMT) != S_IFDIR) {
            up(&fm->sem);
            return ret ? ret : -E_NOT_DIR;
        }
        if (!inc_inode_ref_count(dir)) {
            up(&fm->sem);
            return -E_MAX_OPEN;
        }
    }

    fm->curr_dir = dir;
    up(&fm->sem);

    if (old_dir)
        dec_inode_ref_count(old_dir);
    return 0;
}

i32 change_dir(char* path) {
    struct inode* node;
    i32 ret = lookup_path(path, 0, &node);
    if (ret)
        return ret;

    ret = set_curr_dir(node);
    dec_inode_ref_count(node);
    return ret;
}

i32 get_curr_dir_path(struct iobuf* iob) {
    if (!iob || !iob->base)
        return -E_INVAL;

    struct inode* dir;
    i32 ret = get_curr_dir(&dir);
    if (ret)
        return ret;

    const char* dev_name = get_dev_name(dir->fs);
    if (!dev_name)
        ret = -E_NO_DEV;
    else if (!dir->ops->get_path)
        ret = -E_UNIMP;
    else
        ret = move_iobuf(iob, (void*) dev_name, strlen(dev_name), true, NULL);

    char colon = ':';
    if (!ret)
        ret = move_iobuf(iob, &colon, sizeof(colon), true, NULL);
    if (!ret)
        ret = get_inode_path(dir, iob);

    dec_inode_ref_count(dir);
    return ret;
}
