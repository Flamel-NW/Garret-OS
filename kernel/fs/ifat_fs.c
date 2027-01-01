#include "ifat.h"

#include "dev.h"
#include "errno.h"
#include "iobuf.h"
#include "string.h"
#include "pmm.h"
#include "stat.h"
#include "fs.h"
#include "assert.h"


i32 io_ifat_blocks_nolock(struct ifat_fs* ifat, void* buf, u32 block,
        u32 num_blocks, bool write) {
    if (!ifat || !ifat->dev || !buf || !num_blocks)
        return -E_INVAL;

    struct device* dev = ifat->dev;
    if (!dev->io)
        return -E_NA_DEV;
    if (dev->block_size != IFAT_BLOCK_SIZE)
        return -E_INVAL;

    // 首次读取超级块时，卷的总块数还未知。
    bool is_super = !write && block == IFAT_BLOCK_SUPER && num_blocks == 1;
    u64 limit = is_super ? dev->num_blocks : ifat->super.num_blocks;
    if (limit > dev->num_blocks || block >= limit || num_blocks > limit - block)
        return -E_INVAL;

    u64 offset = (u64) block * IFAT_BLOCK_SIZE;
    u64 len = (u64) num_blocks * IFAT_BLOCK_SIZE;
    struct iobuf iob;
    init_iobuf(&iob, buf, len, offset);

    i32 ret = io_dev(dev, &iob, write);
    if (ret)
        return ret;
    return iob.remaining ? -E_UNSPECIFIED : 0;
}

static i32 read_ifat_super(struct ifat_fs* ifat) {
    if (!ifat)
        return -E_INVAL;

    i32 ret = io_ifat_blocks_nolock(ifat, ifat->buf, IFAT_BLOCK_SUPER, 1, false);
    if (ret)
        return ret;

    struct ifat_super super;
    memcpy(&super, ifat->buf, sizeof(super));

    if (super.magic != IFAT_MAGIC || super.version != IFAT_VERSION ||
            super.block_size != IFAT_BLOCK_SIZE)
        return -E_INVAL;

    // 最大块号是 num_blocks - 1，必须小于 FAT 保留值。
    if (super.num_blocks > IFAT_FAT_RESERVED || super.num_blocks > ifat->dev->num_blocks)
        return -E_INVAL;

    u32 num_fat_blocks = count_fat_blocks(super.num_blocks);
    u32 first_data_block = IFAT_BLOCK_FAT + num_fat_blocks;
    if (first_data_block >= super.num_blocks)
        return -E_INVAL;

    // v1 要求超级块头之后的保留区域全部为 0。
    for (u64 i = sizeof(super); i < IFAT_BLOCK_SIZE; i++) {
        if (ifat->buf[i])
            return -E_INVAL;
    }

    ifat->super = super;
    ifat->num_fat_blocks = num_fat_blocks;
    ifat->first_data_block = first_data_block;
    return 0;
}

_Static_assert(IFAT_BLOCK_SIZE == PAGE_SIZE, "invalid iFAT block size");
_Static_assert(MAX_FILE_PATH_LEN < IFAT_BLOCK_SIZE, "symlink target exceeds one block");
_Static_assert(IFAT_BLOCK_FAT == IFAT_BLOCK_INODE_TABLE + 1, "invalid iFAT table layout");

// remaining 是 FAT 中尚未由 inode 解释的已分配数据块数。
static i32 check_ifat_inodes(struct ifat_fs* ifat, u32 remaining) {
    u32 tails[IFAT_INODE_COUNT] = {0};
    for (u32 ino = 0; ino < IFAT_INODE_COUNT; ino++) {
        const struct ifat_disk_inode* inode = &ifat->inode_table[ino];
        if (!inode->type) {
            if (inode->size || inode->first_block || inode->nlinks)
                return -E_INVAL;
            continue;
        }

        if (!ino || !inode->nlinks)
            return -E_INVAL;
        if (inode->type == S_IFDIR) {
            u64 len = sizeof(struct ifat_disk_entry);
            if (inode->nlinks < 2 || inode->size < 2 * len || inode->size % len)
                return -E_INVAL;
        } else if (inode->type == S_IFLNK) {
            if (!inode->size || inode->size > MAX_FILE_PATH_LEN)
                return -E_INVAL;
        } else if (inode->type != S_IFREG) {
            return -E_INVAL;
        }

        if (!inode->size) {
            if (inode->first_block)
                return -E_INVAL;
            continue;
        }

        u64 num_blocks = (inode->size - 1) / IFAT_BLOCK_SIZE + 1;
        if (num_blocks > remaining)
            return -E_INVAL;

        u32 block = inode->first_block;
        for (u64 i = 0; i < num_blocks; i++) {
            if (block < ifat->first_data_block || block >= ifat->super.num_blocks)
                return -E_INVAL;
            tails[ino] = block;
            block = ifat->fat[block];
        }
        if (block != IFAT_FAT_EOC)
            return -E_INVAL;

        // 链接按原始字节保存目标，不含末尾零。挂载时不解析目标，允许悬空链接。
        if (inode->type == S_IFLNK) {
            i32 ret = io_ifat_blocks_nolock(ifat, ifat->buf, inode->first_block, 1, false);
            if (ret)
                return ret;
            for (u64 i = 0; i < inode->size; i++) {
                if (!ifat->buf[i])
                    return -E_INVAL;
            }
        }

        // 两条合法 FAT 链一旦相交，最后一个数据块必然相同。
        for (u32 i = 0; i < ino; i++) {
            if (tails[i] == tails[ino])
                return -E_INVAL;
        }
        remaining -= (u32) num_blocks;
    }
    return remaining ? -E_INVAL : 0;
}

static i32 check_ifat_metadata(struct ifat_fs* ifat) {
    u32 first = ifat->first_data_block;
    u32 total = ifat->super.num_blocks;
    u64 entries = (u64) ifat->num_fat_blocks * IFAT_BLOCK_SIZE / sizeof(u32);
    u32 used = 0;

    for (u64 i = 0; i < entries; i++) {
        u32 next = ifat->fat[i];
        if (i < first || i >= total) {
            if (next != IFAT_FAT_RESERVED)
                return -E_INVAL;
        } else if (next != IFAT_FAT_FREE) {
            if (next != IFAT_FAT_EOC && (next < first || next >= total))
                return -E_INVAL;
            used++;
        }
    }

    i32 ret = check_ifat_inodes(ifat, used);
    if (ret)
        return ret;

    const struct ifat_disk_inode* root = &ifat->inode_table[IFAT_ROOT_INO];
    if (root->type != S_IFDIR)
        return -E_INVAL;

    // 每个目录项都贡献一次链接。先限制临时表大小，再按 inode 核对。
    u64 num_entries = 0, num_links = 0, max_entries = 0;
    for (u32 ino = 1; ino < IFAT_INODE_COUNT; ino++) {
        const struct ifat_disk_inode* inode = &ifat->inode_table[ino];
        num_links += inode->nlinks;
        if (inode->type == S_IFDIR) {
            u64 count = inode->size / sizeof(struct ifat_disk_entry);
            num_entries += count;
            if (count > max_entries)
                max_entries = count;
        }
    }
    if (num_entries != num_links)
        return -E_INVAL;

    // 所有目录共用一张查重表，最多填满一半。
    u32 num_slots = 2 * max_entries;
    u64 size = (u64) num_slots * sizeof(u32);
    u64 num_pages = roundup(size, PAGE_SIZE) / PAGE_SIZE;
    struct page* page = alloc_pages(num_pages);
    if (!page)
        return -E_NO_MEM;

    ret = check_ifat_dirs_nolock(ifat, (u32*) page2va(page), num_slots);
    free_pages(page, num_pages);
    return ret;
}

// 两张表共用一次分配，只能从 inode 表的起始地址释放。
static void free_ifat_tables(struct ifat_fs* ifat) {
    if (!ifat->inode_table)
        return;

    struct page* page = va2page((u64) ifat->inode_table);
    free_pages(page, 1 + ifat->num_fat_blocks);
    ifat->inode_table = NULL;
    ifat->fat = NULL;
}

static i32 sync_ifat(struct fs* fs) {
    struct ifat_fs* ifat = fs2ifat(fs);

    down(&ifat->sem);
    // inode 表和 FAT 在内存与磁盘上都连续。
    u32 num_blocks = 1 + ifat->num_fat_blocks;
    struct ifat_disk_inode* table = ifat->inode_table;
    struct page* copy = NULL;
    for (u32 ino = IFAT_ROOT_INO + 1; ino < IFAT_INODE_COUNT; ino++) {
        if (!table[ino].type || table[ino].nlinks)
            continue;

        // 已删除但仍打开的文件只在本次挂载期间可见。仅从写盘副本中归还其块链。
        if (!copy) {
            copy = alloc_pages(num_blocks);
            if (!copy) {
                up(&ifat->sem);
                return -E_NO_MEM;
            }
            table = (struct ifat_disk_inode*) page2va(copy);
            memcpy(table, ifat->inode_table, (u64) num_blocks * IFAT_BLOCK_SIZE);
        }
        u32* fat = (u32*) ((u8*) table + IFAT_BLOCK_SIZE);
        free_ifat_blocks_nolock(ifat, fat, table[ino].first_block);
        table[ino] = (struct ifat_disk_inode) {0};
    }
    i32 ret = io_ifat_blocks_nolock(ifat, table, IFAT_BLOCK_INODE_TABLE, num_blocks, true);
    if (copy)
        free_pages(copy, num_blocks);

    // 在卷锁内等数据、目录项和两张表一起落盘，再允许下一次修改。
    if (!ret)
        ret = ifat->dev->ioctl ? ioctl_dev(ifat->dev, IOCTL_FLUSH, NULL) : -E_NA_DEV;
    up(&ifat->sem);

    return ret;
}

static i32 get_ifat_root(struct fs* fs, struct inode** node_store) {
    return load_ifat_inode(fs, IFAT_ROOT_INO, node_store);
}

// VFS 已持有设备链表锁，并且已经成功同步卷。
static i32 unmount_ifat(struct fs* fs) {
    struct ifat_fs* ifat = fs2ifat(fs);

    if (!try_down(&ifat->sem))
        return -E_BUSY;

    for (u32 ino = 0; ino < IFAT_INODE_COUNT; ino++) {
        if (ifat->active_inodes[ino]) {
            up(&ifat->sem);
            return -E_BUSY;
        }
    }
    up(&ifat->sem);

    free_ifat_tables(ifat);
    free_page(va2page((u64) ifat->buf));
    free(fs, sizeof(struct fs));
    return 0;
}

static void cleanup_ifat(struct fs* fs) {
    if (sync_ifat(fs))
        WARN("sync_ifat failed during cleanup.");
}

// 仅在挂载时调用，超级块已经校验通过。
static i32 load_ifat_tables(struct ifat_fs* ifat) {
    if (!ifat || !ifat->num_fat_blocks)
        return -E_INVAL;
    if (ifat->inode_table || ifat->fat)
        return -E_BUSY;

    u32 num_blocks = 1 + ifat->num_fat_blocks;
    struct page* page = alloc_pages(num_blocks);
    if (!page)
        return -E_NO_MEM;

    u8* buf = (u8*) page2va(page);
    i32 ret = io_ifat_blocks_nolock(ifat, buf, IFAT_BLOCK_INODE_TABLE, num_blocks, false);
    if (ret) {
        free_pages(page, num_blocks);
        return ret;
    }

    ifat->inode_table = (struct ifat_disk_inode*) buf;
    ifat->fat = (u32*) (buf + IFAT_BLOCK_SIZE);

    ret = check_ifat_metadata(ifat);
    if (ret)
        free_ifat_tables(ifat);
    return ret;
}

i32 mount_ifat(struct device* dev, struct fs** fs_store) {
    if (!dev || !fs_store)
        return -E_INVAL;

    struct fs* fs = alloc_fs(FS_IFAT);
    if (!fs)
        return -E_NO_MEM;

    struct ifat_fs* ifat = fs2ifat(fs);
    memset(ifat, 0, sizeof(struct ifat_fs));
    ifat->dev = dev;
    init_sem(&ifat->sem, 1);

    struct page* page = alloc_page();
    if (!page) {
        free(fs, sizeof(struct fs));
        return -E_NO_MEM;
    }
    ifat->buf = (u8*) page2va(page);

    i32 ret = read_ifat_super(ifat);
    if (!ret)
        ret = load_ifat_tables(ifat);
    if (ret) {
        free_page(page);
        free(fs, sizeof(struct fs));
        return ret;
    }

    fs->sync = sync_ifat;
    fs->get_root = get_ifat_root;
    fs->unmount = unmount_ifat;
    fs->cleanup = cleanup_ifat;
    *fs_store = fs;
    return 0;
}
