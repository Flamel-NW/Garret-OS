#ifndef __KERNEL_FS_IOBUF_H__
#define __KERNEL_FS_IOBUF_H__

#include "defs.h"

struct iobuf {
    u8* base;           // next byte in the memory buffer
    u64 offset;         // current byte offset in the file or device
    u64 len;            // total bytes requested
    u64 remaining;      // bytes left to transfer
    bool append;        // start this write at the current end of the file
};

static inline void init_iobuf(struct iobuf* iob, void* base, u64 len, u64 offset) {
    iob->base = base;
    iob->offset = offset;
    iob->len = iob->remaining = len;
    iob->append = false;
}

static inline u64 iobuf_used(const struct iobuf* iob) {
    return iob->len - iob->remaining;
}

void skip_iobuf(struct iobuf* iob, u64 n);

i32 move_iobuf(struct iobuf* iob, void* data, u64 len, bool to_iobuf, u64* copied);
i32 move_iobuf_zeros(struct iobuf* iob, u64 len, u64* copied);

#endif // __KERNEL_FS_IOBUF_H__
