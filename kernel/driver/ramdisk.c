#include "ramdisk.h"

#include "assert.h"
#include "string.h"


static u8 g_swap_data[IDE_SIZE];
static u8 g_disk0_data[IDE_SIZE];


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

void init_ramdisk(u32 dev_id, struct ide_device* dev) {
    ASSERT(dev != NULL);
    dev->is_valid = false;

    if (dev_id == DEV_SWAP)
        dev->base = g_swap_data;
    else if (dev_id == DEV_DISK0)
        dev->base = g_disk0_data;
    else
        return;

    dev->num_sects = IDE_SECTIONS;
    dev->read_sects = ramdisk_read_sects;
    dev->write_sects = ramdisk_write_sects;
    dev->is_valid = true;
}