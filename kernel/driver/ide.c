#include "ide.h"

#include "assert.h"
#include "errno.h"
#include "ramdisk.h"
#include "virtio_disk.h"


static struct ide_device g_ide_devices[MAX_IDE];

void init_ide() {
    init_ramdisk(&g_ide_devices[DEV_SWAP]);
    ASSERT(check_ide_device(DEV_SWAP));

    init_virtio_disk(&g_ide_devices[DEV_DISK]);
    ASSERT(check_ide_device(DEV_DISK));
}

bool check_ide_device(u32 dev_id) {
    return dev_id < MAX_IDE && g_ide_devices[dev_id].is_valid;
}

u64 count_ide_sects(u32 dev_id) {
    if (!check_ide_device(dev_id))
        return 0;
    return g_ide_devices[dev_id].num_sects;
}

i32 read_ide_sects(u32 dev_id, void* dst, u32 src_sect, u64 num_sects) {
    if (!check_ide_device(dev_id))
        return -E_NO_DEV;

    struct ide_device* dev = &g_ide_devices[dev_id];
    if (!dev->read_sects)
        return -E_NA_DEV;

    if (!dst || !num_sects || src_sect >= dev->num_sects || num_sects > dev->num_sects - src_sect)
        return -E_INVAL;

    return dev->read_sects(dev, dst, src_sect, num_sects);
}

i32 write_ide_sects(u32 dev_id, const void* src, u32 dst_sect, u64 num_sects) {
    if (!check_ide_device(dev_id))
        return -E_NO_DEV;

    struct ide_device* dev = &g_ide_devices[dev_id];
    if (!dev->write_sects)
        return -E_NA_DEV;

    if (!src || !num_sects || dst_sect >= dev->num_sects || num_sects > dev->num_sects - dst_sect)
        return -E_INVAL;

    return dev->write_sects(dev, src, dst_sect, num_sects);
}

i32 flush_ide_device(u32 dev_id) {
    if (!check_ide_device(dev_id))
        return -E_NO_DEV;

    struct ide_device* dev = &g_ide_devices[dev_id];
    if (!dev->flush)
        return -E_NA_DEV;
    return dev->flush(dev);
}
