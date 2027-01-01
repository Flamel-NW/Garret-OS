#include "ramdisk.h"

#include "assert.h"
#include "string.h"


static u8 g_swap_data[IDE_SIZE];

static i32 ramdisk_read_sects(struct ide_device* dev, void* dst, u32 src_sect, u64 num_sects) {
    u64 offset = (u64) src_sect * SECTION_SIZE;
    memcpy(dst, dev->base + offset, num_sects * SECTION_SIZE);
    return 0;
}

static i32 ramdisk_write_sects(struct ide_device* dev, const void* src, u32 dst_sect, u64 num_sects) {
    u64 offset = (u64) dst_sect * SECTION_SIZE;
    memcpy(dev->base + offset, src, num_sects * SECTION_SIZE);
    return 0;
}

// 交换自测仍使用独立内存盘，不占用持久卷的扇区。
void init_ramdisk(struct ide_device* dev) {
    ASSERT(dev != NULL);
    dev->base = g_swap_data;
    dev->num_sects = IDE_SECTIONS;
    dev->read_sects = ramdisk_read_sects;
    dev->write_sects = ramdisk_write_sects;
    dev->is_valid = true;
}
