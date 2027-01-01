#include "file.h"

#include "fs.h"
#include "assert.h"
#include "inode.h"
#include "vfs.h"
#include "errno.h"
#include "proc.h"
#include "sem.h"
#include "unistd.h"
#include "stat.h"
#include "iobuf.h"
#include "dirent.h"
#include "pipe.h"


void init_fd_array(struct file* fd_array) {
    for (u64 i = 0; i < MAX_FD_COUNT; i++) {
        struct file* file = &fd_array[i];
        file->state = FD_NONE;
        file->fd = (i32) i;
        file->open_count = 0;
    }
}

// 调用方持有 fm->sem
static i32 alloc_fd_entry(i32 fd, struct file** file_store) {
    struct file_manager* fm = g_curr_proc->fm;
    ASSERT(fm != NULL && fm->use_count > 0);

    if (fd != FD_AUTO && (fd < 0 || (u64) fd >= MAX_FD_COUNT))
        return -E_INVAL;

    struct file* file = NULL;
    if (fd == FD_AUTO) {
        for (u64 i = 0; i < MAX_FD_COUNT; i++) {
            if (fm->fd_array[i].state == FD_NONE) {
                file = &fm->fd_array[i];
                break;
            }
        }
    } else if (fm->fd_array[fd].state == FD_NONE) {
        file = &fm->fd_array[fd];
    }

    if (!file)
        return fd == FD_AUTO ? -E_MAX_OPEN : -E_BUSY;

    ASSERT(file->open_count == 0);
    file->state = FD_INIT;
    file->node = NULL;
    *file_store = file;
    return 0;
}

void open_fd_entry(struct file* file) {
    ASSERT(file->state == FD_INIT && file->node != NULL);
    file->state = FD_OPENED;
    file->open_count++;
}

static void free_fd_entry(struct file* file) {
    ASSERT(file->state == FD_INIT || file->state == FD_CLOSED);
    ASSERT(file->open_count == 0);

    if (file->state == FD_CLOSED)
        close_vfs_file(file->node);
    file->state = FD_NONE;
}

static void acquire_fd_entry(struct file* file) {
    ASSERT(file->state == FD_OPENED);
    file->open_count++;
}

static void release_fd_entry(struct file* file) {
    ASSERT(file->state == FD_OPENED || file->state == FD_CLOSED);
    ASSERT(file->open_count > 0);

    file->open_count--;
    if (!file->open_count)
        free_fd_entry(file);
}

void close_fd_entry(struct file* file) {
    ASSERT(file->state == FD_OPENED);

    file->state = FD_CLOSED;
    release_fd_entry(file);
}

i32 dup_fd_entry(struct file* from, struct file* to) {
    ASSERT(from->state == FD_OPENED && to->state == FD_INIT);

    struct inode* node = from->node;
    if (!inc_inode_ref_count(node)) {
        free_fd_entry(to);
        return -E_MAX_OPEN;
    }
    inc_inode_open_count(node);

    to->offset = from->offset;
    to->readable = from->readable;
    to->writable = from->writable;
    to->append = from->append;

    to->node = node;
    open_fd_entry(to);
    return 0;
}

// 调用方持有 fm->sem，查找成功后不增加 open_count
static i32 get_fd_entry(i32 fd, struct file** file_store) {
    struct file_manager* fm = g_curr_proc->fm;
    ASSERT(fm != NULL && fm->use_count > 0);

    if (fd < 0 || (u64) fd >= MAX_FD_COUNT)
        return -E_INVAL;

    struct file* file = &fm->fd_array[fd];
    if (file->state != FD_OPENED || file->fd != fd)
        return -E_INVAL;

    *file_store = file;
    return 0;
}

bool check_fd_access(i32 fd, bool readable, bool writable) {
    struct file_manager* fm = g_curr_proc->fm;
    struct file* file;

    down(&fm->sem);
    bool ret = get_fd_entry(fd, &file) == 0 &&
               (!readable || file->readable) &&
               (!writable || file->writable);
    up(&fm->sem);
    return ret;
}

i32 open_file(char* path, u32 open_flags) {
    u32 mode = open_flags & O_ACCMODE;
    if (mode != O_RDONLY && mode != O_WRONLY && mode != O_RDWR)
        return -E_INVAL;

    bool readable = mode != O_WRONLY;
    bool writable = mode != O_RDONLY;
    bool append = (open_flags & O_APPEND) != 0;

    struct file_manager* fm = g_curr_proc->fm;
    struct file* file;

    down(&fm->sem);
    i32 ret = alloc_fd_entry(FD_AUTO, &file);
    up(&fm->sem);
    if (ret)
        return ret;

    struct inode* node;
    ret = open_vfs_file(path, open_flags, &node);
    if (ret) {
        down(&fm->sem);
        free_fd_entry(file);
        up(&fm->sem);
        return ret;
    }

    file->offset = 0;
    if (append) {
        struct stat stat;
        ret = fstat_inode(node, &stat);
        if (ret || stat.st_size > INT64_MAX) {
            close_vfs_file(node);
            down(&fm->sem);
            free_fd_entry(file);
            up(&fm->sem);
            return ret ? ret : -E_TOO_BIG;
        }
        file->offset = (i64) stat.st_size;
    }

    down(&fm->sem);
    file->node = node;
    file->readable = readable;
    file->writable = writable;
    file->append = append;
    open_fd_entry(file);
    i32 fd = file->fd;
    up(&fm->sem);

    return fd;
}

i32 open_pipe(i32 fds[2]) {
    if (!fds)
        return -E_INVAL;

    struct file_manager* fm = g_curr_proc->fm;
    struct file* files[2];

    // 先预留两个槽位，创建管道期间保持 FD_INIT，避免其他进程只看到一端。
    down(&fm->sem);
    i32 ret = alloc_fd_entry(FD_AUTO, &files[0]);
    if (!ret) {
        ret = alloc_fd_entry(FD_AUTO, &files[1]);
        if (ret)
            free_fd_entry(files[0]);
    }
    up(&fm->sem);
    if (ret)
        return ret;

    struct inode* nodes[2];
    ret = create_pipe(&nodes[0], &nodes[1]);

    down(&fm->sem);
    if (ret) {
        free_fd_entry(files[0]);
        free_fd_entry(files[1]);
    } else {
        for (u32 i = 0; i < 2; i++) {
            struct file* file = files[i];
            file->node = nodes[i];
            file->offset = 0;
            file->writable = inode2pipe(file->node)->writable;
            file->readable = !file->writable;
            file->append = false;
            open_fd_entry(file);
            fds[i] = file->fd;
        }
    }
    up(&fm->sem);
    return ret;
}

i32 close_file(i32 fd) {
    struct file_manager* fm = g_curr_proc->fm;
    struct file* file;

    down(&fm->sem);
    i32 ret = get_fd_entry(fd, &file);
    if (!ret)
        close_fd_entry(file);
    up(&fm->sem);
    return ret;
}

i32 read_file(i32 fd, void* base, u64 len, u64* copied) {
    if (!copied)
        return -E_INVAL;

    *copied = 0;
    if (len && !base)
        return -E_INVAL;

    struct file_manager* fm = g_curr_proc->fm;
    struct file* file;

    down(&fm->sem);
    i32 ret = get_fd_entry(fd, &file);
    if (ret || !file->readable) {
        up(&fm->sem);
        return ret ? ret : -E_INVAL;
    }

    acquire_fd_entry(file);
    bool is_pipe = check_inode_type(file->node, INODE_PIPE);
    i64 offset = is_pipe ? 0 : file->offset;
    up(&fm->sem);

    struct iobuf iob;
    init_iobuf(&iob, base, len, (u64) offset);
    ret = read_inode(file->node, &iob);

    u64 used = iobuf_used(&iob);
    *copied = used;

    down(&fm->sem);
    if (!is_pipe && file->state == FD_OPENED) {
        if (file->offset >= 0 && used <= (u64) (INT64_MAX - file->offset))
            file->offset += (i64) used;
        else if (!ret)
            ret = -E_TOO_BIG;
    }
    release_fd_entry(file);
    up(&fm->sem);

    return ret;
}

i32 acquire_file_write(i32 fd, struct file** file_store) {
    struct file_manager* fm = g_curr_proc->fm;
    struct file* file;

    down(&fm->sem);
    i32 ret = get_fd_entry(fd, &file);
    if (ret) {
        up(&fm->sem);
        return ret;
    }

    // 先固定描述符槽位，查询类型和等待写锁时均不持有文件表锁。
    acquire_fd_entry(file);
    up(&fm->sem);

    bool is_pipe = check_inode_type(file->node, INODE_PIPE);
    if (!file->writable) {
        u32 type;
        ret = is_pipe ? -E_INVAL : get_inode_type(file->node, &type);

        down(&fm->sem);
        release_fd_entry(file);
        up(&fm->sem);

        if (ret)
            return ret;
        return (type & S_IFMT) == S_IFDIR ? -E_IS_DIR : -E_INVAL;
    }

    // 管道在 pipe_write() 内等待空间，其他写者也应能进入可中断等待。
    if (!is_pipe)
        down(&file->node->write_sem);
    *file_store = file;
    return 0;
}

void release_file_write(struct file* file) {
    struct file_manager* fm = g_curr_proc->fm;
    if (!check_inode_type(file->node, INODE_PIPE))
        up(&file->node->write_sem);

    down(&fm->sem);
    release_fd_entry(file);
    up(&fm->sem);
}

// 调用方已通过 acquire_file_write() 取得文件引用，非管道还持有写锁。
i32 write_fd_entry(struct file* file, void* base, u64 len, u64* copied) {
    struct file_manager* fm = g_curr_proc->fm;
    struct iobuf iob;

    bool is_pipe = check_inode_type(file->node, INODE_PIPE);
    if (is_pipe) {
        init_iobuf(&iob, base, len, 0);
    } else {
        down(&fm->sem);
        init_iobuf(&iob, base, len, (u64) file->offset);
        iob.append = file->append;
        up(&fm->sem);
    }

    i32 ret = write_inode(file->node, &iob);

    u64 used = iobuf_used(&iob);
    *copied = used;
    if (is_pipe)
        return ret;

    down(&fm->sem);
    // 并发 close 后槽位仍由本次写入持有，后续分段仍需使用更新后的偏移。
    if (used) {
        if (iob.append && iob.offset <= INT64_MAX)
            file->offset = (i64) iob.offset;
        else if (!iob.append && file->offset >= 0 && used <= (u64) (INT64_MAX - file->offset))
            file->offset += (i64) used;
        else if (!ret)
            ret = -E_TOO_BIG;
    }
    up(&fm->sem);

    return ret;
}

i32 write_file(i32 fd, void* base, u64 len, u64* copied) {
    if (!copied)
        return -E_INVAL;

    *copied = 0;
    if (len && !base)
        return -E_INVAL;

    struct file* file;
    i32 ret = acquire_file_write(fd, &file);
    if (ret)
        return ret;

    ret = write_fd_entry(file, base, len, copied);
    release_file_write(file);
    return ret;
}

i32 seek_file(i32 fd, i64 offset, i32 whence) {
    if (whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END)
        return -E_INVAL;

    struct file_manager* fm = g_curr_proc->fm;
    struct file* file;

    down(&fm->sem);
    i32 ret = get_fd_entry(fd, &file);
    if (ret || check_inode_type(file->node, INODE_PIPE)) {
        up(&fm->sem);
        return ret ? ret : -E_SEEK;
    }

    acquire_fd_entry(file);
    i64 base = whence == SEEK_CUR ? file->offset : 0;
    up(&fm->sem);

    if (whence == SEEK_END) {
        struct stat stat;
        ret = fstat_inode(file->node, &stat);
        if (!ret && stat.st_size > INT64_MAX)
            ret = -E_TOO_BIG;
        if (!ret)
            base = (i64) stat.st_size;
    }

    if (!ret) {
        if (base < 0 || offset < -base)
            ret = -E_INVAL;
        else if (offset > INT64_MAX - base)
            ret = -E_TOO_BIG;
        else {
            offset += base;
            ret = try_seek_inode(file->node, offset);
        }
    }

    down(&fm->sem);
    if (!ret && file->state == FD_OPENED)
        file->offset = offset;
    release_fd_entry(file);
    up(&fm->sem);

    return ret;
}

i32 fstat_file(i32 fd, struct stat* stat) {
    if (!stat)
        return -E_INVAL;

    struct file_manager* fm = g_curr_proc->fm;
    struct file* file;

    down(&fm->sem);
    i32 ret = get_fd_entry(fd, &file);
    if (!ret && check_inode_type(file->node, INODE_PIPE)) {
        *stat = (struct stat) { .st_mode = S_IFIFO };
        up(&fm->sem);
        return 0;
    }
    if (ret || !file->node->ops->fstat) {
        up(&fm->sem);
        return ret ? ret : -E_UNIMP;
    }

    acquire_fd_entry(file);
    up(&fm->sem);

    ret = fstat_inode(file->node, stat);

    down(&fm->sem);
    release_fd_entry(file);
    up(&fm->sem);

    return ret;
}

i32 fsync_file(i32 fd) {
    struct file_manager* fm = g_curr_proc->fm;
    struct file* file;

    down(&fm->sem);
    i32 ret = get_fd_entry(fd, &file);
    if (ret || !file->node->ops->fsync) {
        up(&fm->sem);
        return ret ? ret : -E_UNIMP;
    }

    acquire_fd_entry(file);
    up(&fm->sem);

    ret = fsync_inode(file->node);

    down(&fm->sem);
    release_fd_entry(file);
    up(&fm->sem);

    return ret;
}

i32 truncate_file(i32 fd, i64 len) {
    if (len < 0)
        return -E_INVAL;

    struct file* file;
    i32 ret = acquire_file_write(fd, &file);
    if (ret)
        return ret;

    // 普通文件已取得 write_sem，不能再通过 truncate_inode 重复加锁。
    struct inode* node = file->node;
    ret = node->ops->truncate ? node->ops->truncate(node, len) : -E_INVAL;
    release_file_write(file);
    return ret;
}

i32 set_file_append(i32 fd, bool append) {
    // 与整次 write 互斥，防止共享文件表的进程在分段写入中途切换追加模式。
    struct file* file;
    i32 ret = acquire_file_write(fd, &file);
    if (ret)
        return ret;

    u32 type;
    ret = check_inode_type(file->node, INODE_PIPE) ? -E_INVAL : get_inode_type(file->node, &type);
    if (!ret && (type & S_IFMT) != S_IFREG)
        ret = -E_INVAL;
    if (!ret) {
        struct file_manager* fm = g_curr_proc->fm;
        down(&fm->sem);
        file->append = append;
        up(&fm->sem);
    }
    release_file_write(file);
    return ret;
}

i32 unlink_file_if_same(char* path, i32 fd) {
    struct file_manager* fm = g_curr_proc->fm;
    struct file* file;

    down(&fm->sem);
    i32 ret = get_fd_entry(fd, &file);
    if (ret) {
        up(&fm->sem);
        return ret;
    }
    // 查找父目录和删除期间保持文件打开，避免并发关闭后 inode 被回收复用。
    acquire_fd_entry(file);
    up(&fm->sem);

    ret = unlink_vfs_file_if_same(path, file->node);

    down(&fm->sem);
    release_fd_entry(file);
    up(&fm->sem);
    return ret;
}

i32 get_file_dir_entry(i32 fd, struct dirent* dirent) {
    if (!dirent || dirent->offset < 0)
        return -E_INVAL;

    struct file_manager* fm = g_curr_proc->fm;
    struct file* file;

    down(&fm->sem);
    i32 ret = get_fd_entry(fd, &file);
    if (ret || !file->node->ops->get_dir_entry) {
        up(&fm->sem);
        return ret ? ret : -E_UNIMP;
    }

    acquire_fd_entry(file);
    up(&fm->sem);

    // 目录枚举传入的是目录项序号，每次成功只推进一项。
    struct iobuf iob;
    init_iobuf(&iob, dirent->name, sizeof(dirent->name), (u64) dirent->offset);
    ret = get_inode_dir_entry(file->node, &iob);
    if (!ret) {
        if (!iobuf_used(&iob))
            ret = -E_NOENT;
        else if (dirent->offset == INT64_MAX)
            ret = -E_TOO_BIG;
        else
            dirent->offset++;
    }

    down(&fm->sem);
    release_fd_entry(file);
    up(&fm->sem);

    return ret;
}

i32 dup_file(i32 from_fd, i32 to_fd) {
    struct file_manager* fm = g_curr_proc->fm;
    struct file* from_file;
    struct file* to_file;

    down(&fm->sem);
    i32 ret = get_fd_entry(from_fd, &from_file);
    if (!ret)
        ret = alloc_fd_entry(to_fd, &to_file);
    if (!ret)
        ret = dup_fd_entry(from_file, to_file);
    if (!ret)
        ret = to_file->fd;
    up(&fm->sem);

    return ret;
}
