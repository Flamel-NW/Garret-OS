#include "pipe.h"

#include "assert.h"
#include "errno.h"
#include "inode.h"
#include "iobuf.h"
#include "pmm.h"
#include "schedule.h"
#include "string.h"
#include "sync.h"
#include "vfs.h"
#include "wait.h"


// 仅在该端最后一个打开引用释放时调用，唤醒对端重新检查读写条件。
static i32 pipe_close(struct inode* node) {
    struct pipe_inode* info = inode2pipe(node);
    struct pipe* pipe = info->pipe;

    bool intr_flag = local_intr_save();
    if (info->writable) {
        ASSERT(pipe->write_open);
        pipe->write_open = false;
        wakeup_queue(&pipe->read_wait_queue, WAIT_PIPE_READ, true);
    } else {
        ASSERT(pipe->read_open);
        pipe->read_open = false;
        wakeup_queue(&pipe->write_wait_queue, WAIT_PIPE_WRITE, true);
    }
    local_intr_restore(intr_flag);
    return 0;
}

static i32 pipe_read(struct inode* node, struct iobuf* iob) {
    struct pipe_inode* info = inode2pipe(node);
    if (info->writable || !iob)
        return -E_INVAL;
    if (!iob->remaining)
        return 0;
    if (!iob->base || iob->remaining > UINT64_MAX - iob->offset)
        return -E_INVAL;

    struct pipe* pipe = info->pipe;
    bool intr_flag = local_intr_save();
    // 唤醒后数据可能已被其他读者取走，重新检查退出标志、数据和写端状态。
    while (true) {
        if (g_curr_proc->flags & PROC_FLAG_EXIT) {
            local_intr_restore(intr_flag);
            return -E_KILLED;
        }
        if (pipe->read_pos != pipe->write_pos || !pipe->write_open)
            break;

        struct wait wait;
        add_curr_wait(&pipe->read_wait_queue, &wait, WAIT_PIPE_READ);
        local_intr_restore(intr_flag);
        schedule();
        intr_flag = local_intr_save();
        del_curr_wait(&pipe->read_wait_queue, &wait);
    }

    // 只读当前可用的数据。写端关闭且缓冲区已空时，读取量为 0（EOF）。
    u64 len = pipe->write_pos - pipe->read_pos;
    ASSERT(len <= PIPE_BUF_SIZE);
    if (len > iob->remaining)
        len = iob->remaining;
    if (len) {
        u64 offset = pipe->read_pos % PIPE_BUF_SIZE;
        u64 first = PIPE_BUF_SIZE - offset;
        if (first > len)
            first = len;
        memcpy(iob->base, pipe->buf + offset, first);
        if (first < len)
            memcpy(iob->base + first, pipe->buf, len - first);
        pipe->read_pos += len;
        wakeup_queue(&pipe->write_wait_queue, WAIT_PIPE_WRITE, true);
    }
    local_intr_restore(intr_flag);

    skip_iobuf(iob, len);
    return 0;
}

static i32 pipe_write(struct inode* node, struct iobuf* iob) {
    struct pipe_inode* info = inode2pipe(node);
    if (!info->writable || !iob)
        return -E_INVAL;
    if (!iob->remaining)
        return 0;
    if (!iob->base || iob->remaining > UINT64_MAX - iob->offset)
        return -E_INVAL;

    struct pipe* pipe = info->pipe;
    // 小写入等到整笔能放下，大写入从头到尾只要有空位就能继续。
    u64 min_space = iob->remaining <= PIPE_BUF_SIZE ? iob->remaining : 1;
    i32 ret = 0;
    bool intr_flag = local_intr_save();
    while (iob->remaining) {
        if (g_curr_proc->flags & PROC_FLAG_EXIT) {
            ret = -E_KILLED;
            break;
        }
        if (!pipe->read_open) {
            ret = -E_PIPE;
            break;
        }

        u64 used = pipe->write_pos - pipe->read_pos;
        ASSERT(used <= PIPE_BUF_SIZE);
        u64 space = PIPE_BUF_SIZE - used;
        if (space < min_space) {
            struct wait wait;
            add_curr_wait(&pipe->write_wait_queue, &wait, WAIT_PIPE_WRITE);
            local_intr_restore(intr_flag);
            schedule();
            intr_flag = local_intr_save();
            del_curr_wait(&pipe->write_wait_queue, &wait);
            continue;
        }

        u64 len = iob->remaining < space ? iob->remaining : space;
        u64 offset = pipe->write_pos % PIPE_BUF_SIZE;
        u64 first = PIPE_BUF_SIZE - offset;
        if (first > len)
            first = len;
        memcpy(pipe->buf + offset, iob->base, first);
        if (first < len)
            memcpy(pipe->buf, iob->base + first, len - first);
        pipe->write_pos += len;
        skip_iobuf(iob, len);
        wakeup_queue(&pipe->read_wait_queue, WAIT_PIPE_READ, true);
    }
    local_intr_restore(intr_flag);
    return ret;
}

static i32 pipe_reclaim(struct inode* node) {
    struct pipe* pipe = inode2pipe(node)->pipe;

    // 端点关闭后仍可能有 inode 引用，最后一个端点回收时才释放管道。
    bool intr_flag = local_intr_save();
    ASSERT(pipe->ref_count > 0);
    pipe->ref_count--;
    bool last = !pipe->ref_count;
    local_intr_restore(intr_flag);

    free_inode(node);
    if (last) {
        ASSERT(!pipe->read_open && !pipe->write_open);
        ASSERT(list_empty(&pipe->read_wait_queue) && list_empty(&pipe->write_wait_queue));
        free(pipe, sizeof(struct pipe));
    }
    return 0;
}

static const struct inode_ops g_pipe_inode_ops = {
    .magic = INODE_OPS_MAGIC,
    .close = pipe_close,
    .read = pipe_read,
    .write = pipe_write,
    .reclaim = pipe_reclaim,
};

static struct inode* init_pipe_inode(struct pipe* pipe, bool writable) {
    struct inode* node = alloc_inode(INODE_PIPE);
    if (!node)
        return NULL;

    init_inode(node, &g_pipe_inode_ops, NULL);
    *inode2pipe(node) = (struct pipe_inode) {
        .pipe = pipe,
        .writable = writable,
    };
    inc_inode_open_count(node);
    pipe->ref_count++;
    if (writable)
        pipe->write_open = true;
    else
        pipe->read_open = true;
    return node;
}

i32 create_pipe(struct inode** read_store, struct inode** write_store) {
    if (!read_store || !write_store || read_store == write_store)
        return -E_INVAL;

    struct pipe* pipe = malloc(sizeof(struct pipe));
    if (!pipe)
        return -E_NO_MEM;
    *pipe = (struct pipe) { 0 };
    init_list(&pipe->read_wait_queue);
    init_list(&pipe->write_wait_queue);

    struct inode* read_node = init_pipe_inode(pipe, false);
    if (!read_node) {
        free(pipe, sizeof(struct pipe));
        return -E_NO_MEM;
    }
    struct inode* write_node = init_pipe_inode(pipe, true);
    if (!write_node) {
        close_vfs_file(read_node);
        return -E_NO_MEM;
    }

    *read_store = read_node;
    *write_store = write_node;
    return 0;
}
