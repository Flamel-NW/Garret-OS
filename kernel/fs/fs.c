#include "fs.h"

#include "pmm.h"
#include "assert.h"
#include "errno.h"
#include "inode.h"
#include "vfs.h"
#include "dev.h"
#include "stdio.h"
#include "unistd.h"


void init_fs() {
    init_vfs();
    init_dev_stdin();
    init_dev_stdout();
    init_dev_disk();

    i32 ret = mount_vfs_dev("disk", mount_ifat);
    if (ret) {
        putstr("mount_vfs_dev returned "); put_i64(ret, 10); putch('\n');
        PANIC("mount iFAT on disk failed.");
    }
    putstr("iFAT mounted on disk.\n");
}

struct file_manager* init_fm() {
    struct file_manager* fm = malloc(PAGE_SIZE);
    if (fm) {
        fm->curr_dir = NULL;
        fm->fd_array = (struct file*) (fm + 1);
        fm->use_count = 0;
        init_sem(&(fm->sem), 1);
        init_fd_array(fm->fd_array);
    }
    return fm;
}

void del_fm(struct file_manager* fm) {
    ASSERT(fm != NULL && fm->use_count == 0);

    if (fm->curr_dir)
        dec_inode_ref_count(fm->curr_dir);

    for (u64 i = 0; i < MAX_FD_COUNT; i++) {
        struct file* file = &fm->fd_array[i];
        if (file->state == FD_OPENED)
            close_fd_entry(file);
        ASSERT(file->state == FD_NONE);
    }

    free(fm, PAGE_SIZE);
}

void close_files(struct file_manager* fm) {
    ASSERT(fm != NULL && fm->use_count > 0);

    // exec 保留三个标准描述符及其重定向状态。
    for (u64 i = FD_STDERR + 1; i < MAX_FD_COUNT; i++) {
        struct file* file = &fm->fd_array[i];
        if (file->state == FD_OPENED)
            close_fd_entry(file);
    }
}

i32 dup_fm(struct file_manager* from, struct file_manager* to) {
    ASSERT(from != NULL && to != NULL);
    ASSERT(from->use_count > 0 && to->use_count == 0);

    // 仅发布已取得的引用，失败时调用方通过 del_fm() 回收已复制的部分。
    if (from->curr_dir && !inc_inode_ref_count(from->curr_dir))
        return -E_MAX_OPEN;
    to->curr_dir = from->curr_dir;

    for (u64 i = 0; i < MAX_FD_COUNT; i++) {
        struct file* from_file = &from->fd_array[i];
        if (from_file->state == FD_OPENED) {
            struct file* to_file = &to->fd_array[i];
            to_file->state = FD_INIT;
            i32 ret = dup_fd_entry(from_file, to_file);
            if (ret)
                return ret;
        }
    }
    return 0;
}
