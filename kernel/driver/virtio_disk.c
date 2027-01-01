#include "virtio_disk.h"

#include "assert.h"
#include "errno.h"
#include "pmm.h"
#include "stdio.h"
#include "timer.h"
#include "vmm.h"


// VirtIO 1.2 §4.2、§5.2。沿用 xv6 virtio_disk.c 的分离式队列和请求链，
// 仅使用 QEMU virt 的第一个 MMIO 设备、队列 0 和一个在途请求。
#define VIRTIO_MAGIC                0x000
#define VIRTIO_VERSION              0x004
#define VIRTIO_DEVICE_ID            0x008
#define VIRTIO_DEVICE_FEATURES      0x010
#define VIRTIO_DEVICE_FEATURES_SEL  0x014
#define VIRTIO_DRIVER_FEATURES      0x020
#define VIRTIO_DRIVER_FEATURES_SEL  0x024
#define VIRTIO_QUEUE_SEL            0x030
#define VIRTIO_QUEUE_NUM_MAX        0x034
#define VIRTIO_QUEUE_NUM            0x038
#define VIRTIO_QUEUE_READY          0x044
#define VIRTIO_QUEUE_NOTIFY         0x050
#define VIRTIO_INTR_STATUS          0x060
#define VIRTIO_INTR_ACK             0x064
#define VIRTIO_STATUS               0x070
#define VIRTIO_QUEUE_DESC           0x080
#define VIRTIO_QUEUE_AVAIL          0x090
#define VIRTIO_QUEUE_USED           0x0a0
#define VIRTIO_CONFIG_GENERATION    0x0fc
#define VIRTIO_BLK_CAPACITY         0x100

#define VIRTIO_STATUS_ACK           1
#define VIRTIO_STATUS_DRIVER        2
#define VIRTIO_STATUS_DRIVER_OK     4
#define VIRTIO_STATUS_FEATURES_OK   8
#define VIRTIO_STATUS_FAILED        128

#define VIRTIO_INTR_USED            1
#define VIRTIO_INTR_CONFIG          2

#define VIRTIO_BLK_F_RO             (1U << 5)
#define VIRTIO_BLK_F_FLUSH          (1U << 9)
#define VIRTIO_F_VERSION_1          (1U << 0)   // 高 32 位的第 0 位

#define VIRTIO_BLK_T_IN             0
#define VIRTIO_BLK_T_OUT            1
#define VIRTIO_BLK_T_FLUSH          4
#define VIRTIO_BLK_S_OK             0
#define VIRTIO_BLK_S_UNSUPP         2

#define VIRTQ_SIZE                  4
#define VIRTQ_DESC_NEXT             1
#define VIRTQ_DESC_WRITE            2
#define VIRTQ_AVAIL_NO_INTERRUPT    1
#define VIRTIO_TIMEOUT              (5 * TIMER_FREQ)

struct virtq_desc {
    u64 addr;
    u32 len;
    u16 flags;
    u16 next;
};

struct virtq_avail {
    u16 flags;
    u16 idx;
    u16 ring[VIRTQ_SIZE];
    u16 used_event;
};

struct virtq_used {
    u16 flags;
    u16 idx;
    struct {
        u32 id;
        u32 len;
    } ring[VIRTQ_SIZE];
    u16 avail_event;
};

struct virtio_blk_req {
    u32 type;
    u32 reserved;
    u64 sector;
};

_Static_assert(sizeof(struct virtq_desc) == 16, "invalid virtqueue descriptor");
_Static_assert(sizeof(struct virtio_blk_req) == 16, "invalid VirtIO block request");
_Static_assert(SECTION_SIZE == 512, "invalid VirtIO sector size");

static _Alignas(16) struct virtq_desc g_desc[VIRTQ_SIZE];
static struct virtq_avail g_avail;
static volatile struct virtq_used g_used;
static struct virtio_blk_req g_req;
static volatile u8 g_status;

// MMIO 与普通内存可能乱序。除编译器屏障外，fence 还须覆盖设备 I/O。
static inline void virtio_fence() {
    __asm__ volatile ("fence iorw, iorw" ::: "memory");
}

static inline u32 read_virtio_reg(u32 offset) {
    virtio_fence();
    return *(volatile u32*) (VIRTIO_DISK_VA + offset);
}

static inline void write_virtio_reg(u32 offset, u32 value) {
    virtio_fence();
    *(volatile u32*) (VIRTIO_DISK_VA + offset) = value;
}

static void set_queue_addr(u32 offset, u64 va) {
    u64 pa = va2pa(va);
    write_virtio_reg(offset, (u32) pa);
    write_virtio_reg(offset + 4, (u32) (pa >> 32));
}

static void reset_virtio_disk() {
    write_virtio_reg(VIRTIO_STATUS, 0);
    u64 start = get_cycles();
    while (read_virtio_reg(VIRTIO_STATUS)) {
        if (get_cycles() - start >= VIRTIO_TIMEOUT)
            PANIC("VirtIO disk reset timed out.");
    }
    virtio_fence();
}

// dev_disk.c 持有 g_disk_sem，读写和刷盘串行。数据缓冲区来自连续的直接映射页。
static i32 virtio_request(struct ide_device* dev, u32 type, u64 sector, u64 buf, u64 num_sects) {
    g_req = (struct virtio_blk_req) { .type = type, .sector = sector };
    g_status = UINT8_MAX;
    // 普通请求的链为请求头、数据、状态。FLUSH 没有数据段。
    g_desc[0].next = type == VIRTIO_BLK_T_FLUSH ? 2 : 1;
    if (type != VIRTIO_BLK_T_FLUSH) {
        if (buf < DRAM_BEGIN_VA || buf >= DRAM_END_VA ||
                num_sects > (DRAM_END_VA - buf) / SECTION_SIZE)
            return -E_INVAL;
        g_desc[1] = (struct virtq_desc) {
            .addr = va2pa(buf),
            .len = num_sects * SECTION_SIZE,
            .flags = VIRTQ_DESC_NEXT | (type == VIRTIO_BLK_T_IN ? VIRTQ_DESC_WRITE : 0),
            .next = 2,
        };
    }

    // 先发布描述符链，再更新 16 位递增索引，最后通知设备。
    u16 idx = g_avail.idx;
    u16 slot = idx % VIRTQ_SIZE;
    g_avail.ring[slot] = 0;
    virtio_fence();
    g_avail.idx++;
    write_virtio_reg(VIRTIO_QUEUE_NOTIFY, 0);

    // 挂载发生在 init_timer() 之前，不能依赖时钟中断推进 g_ticks。
    u64 start = get_cycles();
    while (g_used.idx == idx) {
        if (get_cycles() - start >= VIRTIO_TIMEOUT) {
            // 必须先终止在途 DMA，才能把缓冲区交回调用方。
            dev->is_valid = false;
            reset_virtio_disk();
            return -E_TIMEOUT;
        }
    }
    virtio_fence();
    u32 pending = read_virtio_reg(VIRTIO_INTR_STATUS);
    // 已挂载的 iFAT 按启动容量寻址，不支持运行时更换磁盘或调整容量。
    if ((pending & VIRTIO_INTR_CONFIG) || g_used.idx != g_avail.idx || g_used.ring[slot].id != 0) {
        dev->is_valid = false;
        reset_virtio_disk();
        return -E_UNSPECIFIED;
    }
    if (pending & VIRTIO_INTR_USED)
        write_virtio_reg(VIRTIO_INTR_ACK, VIRTIO_INTR_USED);

    if (g_status == VIRTIO_BLK_S_UNSUPP)
        return -E_UNIMP;
    u32 expected = 1 + (type == VIRTIO_BLK_T_IN ? g_desc[1].len : 0);
    if (g_status != VIRTIO_BLK_S_OK || g_used.ring[slot].len != expected)
        return -E_UNSPECIFIED;
    return 0;
}

static i32 virtio_read_sects(struct ide_device* dev, void* dst, u32 src_sect, u64 num_sects) {
    return virtio_request(dev, VIRTIO_BLK_T_IN, src_sect, (u64) dst, num_sects);
}

static i32 virtio_write_sects(struct ide_device* dev, const void* src, u32 dst_sect, u64 num_sects) {
    return virtio_request(dev, VIRTIO_BLK_T_OUT, dst_sect, (u64) src, num_sects);
}

static i32 virtio_flush(struct ide_device* dev) {
    return virtio_request(dev, VIRTIO_BLK_T_FLUSH, 0, 0, 0);
}

static u64 read_virtio_capacity() {
    // capacity 跨两个 32 位寄存器，配置发生变化时重读整个值。
    u64 start = get_cycles();
    do {
        u32 generation = read_virtio_reg(VIRTIO_CONFIG_GENERATION);
        u64 sectors = read_virtio_reg(VIRTIO_BLK_CAPACITY);
        sectors |= (u64) read_virtio_reg(VIRTIO_BLK_CAPACITY + 4) << 32;
        if (generation == read_virtio_reg(VIRTIO_CONFIG_GENERATION))
            return sectors;
    } while (get_cycles() - start < VIRTIO_TIMEOUT);
    return 0;
}

void init_virtio_disk(struct ide_device* dev) {
    // 在创建进程页表之前建立共享的内核映射，设备物理页不属于页分配器。
    pte_t* pte = get_pte(g_bpt, VIRTIO_DISK_VA, true);
    ASSERT(pte && !*pte);
    *pte = ppn2pte(VIRTIO_DISK_PA >> PAGE_SHIFT, PTE_V | PTE_R | PTE_W | PTE_A | PTE_D);
    flush_tlb();

    if (read_virtio_reg(VIRTIO_MAGIC) != 0x74726976 ||
            read_virtio_reg(VIRTIO_VERSION) != 2 || read_virtio_reg(VIRTIO_DEVICE_ID) != 2)
        PANIC("VirtIO MMIO v2 block device missing on bus 0.");

    reset_virtio_disk();
    u32 status = VIRTIO_STATUS_ACK;
    write_virtio_reg(VIRTIO_STATUS, status);
    status |= VIRTIO_STATUS_DRIVER;
    write_virtio_reg(VIRTIO_STATUS, status);

    write_virtio_reg(VIRTIO_DEVICE_FEATURES_SEL, 0);
    u32 features = read_virtio_reg(VIRTIO_DEVICE_FEATURES);
    write_virtio_reg(VIRTIO_DEVICE_FEATURES_SEL, 1);
    // 未提供 FLUSH 的设备不保证完成的写入已持久化（VirtIO 1.2 §5.2.6.2）。
    if ((features & VIRTIO_BLK_F_RO) || !(features & VIRTIO_BLK_F_FLUSH) ||
            !(read_virtio_reg(VIRTIO_DEVICE_FEATURES) & VIRTIO_F_VERSION_1)) {
        write_virtio_reg(VIRTIO_STATUS, status | VIRTIO_STATUS_FAILED);
        PANIC("VirtIO disk requires a writable VirtIO 1 device with FLUSH.");
    }

    // 仅接受 VERSION_1 和 FLUSH，使用普通分离式队列。
    write_virtio_reg(VIRTIO_DRIVER_FEATURES_SEL, 0);
    write_virtio_reg(VIRTIO_DRIVER_FEATURES, VIRTIO_BLK_F_FLUSH);
    write_virtio_reg(VIRTIO_DRIVER_FEATURES_SEL, 1);
    write_virtio_reg(VIRTIO_DRIVER_FEATURES, VIRTIO_F_VERSION_1);
    status |= VIRTIO_STATUS_FEATURES_OK;
    write_virtio_reg(VIRTIO_STATUS, status);
    status = read_virtio_reg(VIRTIO_STATUS);
    if (!(status & VIRTIO_STATUS_FEATURES_OK)) {
        write_virtio_reg(VIRTIO_STATUS, status | VIRTIO_STATUS_FAILED);
        PANIC("VirtIO disk feature negotiation failed.");
    }

    dev->num_sects = read_virtio_capacity();
    write_virtio_reg(VIRTIO_QUEUE_SEL, 0);
    if (!dev->num_sects || read_virtio_reg(VIRTIO_QUEUE_READY) ||
            read_virtio_reg(VIRTIO_QUEUE_NUM_MAX) < VIRTQ_SIZE) {
        write_virtio_reg(VIRTIO_STATUS, status | VIRTIO_STATUS_FAILED);
        PANIC("invalid VirtIO disk capacity or queue.");
    }

    g_desc[0] = (struct virtq_desc) {
        .addr = va2pa((u64) &g_req), .len = sizeof(g_req), .flags = VIRTQ_DESC_NEXT,
    };
    g_desc[2] = (struct virtq_desc) {
        .addr = va2pa((u64) &g_status), .len = sizeof(g_status), .flags = VIRTQ_DESC_WRITE,
    };
    g_avail.flags = VIRTQ_AVAIL_NO_INTERRUPT;
    write_virtio_reg(VIRTIO_QUEUE_NUM, VIRTQ_SIZE);
    set_queue_addr(VIRTIO_QUEUE_DESC, (u64) g_desc);
    set_queue_addr(VIRTIO_QUEUE_AVAIL, (u64) &g_avail);
    set_queue_addr(VIRTIO_QUEUE_USED, (u64) &g_used);
    write_virtio_reg(VIRTIO_QUEUE_READY, 1);
    write_virtio_reg(VIRTIO_STATUS, status | VIRTIO_STATUS_DRIVER_OK);

    dev->read_sects = virtio_read_sects;
    dev->write_sects = virtio_write_sects;
    dev->flush = virtio_flush;
    dev->is_valid = true;
    putstr("VirtIO disk: "); put_u64(dev->num_sects, 10); putstr(" sectors, flush enabled.\n");
}
