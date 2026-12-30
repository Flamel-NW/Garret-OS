#include "dev.h"

#include "assert.h"
#include "errno.h"
#include "ide.h"
#include "iobuf.h"
#include "memlayout.h"
#include "pmm.h"
#include "sem.h"
#include "inode.h"
#include "vfs.h"


#define DISK_BLOCK_SIZE     PAGE_SIZE
#define DISK_BUF_SIZE       (4 * DISK_BLOCK_SIZE)
#define DISK_BLOCK_SECT     (DISK_BLOCK_SIZE / SECTION_SIZE)


static u8* g_disk_buf;
static struct semaphore g_disk_sem;

static i32 disk_open(struct device* dev, u32 open_flags) {
    return 0;
}

static i32 disk_close(struct device* dev) {
    return 0;
}

static void disk_read_blocks_nolock(u64 src_block, u64 num_blocks) {
    ASSERT(src_block <= UINT32_MAX / DISK_BLOCK_SECT);
    ASSERT(num_blocks > 0 && num_blocks <= DISK_BUF_SIZE / DISK_BLOCK_SIZE);

    u32 src_sect = (u32) (src_block * DISK_BLOCK_SECT);
    u64 num_sects = num_blocks * DISK_BLOCK_SECT;

    if (read_ide_sects(DEV_DISK, g_disk_buf, src_sect, num_sects))
        PANIC("read disk blocks failed.");
}

static void disk_write_blocks_nolock(u64 dst_block, u64 num_blocks) {
    ASSERT(dst_block <= UINT32_MAX / DISK_BLOCK_SECT);
    ASSERT(num_blocks > 0 && num_blocks <= DISK_BUF_SIZE / DISK_BLOCK_SIZE);

    u32 dst_sect = (u32) (dst_block * DISK_BLOCK_SECT);
    u64 num_sects = num_blocks * DISK_BLOCK_SECT;

    if (write_ide_sects(DEV_DISK, g_disk_buf, dst_sect, num_sects))
        PANIC("write disk blocks failed.");
}

static i32 disk_io(struct device* dev, struct iobuf* iob, bool write) {
    u64 offset = iob->offset;
    u64 remaining = iob->remaining;
    u64 block = offset / DISK_BLOCK_SIZE;
    u64 num_blocks = remaining / DISK_BLOCK_SIZE;

    // 检查块对齐
    if (offset % DISK_BLOCK_SIZE || remaining % DISK_BLOCK_SIZE)
        return -E_INVAL;

    // 检查是否超出磁盘范围
    if (block > dev->num_blocks || num_blocks > dev->num_blocks - block)
        return -E_INVAL;

    if (!num_blocks)
        return 0;

    i32 ret = 0;

    down(&g_disk_sem);
    while (remaining) {
        u64 len = remaining < DISK_BUF_SIZE ? remaining : DISK_BUF_SIZE;
        u64 copied;
        num_blocks = len / DISK_BLOCK_SIZE;

        if (!write)
            disk_read_blocks_nolock(block, num_blocks);

        ret = move_iobuf(iob, g_disk_buf, len, !write, &copied);
        if (ret)
            break;

        ASSERT(copied == len && copied % DISK_BLOCK_SIZE == 0);

        if (write)
            disk_write_blocks_nolock(block, num_blocks);

        remaining -= copied;
        block += num_blocks;
    }
    up(&g_disk_sem);

    return ret;
}

static i32 disk_ioctl(struct device* dev, i32 op, void* data) {
    return -E_UNIMP;
}

static void init_disk_device(struct device* dev) {
    _Static_assert(DISK_BLOCK_SIZE % SECTION_SIZE == 0, "invalid disk block size");
    _Static_assert(DISK_BUF_SIZE % DISK_BLOCK_SIZE == 0, "invalid disk buffer size");

    if (!check_ide_device(DEV_DISK))
        PANIC("disk device isn't available.");

    dev->num_blocks = count_ide_sects(DEV_DISK) / DISK_BLOCK_SECT;
    dev->block_size = DISK_BLOCK_SIZE;
    dev->open = disk_open;
    dev->close = disk_close;
    dev->io = disk_io;
    dev->ioctl = disk_ioctl;

    init_sem(&g_disk_sem, 1);

    struct page* page = alloc_pages(DISK_BUF_SIZE / PAGE_SIZE);
    if (!page)
        PANIC("alloc disk buffer failed.");

    g_disk_buf = (u8*) page2va(page);
}

void init_dev_disk() {
    struct inode* node = init_dev_inode();
    if (!node)
        PANIC("init disk inode failed.");

    init_disk_device(inode2dev(node));

    if (add_vfs_dev("disk", node, true))
        PANIC("add disk to VFS failed.");
}
