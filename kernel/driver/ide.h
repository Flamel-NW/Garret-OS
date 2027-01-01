#ifndef __KERNEL_DRIVER_IDE_H__
#define __KERNEL_DRIVER_IDE_H__

#include "defs.h"

#define SECTION_SIZE    512
#define IDE_SECTIONS    64

#define IDE_SIZE        (SECTION_SIZE * IDE_SECTIONS)

#define MAX_IDE         4

#define DEV_SWAP        1
#define DEV_DISK        2

struct ide_device {
    bool is_valid;          // whether the device is available
    u64 num_sects;          // total number of sectors
    u8* base;               // base address of the ramdisk

    i32 (*read_sects) (struct ide_device* dev, void* dst, u32 src_sect, u64 num_sects);

    i32 (*write_sects) (struct ide_device* dev, const void* src, u32 dst_sect, u64 num_sects);

    i32 (*flush) (struct ide_device* dev);
};

void init_ide();
bool check_ide_device(u32 dev_id);
u64 count_ide_sects(u32 dev_id);
i32 read_ide_sects(u32 dev_id, void* dst, u32 src_sect, u64 num_sects);
i32 write_ide_sects(u32 dev_id, const void* src, u32 dst_sect, u64 num_sects);
i32 flush_ide_device(u32 dev_id);

#endif // __KERNEL_DRIVER_IDE_H__
