#ifndef __KERNEL_DRIVER_RAMDISK_H__
#define __KERNEL_DRIVER_RAMDISK_H__

#include "ide.h"

void init_ramdisk(u32 dev_id, struct ide_device* dev);

#endif // __KERNEL_DRIVER_RAMDISK_H__