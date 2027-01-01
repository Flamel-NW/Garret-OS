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

void init_ramdisk(u32 dev_id, struct ide_device* dev) {
    ASSERT(dev != NULL);
    dev->is_valid = false;

    if (dev_id == DEV_SWAP) {
        dev->base = g_swap_data;
        dev->num_sects = IDE_SECTIONS;
    } else if (dev_id == DEV_DISK) {
        extern u8 _binary_ifat_img_start[], _binary_ifat_img_end[];

        u64 begin = (u64) _binary_ifat_img_start;
        u64 end = (u64) _binary_ifat_img_end;
        if (end <= begin || (end - begin) % SECTION_SIZE)
            return;

        // 镜像已随内核加载到可写的 .data 段。
        dev->base = _binary_ifat_img_start;
        dev->num_sects = (end - begin) / SECTION_SIZE;
    } else {
        return;
    }

    dev->read_sects = ramdisk_read_sects;
    dev->write_sects = ramdisk_write_sects;
    dev->is_valid = true;
}