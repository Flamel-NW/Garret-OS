#include "dev.h"

#include "assert.h"
#include "errno.h"
#include "inode.h"
#include "iobuf.h"
#include "memlayout.h"
#include "schedule.h"
#include "sync.h"
#include "unistd.h"
#include "vfs.h"
#include "wait.h"


#define STDIN_BUF_SIZE      PAGE_SIZE


static char g_stdin_buf[STDIN_BUF_SIZE];
static u64 g_stdin_read_pos;
static u64 g_stdin_write_pos;
static struct list g_stdin_wait_queue = {
    .prev = &g_stdin_wait_queue,
    .next = &g_stdin_wait_queue,
};

static void wakeup_stdin_reader() {
    // 被 kill 唤醒的进程可能还没来得及移除自己的等待项。
    struct wait* wait = wait_queue_first(&g_stdin_wait_queue);
    while (wait && wait->proc->wait_state != WAIT_KBD)
        wait = wait_queue_next(&g_stdin_wait_queue, wait);
    if (wait)
        wakeup_wait(&g_stdin_wait_queue, wait, WAIT_KBD, true);
}

void write_dev_stdin(char c) {
    if (c == '\0')
        return;

    bool intr_flag = local_intr_save();
    // 缓冲区满时丢弃新字符，避免覆盖尚未读取的输入。
    if (g_stdin_write_pos - g_stdin_read_pos < STDIN_BUF_SIZE) {
        g_stdin_buf[g_stdin_write_pos % STDIN_BUF_SIZE] = c;
        g_stdin_write_pos++;
        wakeup_stdin_reader();
    }
    local_intr_restore(intr_flag);
}

static i32 stdin_open(struct device* dev, u32 open_flags) {
    return open_flags == O_RDONLY ? 0 : -E_INVAL;
}

static i32 stdin_close(struct device* dev) {
    return 0;
}

static i32 stdin_io(struct device* dev, struct iobuf* iob, bool write) {
    if (!dev || !iob || write)
        return -E_INVAL;

    u64 len = iob->remaining;
    if ((len && !iob->base) || len > UINT64_MAX - iob->offset)
        return -E_INVAL;

    u64 copied = 0;
    bool intr_flag = local_intr_save();
    while (copied < len && !(g_curr_proc->flags & PROC_FLAG_EXIT)) {
        if (g_stdin_read_pos != g_stdin_write_pos) {
            iob->base[copied++] = g_stdin_buf[g_stdin_read_pos % STDIN_BUF_SIZE];
            g_stdin_read_pos++;
            continue;
        }

        struct wait wait;
        add_curr_wait(&g_stdin_wait_queue, &wait, WAIT_KBD);
        local_intr_restore(intr_flag);

        schedule();

        intr_flag = local_intr_save();
        del_curr_wait(&g_stdin_wait_queue, &wait);
        if (wait.wakeup_state != WAIT_KBD)
            break;

        // 输入唤醒后若在调度前被 kill，把未读字符留给下一个读者。
        if ((g_curr_proc->flags & PROC_FLAG_EXIT) && g_stdin_read_pos != g_stdin_write_pos)
            wakeup_stdin_reader();
    }
    local_intr_restore(intr_flag);

    skip_iobuf(iob, copied);
    return copied == len ? 0 : -E_KILLED;
}

static i32 stdin_ioctl(struct device* dev, i32 op, void* data) {
    return -E_INVAL;
}

static void init_stdin_device(struct device* dev) {
    dev->num_blocks = 0;
    dev->block_size = 1;
    dev->open = stdin_open;
    dev->close = stdin_close;
    dev->io = stdin_io;
    dev->ioctl = stdin_ioctl;
}

void init_dev_stdin() {
    struct inode* node = init_dev_inode();
    if (!node)
        PANIC("init stdin inode failed.");

    init_stdin_device(inode2dev(node));

    if (add_vfs_dev("stdin", node, false))
        PANIC("add stdin to VFS failed.");
}
