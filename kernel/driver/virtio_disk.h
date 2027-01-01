#ifndef __KERNEL_DRIVER_VIRTIO_DISK_H__
#define __KERNEL_DRIVER_VIRTIO_DISK_H__

#include "ide.h"

void init_virtio_disk(struct ide_device* dev);

#endif // __KERNEL_DRIVER_VIRTIO_DISK_H__
