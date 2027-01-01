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

static i32 disk_read_blocks_nolock(u64 src_block, u64 num_blocks) {
    ASSERT(src_block <= UINT32_MAX / DISK_BLOCK_SECT);
    ASSERT(num_blocks > 0 && num_blocks <= DISK_BUF_SIZE / DISK_BLOCK_SIZE);

    u32 src_sect = (u32) (src_block * DISK_BLOCK_SECT);
    u64 num_sects = num_blocks * DISK_BLOCK_SECT;
    return read_ide_sects(DEV_DISK, g_disk_buf, src_sect, num_sects);
}

static i32 disk_write_blocks_nolock(u64 dst_block, u64 num_blocks) {
    ASSERT(dst_block <= UINT32_MAX / DISK_BLOCK_SECT);
    ASSERT(num_blocks > 0 && num_blocks <= DISK_BUF_SIZE / DISK_BLOCK_SIZE);

    u32 dst_sect = (u32) (dst_block * DISK_BLOCK_SECT);
    u64 num_sects = num_blocks * DISK_BLOCK_SECT;
    return write_ide_sects(DEV_DISK, g_disk_buf, dst_sect, num_sects);
}

static i32 disk_io(struct device* dev, struct iobuf* iob, bool write) {
    if (!dev || !iob || (iob->remaining && !iob->base))
        return -E_INVAL;

    if (iob->offset % DISK_BLOCK_SIZE || iob->remaining % DISK_BLOCK_SIZE)
        return -E_INVAL;

    u64 block = iob->offset / DISK_BLOCK_SIZE;
    u64 num_blocks = iob->remaining / DISK_BLOCK_SIZE;
    if (block > dev->num_blocks || num_blocks > dev->num_blocks - block)
        return -E_INVAL;
    if (!num_blocks)
        return 0;

    // IDE 接口用 u32 表示起始扇区号，提前检查最后一块。
    if (block + num_blocks - 1 > UINT32_MAX / DISK_BLOCK_SECT)
        return -E_INVAL;

    i32 ret = 0;
    down(&g_disk_sem);
    while (iob->remaining) {
        u64 len = iob->remaining < DISK_BUF_SIZE ? iob->remaining : DISK_BUF_SIZE;
        num_blocks = len / DISK_BLOCK_SIZE;

        // move_iobuf() 会推进偏移，整批传输成功后再更新调用方的进度。
        struct iobuf next = *iob;
        if (write) {
            ret = move_iobuf(&next, g_disk_buf, len, false, NULL);
            if (!ret)
                ret = disk_write_blocks_nolock(block, num_blocks);
        } else {
            ret = disk_read_blocks_nolock(block, num_blocks);
            if (!ret)
                ret = move_iobuf(&next, g_disk_buf, len, true, NULL);
        }
        if (ret)
            break;

        *iob = next;
        block += num_blocks;
    }
    up(&g_disk_sem);
    return ret;
}

static i32 disk_ioctl(struct device* dev, i32 op, void* data) {
    if (op != IOCTL_FLUSH)
        return -E_UNIMP;

    down(&g_disk_sem);
    i32 ret = flush_ide_device(DEV_DISK);
    up(&g_disk_sem);
    return ret;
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
