#include "ifat.h"

#include "assert.h"
#include "errno.h"
#include "fs.h"
#include "inode.h"
#include "stat.h"
#include "string.h"
#include "iobuf.h"
#include "pmm.h"


static i32 ifat_open(struct inode* node, u32 open_flags);
static i32 ifat_close(struct inode* node);
static i32 ifat_read(struct inode* node, struct iobuf* iob);
static i32 ifat_write(struct inode* node, struct iobuf* iob);
static i32 ifat_dir_io(struct inode* node, struct iobuf* iob);
static i32 ifat_fstat(struct inode* node, struct stat* stat);
static i32 ifat_fsync(struct inode* node);
static i32 ifat_get_type(struct inode* node, u32* type_store);
static i32 ifat_reclaim(struct inode* node);
static i32 ifat_try_seek(struct inode* node, i64 offset);
static i32 ifat_truncate(struct inode* node, i64 len);
static i32 ifat_lookup(struct inode* node, char* name, struct inode** node_store);
static i32 ifat_get_dir_entry(struct inode* node, struct iobuf* iob);
static i32 ifat_create(struct inode* node, const char* name, bool excl, struct inode** node_store);
static i32 ifat_mkdir(struct inode* node, const char* name);
static i32 ifat_rmdir(struct inode* node, const char* name);
static i32 ifat_link(struct inode* node, const char* name, struct inode* target);
static i32 ifat_symlink(struct inode* node, const char* name, const char* target);
static i32 ifat_unlink(struct inode* node, const char* name, struct inode* expected);
static i32 ifat_rename(struct inode* old_dir, const char* old_name,
        struct inode* new_dir, const char* new_name);
static i32 ifat_get_path(struct inode* node, struct iobuf* iob);


static const struct inode_ops g_ifat_file_ops = {
    .magic = INODE_OPS_MAGIC,
    .open = ifat_open,
    .close = ifat_close,
    .read = ifat_read,
    .write = ifat_write,
    .fstat = ifat_fstat,
    .fsync = ifat_fsync,
    .get_type = ifat_get_type,
    .reclaim = ifat_reclaim,
    .try_seek = ifat_try_seek,
    .truncate = ifat_truncate,
    .lookup = ifat_lookup,
    .get_dir_entry = ifat_get_dir_entry,
    .create = ifat_create,
    .link = ifat_link,
    .symlink = ifat_symlink,
    .unlink = ifat_unlink,
    .get_path = ifat_get_path,
};

static const struct inode_ops g_ifat_dir_ops = {
    .magic = INODE_OPS_MAGIC,
    .open = ifat_open,
    .close = ifat_close,
    .read = ifat_dir_io,
    .write = ifat_dir_io,
    .fstat = ifat_fstat,
    .fsync = ifat_fsync,
    .get_type = ifat_get_type,
    .reclaim = ifat_reclaim,
    .try_seek = ifat_try_seek,
    .truncate = ifat_truncate,
    .lookup = ifat_lookup,
    .get_dir_entry = ifat_get_dir_entry,
    .create = ifat_create,
    .mkdir = ifat_mkdir,
    .rmdir = ifat_rmdir,
    .rename = ifat_rename,
    .link = ifat_link,
    .symlink = ifat_symlink,
    .unlink = ifat_unlink,
    .get_path = ifat_get_path,
};


// 调用方已持有卷锁。
static i32 load_ifat_inode_nolock(struct fs* fs, u32 ino, struct inode** node_store) {
    struct ifat_fs* ifat = fs2ifat(fs);
    if (!node_store || !ino || ino >= IFAT_INODE_COUNT || !ifat->inode_table)
        return -E_INVAL;

    struct ifat_disk_inode* disk_inode = &ifat->inode_table[ino];
    if (!disk_inode->type || !disk_inode->nlinks)
        return -E_NOENT;

    struct inode* node = ifat->active_inodes[ino];
    if (node) {
        u32 ref_count = inc_inode_ref_count(node);
        if (!ref_count)
            return -E_MAX_OPEN;

        // 引用从 0 恢复到 1 时，旧的回收操作可能仍在等待卷锁。
        if (ref_count == 1)
            inode2ifat(node)->reclaim_count++;
    } else {
        const struct inode_ops* ops;
        if (disk_inode->type == S_IFREG || disk_inode->type == S_IFLNK)
            ops = &g_ifat_file_ops;
        else if (disk_inode->type == S_IFDIR)
            ops = &g_ifat_dir_ops;
        else
            return -E_INVAL;

        node = alloc_inode(INODE_IFAT);
        if (!node)
            return -E_NO_MEM;

        init_inode(node, ops, fs);
        *inode2ifat(node) = (struct ifat_inode) {
            .disk_inode = disk_inode,
            .ino = ino,
            .reclaim_count = 1,
        };
        ifat->active_inodes[ino] = node;
    }

    *node_store = node;
    return 0;
}

i32 load_ifat_inode(struct fs* fs, u32 ino, struct inode** node_store) {
    if (!fs || fs->type != FS_IFAT)
        return -E_INVAL;

    struct ifat_fs* ifat = fs2ifat(fs);
    down(&ifat->sem);
    i32 ret = load_ifat_inode_nolock(fs, ino, node_store);
    up(&ifat->sem);
    return ret;
}

static i32 ifat_get_type(struct inode* node, u32* type_store) {
    if (!type_store)
        return -E_INVAL;

    struct ifat_fs* ifat = fs2ifat(node->fs);
    down(&ifat->sem);
    *type_store = inode2ifat(node)->disk_inode->type;
    up(&ifat->sem);
    return 0;
}

static i32 ifat_open(struct inode* node, u32 open_flags) {
    u32 type;
    i32 ret = ifat_get_type(node, &type);
    if (ret)
        return ret;

    u32 mode = open_flags & O_ACCMODE;
    if (type == S_IFDIR && (mode != O_RDONLY || (open_flags & (O_APPEND | O_TRUNC))))
        return -E_IS_DIR;
    if (type == S_IFLNK && (mode != O_RDONLY || (open_flags & (O_APPEND | O_TRUNC))))
        return -E_INVAL;
    return 0;
}

static i32 ifat_close(struct inode* node) {
    ASSERT(!node->open_count);
    return 0;
}

static i32 ifat_fsync(struct inode* node) {
    struct fs* fs = node->fs;
    ASSERT(fs != NULL && fs->sync != NULL);
    return fs->sync(fs);
}

static i32 ifat_fstat(struct inode* node, struct stat* stat) {
    if (!stat)
        return -E_INVAL;

    struct ifat_fs* ifat = fs2ifat(node->fs);
    memset(stat, 0, sizeof(struct stat));

    down(&ifat->sem);
    const struct ifat_disk_inode* disk_inode = inode2ifat(node)->disk_inode;
    stat->st_mode = disk_inode->type;
    stat->st_ino = inode2ifat(node)->ino;
    stat->st_nlinks = disk_inode->nlinks;
    stat->st_size = disk_inode->size;
    stat->st_blocks = roundup(disk_inode->size, IFAT_BLOCK_SIZE) / IFAT_BLOCK_SIZE;
    up(&ifat->sem);
    return 0;
}

// 以下块链操作均由调用方持有卷锁。
static bool check_ifat_data_block(const struct ifat_fs* ifat, u32 block) {
    return block >= ifat->first_data_block && block < ifat->super.num_blocks;
}

// 只定位已经分配的逻辑块，index 从 0 开始。
static i32 get_ifat_block_nolock(struct ifat_fs* ifat, struct ifat_inode* info, u64 index, u32* block_store) {
    if (!block_store || index >= ifat->super.num_blocks - ifat->first_data_block)
        return -E_INVAL;

    u32 pos = 0;
    u32 block = info->disk_inode->first_block;
    if (info->cached_block && info->cached_index <= index) {
        pos = info->cached_index;
        block = info->cached_block;
    }

    while (true) {
        if (!check_ifat_data_block(ifat, block))
            return -E_INVAL;

        u32 next = ifat->fat[block];
        if (next != IFAT_FAT_EOC && !check_ifat_data_block(ifat, next))
            return -E_INVAL;

        if (pos == index)
            break;

        block = next;
        pos++;
    }

    info->cached_index = pos;
    info->cached_block = block;
    *block_store = block;
    return 0;
}

// 返回保存第 index 块编号的位置，允许 index 正好位于链尾之后。
static u32* get_ifat_link_nolock(struct ifat_fs* ifat, struct ifat_inode* info, u64 index) {
    if (!index)
        return &info->disk_inode->first_block;

    u32 prev;
    if (get_ifat_block_nolock(ifat, info, index - 1, &prev))
        return NULL;
    return &ifat->fat[prev];
}

// 只允许在链尾追加一块。分配过程中会覆盖卷的临时缓冲区。
static i32 alloc_ifat_block_nolock(struct ifat_fs* ifat, struct ifat_inode* info, u64 index, u32* block_store) {
    if (index >= ifat->super.num_blocks - ifat->first_data_block)
        return -E_NO_SPACE;

    u32* link = get_ifat_link_nolock(ifat, info, index);
    if (!link || *link != (index ? IFAT_FAT_EOC : 0))
        return -E_INVAL;

    for (u32 block = ifat->first_data_block; block < ifat->super.num_blocks; block++) {
        if (ifat->fat[block] != IFAT_FAT_FREE)
            continue;

        ifat->fat[block] = IFAT_FAT_EOC;
        memset(ifat->buf, 0, IFAT_BLOCK_SIZE);
        i32 ret = io_ifat_blocks_nolock(ifat, ifat->buf, block, 1, true);
        if (ret) {
            ifat->fat[block] = IFAT_FAT_FREE;
            return ret;
        }

        *link = block;
        info->cached_index = (u32) index;
        info->cached_block = block;
        if (block_store)
            *block_store = block;
        return 0;
    }
    return -E_NO_SPACE;
}

void free_ifat_blocks_nolock(const struct ifat_fs* ifat, u32* fat, u32 block) {
    u64 remaining = ifat->super.num_blocks - ifat->first_data_block;
    while (block && block != IFAT_FAT_EOC) {
        ASSERT(remaining > 0);
        ASSERT(check_ifat_data_block(ifat, block));

        u32 next = fat[block];
        ASSERT(next != IFAT_FAT_FREE);
        fat[block] = IFAT_FAT_FREE;
        block = next;
        remaining--;
    }
}

// 保留已有的前 keep 块，keep 为 0 时释放整条链。
static void free_ifat_chain_nolock(struct ifat_fs* ifat, struct ifat_inode* info, u64 keep) {
    u32* link = get_ifat_link_nolock(ifat, info, keep);
    ASSERT(link != NULL);

    u32 block = *link;
    *link = keep ? IFAT_FAT_EOC : 0;
    info->cached_index = 0;
    info->cached_block = 0;
    free_ifat_blocks_nolock(ifat, ifat->fat, block);
}

// 从 size 起清零所在块的剩余部分，调用方已持有卷锁。
static i32 clear_ifat_tail_nolock(struct ifat_fs* ifat, struct ifat_inode* info, u64 size) {
    u64 offset = size % IFAT_BLOCK_SIZE;
    if (!offset)
        return 0;

    u32 block;
    i32 ret = get_ifat_block_nolock(ifat, info, size / IFAT_BLOCK_SIZE, &block);
    if (ret)
        return ret;

    ret = io_ifat_blocks_nolock(ifat, ifat->buf, block, 1, false);
    if (ret)
        return ret;

    memset(ifat->buf + offset, 0, IFAT_BLOCK_SIZE - offset);
    return io_ifat_blocks_nolock(ifat, ifat->buf, block, 1, true);
}

// 调用方已持有卷锁，iob 的数据缓冲区不能与 ifat->buf 重叠。
static i32 io_ifat_inode_nolock(struct ifat_fs* ifat, struct ifat_inode* info,
        struct iobuf* iob, bool write) {
    if (!iob || (iob->remaining && !iob->base))
        return -E_INVAL;

    u64 remaining = iob->remaining;
    if (!remaining)
        return 0;

    struct ifat_disk_inode* disk_inode = info->disk_inode;
    i32 ret = 0;
    if (!write) {
        if (iob->offset >= disk_inode->size)
            return 0;
        if (remaining > disk_inode->size - iob->offset)
            remaining = disk_inode->size - iob->offset;
    } else if (iob->append) {
        // 持有卷锁时确定追加位置，防止多个描述符写到同一个文件尾。
        iob->offset = disk_inode->size;
    } else if (iob->offset > disk_inode->size) {
        if (iob->offset / IFAT_BLOCK_SIZE >= ifat->super.num_blocks - ifat->first_data_block)
            return -E_NO_SPACE;

        ret = clear_ifat_tail_nolock(ifat, info, disk_inode->size);
        if (ret)
            return ret;
    }

    u64 num_blocks = roundup(disk_inode->size, IFAT_BLOCK_SIZE) / IFAT_BLOCK_SIZE;
    u64 keep = num_blocks;
    while (remaining) {
        u64 index = iob->offset / IFAT_BLOCK_SIZE;
        u32 block;
        bool is_new = write && index >= num_blocks;
        if (is_new) {
            ret = alloc_ifat_block_nolock(ifat, info, num_blocks, &block);
            if (ret)
                break;

            // 新块已经清零。尚未到达写入位置时继续补齐块链。
            num_blocks++;
            if (index >= num_blocks)
                continue;
        } else {
            ret = get_ifat_block_nolock(ifat, info, index, &block);
            if (ret)
                break;
        }

        u64 offset = iob->offset % IFAT_BLOCK_SIZE;
        u64 len = IFAT_BLOCK_SIZE - offset;
        if (len > remaining)
            len = remaining;

        if (len == IFAT_BLOCK_SIZE) {
            ret = io_ifat_blocks_nolock(ifat, iob->base, block, 1, write);
        } else {
            // 刚分配的块在 ifat->buf 中已有一整块零。
            if (!is_new) {
                ret = io_ifat_blocks_nolock(ifat, ifat->buf, block, 1, false);
                if (ret)
                    break;
            }

            if (write) {
                memcpy(ifat->buf + offset, iob->base, len);
                ret = io_ifat_blocks_nolock(ifat, ifat->buf, block, 1, true);
            } else {
                memcpy(iob->base, ifat->buf + offset, len);
            }
        }
        if (ret)
            break;

        skip_iobuf(iob, len);
        remaining -= len;
        if (write && iob->offset > disk_inode->size)
            disk_inode->size = iob->offset;
        keep = num_blocks;
    }

    if (num_blocks > keep)
        free_ifat_chain_nolock(ifat, info, keep);
    return ret;
}

static i32 ifat_read(struct inode* node, struct iobuf* iob) {
    struct ifat_fs* ifat = fs2ifat(node->fs);

    down(&ifat->sem);
    i32 ret = io_ifat_inode_nolock(ifat, inode2ifat(node), iob, false);
    up(&ifat->sem);
    return ret;
}

static i32 ifat_write(struct inode* node, struct iobuf* iob) {
    struct ifat_fs* ifat = fs2ifat(node->fs);

    down(&ifat->sem);
    struct ifat_inode* info = inode2ifat(node);
    i32 ret = info->disk_inode->type == S_IFREG
        ? io_ifat_inode_nolock(ifat, info, iob, true) : -E_INVAL;
    up(&ifat->sem);
    return ret;
}

static i32 ifat_dir_io(struct inode* node, struct iobuf* iob) {
    return -E_IS_DIR;
}

static i32 check_ifat_size(const struct ifat_fs* ifat, i64 size) {
    if (size < 0)
        return -E_INVAL;

    u64 num_blocks = ifat->super.num_blocks - ifat->first_data_block;
    return (u64) size > num_blocks * IFAT_BLOCK_SIZE ? -E_TOO_BIG : 0;
}

static i32 ifat_try_seek(struct inode* node, i64 offset) {
    struct ifat_fs* ifat = fs2ifat(node->fs);

    down(&ifat->sem);
    i32 ret = -E_SEEK;
    if (inode2ifat(node)->disk_inode->type != S_IFDIR)
        ret = check_ifat_size(ifat, offset);
    up(&ifat->sem);
    return ret;
}

// 调用方已持有卷锁。目录维护也可以复用这个函数。
static i32 truncate_ifat_inode_nolock(struct ifat_fs* ifat, struct ifat_inode* info, i64 len) {
    i32 ret = check_ifat_size(ifat, len);
    if (ret)
        return ret;

    struct ifat_disk_inode* disk_inode = info->disk_inode;
    u64 old_size = disk_inode->size;
    u64 size = (u64) len;
    if (size == old_size)
        return 0;

    u64 old_blocks = roundup(old_size, IFAT_BLOCK_SIZE) / IFAT_BLOCK_SIZE;
    u64 new_blocks = roundup(size, IFAT_BLOCK_SIZE) / IFAT_BLOCK_SIZE;

    // 缩短时清零新文件尾，扩展时清零旧文件尾。
    u64 tail = size < old_size ? size : old_size;
    ret = clear_ifat_tail_nolock(ifat, info, tail);
    if (ret)
        return ret;

    if (new_blocks < old_blocks) {
        free_ifat_chain_nolock(ifat, info, new_blocks);
    } else {
        for (u64 index = old_blocks; index < new_blocks; index++) {
            ret = alloc_ifat_block_nolock(ifat, info, index, NULL);
            if (ret) {
                if (index > old_blocks)
                    free_ifat_chain_nolock(ifat, info, old_blocks);
                return ret;
            }
        }
    }

    disk_inode->size = size;
    info->cached_index = 0;
    info->cached_block = 0;
    return 0;
}

static i32 ifat_truncate(struct inode* node, i64 len) {
    struct ifat_fs* ifat = fs2ifat(node->fs);
    struct ifat_inode* info = inode2ifat(node);

    down(&ifat->sem);
    i32 ret = info->disk_inode->type == S_IFDIR ? -E_IS_DIR : -E_INVAL;
    if (info->disk_inode->type == S_IFREG)
        ret = truncate_ifat_inode_nolock(ifat, info, len);
    up(&ifat->sem);
    return ret;
}

static i32 check_ifat_name(const char* name) {
    if (!name || !*name)
        return -E_INVAL;

    for (u32 i = 0; i <= MAX_FILE_NAME_LEN; i++) {
        if (!name[i])
            return 0;
        if (name[i] == '/' || name[i] == ':')
            return -E_INVAL;
    }
    return -E_TOO_BIG;
}

// 调用方已持有卷锁。index 是目录项序号，记录可以跨块。
static i32 read_ifat_dir_entry_nolock(struct ifat_fs* ifat, struct ifat_inode* info,
        u64 index, struct ifat_disk_entry* entry) {
    const struct ifat_disk_inode* dir = info->disk_inode;
    if (dir->type != S_IFDIR)
        return -E_NOT_DIR;

    u64 len = sizeof(*entry);
    if (dir->size < 2 * len || dir->size % len)
        return -E_INVAL;
    if (index >= dir->size / len)
        return -E_NOENT;

    struct iobuf iob;
    init_iobuf(&iob, entry, len, index * len);
    i32 ret = io_ifat_inode_nolock(ifat, info, &iob, false);
    if (ret)
        return ret;
    if (iob.remaining || !entry->ino || entry->ino >= IFAT_INODE_COUNT ||
            check_ifat_name(entry->name))
        return -E_INVAL;

    const struct ifat_disk_inode* target = &ifat->inode_table[entry->ino];
    if (!target->nlinks || (target->type != S_IFREG && target->type != S_IFDIR &&
            target->type != S_IFLNK))
        return -E_INVAL;

    if (index == 0) {
        if (strcmp(entry->name, ".") || entry->ino != info->ino)
            return -E_INVAL;
    } else if (index == 1) {
        if (strcmp(entry->name, "..") || target->type != S_IFDIR)
            return -E_INVAL;
        if (info->ino == IFAT_ROOT_INO && entry->ino != IFAT_ROOT_INO)
            return -E_INVAL;
    } else if (!strcmp(entry->name, ".") || !strcmp(entry->name, "..")) {
        return -E_INVAL;
    }
    return 0;
}

// 调用方已持有卷锁。只允许覆盖普通目录项或在末尾追加，失败时由调用方回滚。
static i32 write_ifat_dir_entry_nolock(struct ifat_fs* ifat, struct ifat_inode* info,
        u64 index, const char* name, u32 ino) {
    const struct ifat_disk_inode* dir = info->disk_inode;
    if (dir->type != S_IFDIR)
        return -E_NOT_DIR;

    u64 len = sizeof(struct ifat_disk_entry);
    if (dir->size % len || index < 2 || index > dir->size / len)
        return -E_INVAL;
    if (!ino || ino >= IFAT_INODE_COUNT || !ifat->inode_table[ino].nlinks)
        return -E_INVAL;

    i32 ret = check_ifat_name(name);
    if (ret)
        return ret;
    if (!strcmp(name, ".") || !strcmp(name, ".."))
        return -E_INVAL;

    struct ifat_disk_entry entry = { .ino = ino };
    strcpy(entry.name, name);

    struct iobuf iob;
    init_iobuf(&iob, &entry, len, index * len);
    ret = io_ifat_inode_nolock(ifat, info, &iob, true);
    if (ret)
        return ret;
    return iob.remaining ? -E_UNSPECIFIED : 0;
}

// 调用方已持有卷锁。删除目录项时还需要它的序号。
static i32 lookup_ifat_dir_entry_nolock(struct ifat_fs* ifat, struct ifat_inode* info,
        const char* name, u32* ino_store, u64* index_store) {
    i32 ret = check_ifat_name(name);
    if (ret)
        return ret;

    struct ifat_disk_entry entry;
    u64 index = 0;
    while (true) {
        ret = read_ifat_dir_entry_nolock(ifat, info, index, &entry);
        if (ret)
            return ret;
        if (!strcmp(name, entry.name))
            break;
        index++;
    }

    if (ino_store)
        *ino_store = entry.ino;
    if (index_store)
        *index_store = index;
    return 0;
}

// slots 只保存普通目录项的序号，0 表示空槽。散列冲突时比较完整名称。
static i32 check_ifat_dir_name_nolock(struct ifat_fs* ifat, struct ifat_inode* dir,
        const char* name, u32 index, u32* slots, u32 num_slots) {
    const u32 base = 31;
    u32 hash = 0;
    for (u32 i = 0; name[i]; i++)
        hash = hash * base + (u8) name[i];

    u32 slot = hash % num_slots;
    while (slots[slot]) {
        struct ifat_disk_entry entry;
        i32 ret = read_ifat_dir_entry_nolock(ifat, dir, slots[slot], &entry);
        if (ret)
            return ret;
        if (!strcmp(name, entry.name))
            return -E_INVAL;
        slot = (slot + 1) % num_slots;
    }
    slots[slot] = index;
    return 0;
}

// 挂载时独占卷，已校验 inode 表、FAT 和根目录类型。
i32 check_ifat_dirs_nolock(struct ifat_fs* ifat, u32* slots, u32 num_slots) {
    u32 parents[IFAT_INODE_COUNT] = {0};
    u32 nlinks[IFAT_INODE_COUNT] = {0};
    u32 queue[IFAT_INODE_COUNT];
    u32 head = 0, tail = 0;

    parents[IFAT_ROOT_INO] = IFAT_ROOT_INO;
    queue[tail++] = IFAT_ROOT_INO;
    while (head < tail) {
        u32 ino = queue[head++];
        struct ifat_inode dir = {
            .disk_inode = &ifat->inode_table[ino],
            .ino = ino,
        };
        u64 count = dir.disk_inode->size / sizeof(struct ifat_disk_entry);
        if (count > num_slots / 2)
            return -E_INVAL;

        // 查重时回读旧记录，保留顺序遍历的块缓存。
        struct ifat_inode probe = dir;
        memset(slots, 0, (u64) num_slots * sizeof(*slots));
        for (u32 index = 0; index < count; index++) {
            struct ifat_disk_entry entry;
            i32 ret = read_ifat_dir_entry_nolock(ifat, &dir, index, &entry);
            if (ret)
                return ret;

            const struct ifat_disk_inode* target = &ifat->inode_table[entry.ino];
            if (++nlinks[entry.ino] > target->nlinks)
                return -E_INVAL;
            if (index == 1 && entry.ino != parents[ino])
                return -E_INVAL;
            if (index < 2)
                continue;

            ret = check_ifat_dir_name_nolock(ifat, &probe, entry.name, index,
                    slots, num_slots);
            if (ret)
                return ret;

            if (target->type == S_IFDIR) {
                if (parents[entry.ino])
                    return -E_INVAL;
                parents[entry.ino] = ino;
                queue[tail++] = entry.ino;
            }
        }
    }

    for (u32 ino = 1; ino < IFAT_INODE_COUNT; ino++) {
        if (nlinks[ino] != ifat->inode_table[ino].nlinks)
            return -E_INVAL;
    }
    return 0;
}

static i32 ifat_lookup(struct inode* node, char* name, struct inode** node_store) {
    if (!node_store)
        return -E_INVAL;

    struct ifat_fs* ifat = fs2ifat(node->fs);
    u32 ino;

    down(&ifat->sem);
    i32 ret = lookup_ifat_dir_entry_nolock(ifat, inode2ifat(node), name, &ino, NULL);
    if (!ret)
        ret = load_ifat_inode_nolock(node->fs, ino, node_store);
    up(&ifat->sem);
    return ret;
}

// 调用方已持有卷锁。从缓冲区末尾向前拼接卷内路径。
static i32 get_ifat_dir_path_nolock(struct ifat_fs* ifat, const struct ifat_inode* info,
        char* path, u64* start_store) {
    if (info->disk_inode->type != S_IFDIR)
        return -E_NOT_DIR;

    struct ifat_inode dir = *info;
    struct ifat_disk_entry entry;
    bool visited[IFAT_INODE_COUNT] = {0};
    u64 start = MAX_FILE_PATH_LEN;
    path[start] = '\0';

    while (dir.ino != IFAT_ROOT_INO) {
        u32 ino = dir.ino;
        visited[ino] = true;

        // 序号为 1 的目录项是 ".."，读取时已校验父目录编号和类型。
        i32 ret = read_ifat_dir_entry_nolock(ifat, &dir, 1, &entry);
        if (ret)
            return ret;
        if (visited[entry.ino])
            return -E_INVAL;

        // 切换到父目录时，不能沿用子目录的块定位缓存。
        dir = (struct ifat_inode) {
            .disk_inode = &ifat->inode_table[entry.ino],
            .ino = entry.ino,
        };

        // 跳过 "." 和 ".."，通过子目录编号找回名称。
        u64 index = 2;
        do {
            ret = read_ifat_dir_entry_nolock(ifat, &dir, index, &entry);
            if (ret)
                return ret;
            index++;
        } while (entry.ino != ino);

        u64 len = strlen(entry.name);
        if (len + 1 > start)
            return -E_TOO_BIG;

        start -= len;
        memcpy(path + start, entry.name, len);
        path[--start] = '/';
    }

    if (start == MAX_FILE_PATH_LEN)
        path[--start] = '/';

    *start_store = start;
    return 0;
}

static i32 ifat_get_path(struct inode* node, struct iobuf* iob) {
    _Static_assert(MAX_FILE_PATH_LEN + 1 <= PAGE_SIZE, "path exceeds one page");

    if (!iob || !iob->base)
        return -E_INVAL;

    struct page* page = alloc_page();
    if (!page)
        return -E_NO_MEM;

    char* path = (char*) page2va(page);
    struct ifat_fs* ifat = fs2ifat(node->fs);
    u64 start;

    down(&ifat->sem);
    i32 ret = get_ifat_dir_path_nolock(ifat, inode2ifat(node), path, &start);
    up(&ifat->sem);

    if (!ret) {
        // start 也是完整路径中还能留给设备名和冒号的字节数。
        u64 len = MAX_FILE_PATH_LEN - start + 1;
        if (iobuf_used(iob) > start)
            ret = -E_TOO_BIG;
        else if (iob->remaining < len)
            ret = -E_NO_MEM;
        else
            ret = move_iobuf(iob, path + start, len, true, NULL);
    }

    free_page(page);
    return ret;
}

static i32 ifat_get_dir_entry(struct inode* node, struct iobuf* iob) {
    if (!iob || !iob->base)
        return -E_INVAL;

    struct ifat_fs* ifat = fs2ifat(node->fs);
    struct ifat_disk_entry entry;

    down(&ifat->sem);
    i32 ret = read_ifat_dir_entry_nolock(ifat, inode2ifat(node), iob->offset, &entry);
    up(&ifat->sem);
    if (ret)
        return ret;

    u64 len = strlen(entry.name) + 1;
    if (iob->remaining < len)
        return -E_NO_MEM;
    return move_iobuf(iob, entry.name, len, true, NULL);
}

// 调用方持有卷锁，负责在目录项创建失败时归还槽位。
static i32 alloc_ifat_disk_inode_nolock(struct ifat_fs* ifat, u16 type, u32* ino_store) {
    for (u32 ino = IFAT_ROOT_INO + 1; ino < IFAT_INODE_COUNT; ino++) {
        struct ifat_disk_inode* disk_inode = &ifat->inode_table[ino];
        if (disk_inode->type)
            continue;

        ASSERT(!ifat->active_inodes[ino]);
        *disk_inode = (struct ifat_disk_inode) {
            .type = type,
            .nlinks = type == S_IFDIR ? 2 : 1, // 目录还要计入 "."
        };
        *ino_store = ino;
        return 0;
    }
    return -E_NO_SPACE;
}

// 调用方已持有卷锁，并确认没有引用会继续访问该 inode。
static void free_ifat_disk_inode_nolock(struct ifat_fs* ifat, struct ifat_inode* info) {
    free_ifat_chain_nolock(ifat, info, 0);
    *info->disk_inode = (struct ifat_disk_inode) {0};
}

// 目录项可能跨块。追加失败时只需恢复原长度并释放新增块，无需再次访问设备。
static i32 append_ifat_dir_entry_nolock(struct inode* node, const char* name, u32 ino,
        struct inode** node_store) {
    struct ifat_fs* ifat = fs2ifat(node->fs);
    struct ifat_inode* dir = inode2ifat(node);
    u64 old_size = dir->disk_inode->size;
    u64 index = old_size / sizeof(struct ifat_disk_entry);

    i32 ret = write_ifat_dir_entry_nolock(ifat, dir, index, name, ino);
    // 只有创建并打开普通文件时才需要同时取得 inode 引用。
    if (!ret && node_store)
        ret = load_ifat_inode_nolock(node->fs, ino, node_store);
    if (ret) {
        u64 keep = roundup(old_size, IFAT_BLOCK_SIZE) / IFAT_BLOCK_SIZE;
        free_ifat_chain_nolock(ifat, dir, keep);
        dir->disk_inode->size = old_size;
    }
    return ret;
}

static i32 ifat_create(struct inode* node, const char* name, bool excl, struct inode** node_store) {
    if (!node_store)
        return -E_INVAL;

    struct ifat_fs* ifat = fs2ifat(node->fs);
    struct ifat_inode* info = inode2ifat(node);
    u32 ino;

    down(&ifat->sem);
    i32 ret = lookup_ifat_dir_entry_nolock(ifat, info, name, &ino, NULL);
    if (ret == -E_NOENT) {
        ret = alloc_ifat_disk_inode_nolock(ifat, S_IFREG, &ino);
        if (!ret) {
            ret = append_ifat_dir_entry_nolock(node, name, ino, node_store);
            if (ret)
                ifat->inode_table[ino] = (struct ifat_disk_inode) {0};
        }
    } else if (!ret) {
        ret = excl ? -E_EXISTS : load_ifat_inode_nolock(node->fs, ino, node_store);
    }
    up(&ifat->sem);
    return ret;
}

static i32 ifat_link(struct inode* node, const char* name, struct inode* target) {
    struct ifat_fs* ifat = fs2ifat(node->fs);
    struct ifat_inode* dir = inode2ifat(node);
    struct ifat_inode* info = inode2ifat(target);
    struct ifat_disk_inode* disk_inode = info->disk_inode;

    down(&ifat->sem);
    // VFS 持有的引用只能防止回收，查找后最后一个名称仍可能已被删除。
    i32 ret;
    if (!disk_inode->nlinks || !dir->disk_inode->nlinks)
        ret = -E_NOENT;
    else if (disk_inode->type == S_IFDIR)
        ret = -E_IS_DIR;
    else {
        ret = lookup_ifat_dir_entry_nolock(ifat, dir, name, NULL, NULL);
        if (!ret)
            ret = -E_EXISTS;
        else if (ret == -E_NOENT)
            ret = disk_inode->nlinks == UINT16_MAX ? -E_MAX_LINKS : 0;
    }

    if (!ret)
        ret = append_ifat_dir_entry_nolock(node, name, info->ino, NULL);
    if (!ret)
        disk_inode->nlinks++;
    up(&ifat->sem);
    return ret;
}

// 目录和软链接都要先写完初始内容，再向父目录发布名称。调用方已持有卷锁。
static i32 init_ifat_entry_nolock(struct inode* node, const char* name, u32 ino,
        const void* data, u64 len) {
    struct ifat_fs* ifat = fs2ifat(node->fs);
    struct ifat_inode info = { .ino = ino, .disk_inode = &ifat->inode_table[ino] };
    struct iobuf iob;
    init_iobuf(&iob, (void*) data, len, 0);
    i32 ret = io_ifat_inode_nolock(ifat, &info, &iob, true);
    if (!ret && iob.remaining)
        ret = -E_UNSPECIFIED;
    if (!ret)
        ret = append_ifat_dir_entry_nolock(node, name, ino, NULL);
    if (ret)
        free_ifat_disk_inode_nolock(ifat, &info);
    return ret;
}

static i32 ifat_mkdir(struct inode* node, const char* name) {
    struct ifat_fs* ifat = fs2ifat(node->fs);
    struct ifat_inode* dir = inode2ifat(node);
    u32 ino;

    down(&ifat->sem);
    i32 ret = lookup_ifat_dir_entry_nolock(ifat, dir, name, NULL, NULL);
    if (!ret)
        ret = -E_EXISTS;
    else if (ret == -E_NOENT)
        ret = alloc_ifat_disk_inode_nolock(ifat, S_IFDIR, &ino);
    if (!ret) {
        struct ifat_disk_entry entries[] = {
            { .ino = ino, .name = "." },
            { .ino = dir->ino, .name = ".." },
        };
        ret = init_ifat_entry_nolock(node, name, ino, entries, sizeof(entries));
        // 只有新目录可见后，".." 才计入父目录的链接数。
        if (!ret)
            dir->disk_inode->nlinks++;
    }
    up(&ifat->sem);
    return ret;
}

static i32 ifat_symlink(struct inode* node, const char* name, const char* target) {
    if (!target || !*target)
        return -E_INVAL;
    u64 len = strlen(target);
    if (len > MAX_FILE_PATH_LEN)
        return -E_TOO_BIG;

    struct ifat_fs* ifat = fs2ifat(node->fs);
    struct ifat_inode* dir = inode2ifat(node);
    u32 ino;

    down(&ifat->sem);
    i32 ret = lookup_ifat_dir_entry_nolock(ifat, dir, name, NULL, NULL);
    if (!ret)
        ret = -E_EXISTS;
    else if (ret == -E_NOENT)
        ret = alloc_ifat_disk_inode_nolock(ifat, S_IFLNK, &ino);
    if (!ret)
        ret = init_ifat_entry_nolock(node, name, ino, target, len);
    up(&ifat->sem);
    return ret;
}

// 调用方已持有卷锁，index、name 和 ino 来自同一次查找。
static i32 del_ifat_dir_entry_nolock(struct ifat_fs* ifat, struct ifat_inode* info,
        u64 index, const char* name, u32 ino) {
    u64 size = info->disk_inode->size;
    u64 len = sizeof(struct ifat_disk_entry);
    if (size % len || index < 2 || index >= size / len)
        return -E_INVAL;

    u64 last_index = size / len - 1;
    struct ifat_disk_entry last;
    bool is_moved = false;
    i32 ret = 0;

    if (index != last_index) {
        ret = read_ifat_dir_entry_nolock(ifat, info, last_index, &last);
        if (ret)
            return ret;
        if (!strcmp(name, last.name) ||
                (last.ino == ino && ifat->inode_table[ino].nlinks < 2))
            return -E_INVAL;

        ret = write_ifat_dir_entry_nolock(ifat, info, index, last.name, last.ino);
        is_moved = !ret;
    }

    if (!ret)
        ret = truncate_ifat_inode_nolock(ifat, info, (i64) (size - len));
    if (!ret)
        return 0;

    // 跨块覆盖可能只写了一部分，截断失败时原末项也可能需要恢复。
    bool failed = write_ifat_dir_entry_nolock(ifat, info, index, name, ino) != 0;
    if (is_moved && write_ifat_dir_entry_nolock(ifat, info, last_index, last.name, last.ino))
        failed = true;
    if (failed) {
        WARN("failed to restore iFAT directory entries.");
        return -E_UNSPECIFIED;
    }
    return ret;
}

// 从新父目录沿 ".." 向上找，不能把目录移进自己或自己的后代。
static i32 check_ifat_parent_nolock(struct ifat_fs* ifat, u32 ino, u32 parent) {
    for (u32 depth = 0; depth < IFAT_INODE_COUNT; depth++) {
        if (parent == ino)
            return -E_INVAL;
        if (parent == IFAT_ROOT_INO)
            return 0;
        struct ifat_inode dir = { .ino = parent, .disk_inode = &ifat->inode_table[parent] };
        struct ifat_disk_entry entry;
        i32 ret = read_ifat_dir_entry_nolock(ifat, &dir, 1, &entry);
        if (ret)
            return ret;
        parent = entry.ino;
    }
    return -E_INVAL;
}

static i32 set_ifat_parent_nolock(struct ifat_fs* ifat, u32 ino, u32 parent) {
    struct ifat_inode dir = { .ino = ino, .disk_inode = &ifat->inode_table[ino] };
    struct ifat_disk_entry entry = { .ino = parent, .name = ".." };
    struct iobuf iob;
    init_iobuf(&iob, &entry, sizeof(entry), sizeof(entry));
    i32 ret = io_ifat_inode_nolock(ifat, &dir, &iob, true);
    if (ret)
        return ret;
    return iob.remaining ? -E_UNSPECIFIED : 0;
}

// 卷锁覆盖两次查找、目录项修改和回滚。被替换的文件须在解锁后释放引用。
static i32 rename_ifat_entry_nolock(struct inode* old_dir, const char* old_name,
        struct inode* new_dir, const char* new_name, struct inode** replaced) {
    struct ifat_fs* ifat = fs2ifat(old_dir->fs);
    struct ifat_inode* from = inode2ifat(old_dir);
    struct ifat_inode* to = inode2ifat(new_dir);
    u32 ino, target;
    u64 index, dest;
    i32 ret = lookup_ifat_dir_entry_nolock(ifat, from, old_name, &ino, &index);
    if (ret)
        return ret;
    if (index < 2 || ino == IFAT_ROOT_INO)
        return -E_INVAL;

    ret = lookup_ifat_dir_entry_nolock(ifat, to, new_name, &target, &dest);
    if (ret && ret != -E_NOENT)
        return ret;
    bool exists = !ret;
    struct ifat_disk_inode* source = &ifat->inode_table[ino];
    bool move_dir = source->type == S_IFDIR && from != to;
    if (exists) {
        if (dest < 2)
            return -E_INVAL;
        if (target == ino)
            return 0;
        // 不覆盖目录，保留其内容以及打开的目录和工作目录引用。
        if (ifat->inode_table[target].type == S_IFDIR)
            return -E_IS_DIR;
        if (source->type == S_IFDIR)
            return -E_NOT_DIR;
        ret = load_ifat_inode_nolock(old_dir->fs, target, replaced);
        if (ret)
            return ret;
    } else if (from == to) {
        // 同目录内改名复用原槽位，磁盘已满时也不需要新块。
        ret = write_ifat_dir_entry_nolock(ifat, from, index, new_name, ino);
        if (ret && write_ifat_dir_entry_nolock(ifat, from, index, old_name, ino)) {
            WARN("failed to restore iFAT source entry.");
            return -E_UNSPECIFIED;
        }
        return ret;
    } else if (move_dir) {
        ret = check_ifat_parent_nolock(ifat, ino, to->ino);
        if (ret)
            return ret;
        if (from->disk_inode->nlinks <= 2)
            return -E_INVAL;
    }

    u64 old_size = to->disk_inode->size;
    if (exists)
        ret = write_ifat_dir_entry_nolock(ifat, to, dest, new_name, ino);
    else
        ret = append_ifat_dir_entry_nolock(new_dir, new_name, ino, NULL);
    bool update_parent = !ret && move_dir;
    if (update_parent)
        ret = set_ifat_parent_nolock(ifat, ino, to->ino);
    if (!ret) {
        // 同目录覆盖时新名可能正好是末项。删除旧名前暂计两个名称，
        // 让删除逻辑能校验并搬移末项，成功和回滚都恢复原计数。
        bool count_link = from == to && source->nlinks < UINT16_MAX;
        if (count_link)
            source->nlinks++;
        ret = del_ifat_dir_entry_nolock(ifat, from, index, old_name, ino);
        if (count_link)
            source->nlinks--;
    }
    if (ret) {
        bool failed = update_parent && set_ifat_parent_nolock(ifat, ino, from->ino);
        if (exists) {
            if (write_ifat_dir_entry_nolock(ifat, to, dest, new_name, target))
                failed = true;
        } else if (to->disk_inode->size > old_size) {
            u64 keep = roundup(old_size, IFAT_BLOCK_SIZE) / IFAT_BLOCK_SIZE;
            free_ifat_chain_nolock(ifat, to, keep);
            to->disk_inode->size = old_size;
        }
        if (failed) {
            WARN("failed to restore iFAT rename.");
            return -E_UNSPECIFIED;
        }
        return ret;
    }

    if (exists)
        ifat->inode_table[target].nlinks--;
    if (move_dir) {
        from->disk_inode->nlinks--;
        to->disk_inode->nlinks++;
    }
    return 0;
}

static i32 ifat_rename(struct inode* old_dir, const char* old_name,
        struct inode* new_dir, const char* new_name) {
    struct ifat_fs* ifat = fs2ifat(old_dir->fs);
    struct inode* replaced = NULL;
    down(&ifat->sem);
    i32 ret = rename_ifat_entry_nolock(old_dir, old_name, new_dir, new_name, &replaced);
    up(&ifat->sem);
    if (replaced)
        dec_inode_ref_count(replaced);
    return ret;
}

static i32 ifat_rmdir(struct inode* node, const char* name) {
    struct ifat_fs* ifat = fs2ifat(node->fs);
    struct ifat_inode* dir = inode2ifat(node);
    u32 ino;
    u64 index;

    down(&ifat->sem);
    i32 ret = lookup_ifat_dir_entry_nolock(ifat, dir, name, &ino, &index);
    if (ret) {
        up(&ifat->sem);
        return ret;
    }

    struct ifat_disk_inode* target = &ifat->inode_table[ino];
    if (index < 2 || ino == IFAT_ROOT_INO)
        ret = -E_INVAL;
    else if (target->type != S_IFDIR)
        ret = -E_NOT_DIR;
    else if (target->size != 2 * sizeof(struct ifat_disk_entry))
        ret = -E_NOT_EMPTY;
    else if (target->nlinks != 2 || dir->disk_inode->nlinks <= 2)
        ret = -E_INVAL;
    // 工作目录、打开的描述符和正在进行的路径查找都需要保留父子关系。
    else if (ifat->active_inodes[ino])
        ret = -E_BUSY;
    else
        ret = del_ifat_dir_entry_nolock(ifat, dir, index, name, ino);

    if (!ret) {
        // 移除父目录中的名称后，随子目录一起释放 "." 和 ".."。
        struct ifat_inode info = { .ino = ino, .disk_inode = target };
        dir->disk_inode->nlinks--;
        free_ifat_disk_inode_nolock(ifat, &info);
    }
    up(&ifat->sem);
    return ret;
}

static i32 ifat_unlink(struct inode* node, const char* name, struct inode* expected) {
    struct ifat_fs* ifat = fs2ifat(node->fs);
    struct ifat_inode* info = inode2ifat(node);
    struct inode* target = NULL;
    u32 ino;
    u64 index;

    down(&ifat->sem);
    i32 ret = lookup_ifat_dir_entry_nolock(ifat, info, name, &ino, &index);
    if (!ret) {
        // 打开的 inode 在活动表中唯一。核对身份和删除目录项必须共用一次卷锁。
        if (index < 2)
            ret = -E_INVAL;
        else if (expected && ifat->active_inodes[ino] != expected)
            ret = -E_NOENT;
        else if (ifat->inode_table[ino].type == S_IFDIR)
            ret = -E_IS_DIR;
        else
            ret = load_ifat_inode_nolock(node->fs, ino, &target);
    }

    if (!ret)
        ret = del_ifat_dir_entry_nolock(ifat, info, index, name, ino);
    if (!ret)
        ifat->inode_table[ino].nlinks--;
    up(&ifat->sem);

    // 最后一个引用可能触发 ifat_reclaim()，它需要重新获取卷锁。
    if (target)
        dec_inode_ref_count(target);
    return ret;
}

static i32 ifat_reclaim(struct inode* node) {
    struct ifat_fs* ifat = fs2ifat(node->fs);
    struct ifat_inode* info = inode2ifat(node);

    down(&ifat->sem);
    ASSERT(ifat->active_inodes[info->ino] == node);
    ASSERT(info->reclaim_count > 0);
    info->reclaim_count--;
    if (info->reclaim_count || node->ref_count) {
        up(&ifat->sem);
        return -E_BUSY;
    }

    ASSERT(!node->open_count);
    if (!info->disk_inode->nlinks)
        free_ifat_disk_inode_nolock(ifat, info);

    ifat->active_inodes[info->ino] = NULL;
    up(&ifat->sem);
    free_inode(node);
    return 0;
}
