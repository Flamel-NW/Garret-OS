#include "iobuf.h"

#include "assert.h"
#include "string.h"
#include "errno.h"
#include "stdio.h"


void skip_iobuf(struct iobuf* iob, u64 n) {
    ASSERT(iob != NULL && n <= iob->remaining);
    if (!n)
        return;
    
    ASSERT(iob->base != NULL && n <= UINT64_MAX - iob->offset);
    iob->base += n;
    iob->offset += n;
    iob->remaining -= n;
}

i32 move_iobuf(struct iobuf* iob, void* data, u64 len, bool to_iobuf, u64* copied) {
    ASSERT(iob != NULL);
    if (copied)
        *copied = 0;

    u64 n = len < iob->remaining ? len : iob->remaining;
    if (!n)
        return len ? -E_NO_MEM : 0;

    if (!data || !iob->base || n > UINT64_MAX - iob->offset)
        return -E_INVAL;

    const u8* src = to_iobuf ? data : iob->base;
    u8* dst = to_iobuf ? iob->base : data;

    memmove(dst, src, n);

    skip_iobuf(iob, n);
    if (copied)
        *copied = n;

    return n == len ? 0 : -E_NO_MEM;
}

i32 move_iobuf_zeros(struct iobuf* iob, u64 len, u64* copied) {
    ASSERT(iob != NULL);
    if (copied)
        *copied = 0;

    u64 n = len < iob->remaining ? len : iob->remaining;
    if (!n)
        return len ? -E_NO_MEM : 0;

    if (!iob->base || n > UINT64_MAX - iob->offset)
        return -E_INVAL;

    memset(iob->base, 0, n);
    skip_iobuf(iob, n);

    if (copied)
        *copied = n;

    return n == len ? 0 : -E_NO_MEM;
}
