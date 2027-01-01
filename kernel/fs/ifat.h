#ifndef __KERNEL_FS_IFAT_H__
#define __KERNEL_FS_IFAT_H__

#include "defs.h"

#include "unistd.h"
#include "sem.h"

#define IFAT_MAGIC              0x54414669U     // 小端字节序下为 "iFAT"
#define IFAT_VERSION            1U
#define IFAT_BLOCK_SIZE         4096U

#define IFAT_BLOCK_SUPER        0U
#define IFAT_BLOCK_INODE_TABLE  1U
#define IFAT_BLOCK_FAT          2U              // FAT 起始块

#define IFAT_INODE_COUNT        256U
#define IFAT_ROOT_INO           1U

#define IFAT_FAT_FREE           0U
#define IFAT_FAT_RESERVED       0xFFFFFFFEU
#define IFAT_FAT_EOC            0xFFFFFFFFU


struct fs;
struct device;
struct inode;

struct ifat_super {
    u32 magic;
    u32 version;
    u32 block_size;
    u32 num_blocks;
};

struct ifat_disk_inode {
    u64 size;
    u32 first_block;    // 空文件为 0
    u16 type;           // 0 为空闲，已分配时为 S_IFREG、S_IFDIR 或 S_IFLNK
    u16 nlinks;
};

struct ifat_disk_entry {
    u32 ino;
    char name[MAX_FILE_NAME_LEN + 1];
};

struct ifat_inode {
    struct ifat_disk_inode* disk_inode;
    u32 ino;
    u32 reclaim_count;
    u32 cached_index;       // 文件内的逻辑块号
    u32 cached_block;       // 对应的磁盘块号，0 表示缓存无效
};

struct ifat_fs {
    struct ifat_super super;
    struct device* dev;
    u32 num_fat_blocks;
    u32 first_data_block;

    struct ifat_disk_inode* inode_table;
    u32* fat;
    u8* buf;                // 整块读写的临时缓冲区

    struct inode* active_inodes[IFAT_INODE_COUNT];
    struct semaphore sem;
};


_Static_assert(sizeof(struct ifat_super) == 16, "invalid iFAT super header");
_Static_assert(sizeof(struct ifat_disk_inode) == 16, "invalid iFAT inode size");
_Static_assert(sizeof(struct ifat_disk_inode) * IFAT_INODE_COUNT == IFAT_BLOCK_SIZE,
               "invalid iFAT inode table size");
_Static_assert(sizeof(struct ifat_disk_entry) == 260, "invalid iFAT directory entry");


static inline u32 count_fat_blocks(u32 num_blocks) {
    u64 entries = IFAT_BLOCK_SIZE / sizeof(u32);
    return roundup(num_blocks, entries) / entries;
}

i32 mount_ifat(struct device* dev, struct fs** fs_store);

// 挂载时独占卷，挂载完成后由调用方持有卷锁。
i32 io_ifat_blocks_nolock(struct ifat_fs* ifat, void* buf, u32 block, u32 num_blocks, bool write);

// 在指定的 FAT 中释放从 block 开始的块链，可用于同步时的元数据副本。
void free_ifat_blocks_nolock(const struct ifat_fs* ifat, u32* fat, u32 block);

// 仅在挂载时调用，slots 是各目录共用的临时查重表。
i32 check_ifat_dirs_nolock(struct ifat_fs* ifat, u32* slots, u32 num_slots);

// 成功时返回一个由调用方持有的 inode 引用。
i32 load_ifat_inode(struct fs* fs, u32 ino, struct inode** node_store);

#endif // __KERNEL_FS_IFAT_H__
