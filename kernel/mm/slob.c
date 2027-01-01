#include "pmm.h"

#include "assert.h"
#include "list.h"
#include "sync.h"

// free() 已带原申请大小，只有空闲块需要在块内保存长度和后继。
struct slob_block {
    u64 size;
    struct slob_block* next;
};

struct slob_page {
    struct list link;
    struct slob_block* first;
    u64 available;
};

#define SLOB_UNIT       sizeof(struct slob_block)
#define SLOB_CAPACITY   (PAGE_SIZE - sizeof(struct slob_page))

_Static_assert(SLOB_UNIT == 16, "invalid RV64 SLOB alignment");
_Static_assert(SLOB_CAPACITY % SLOB_UNIT == 0, "unaligned SLOB page");

// 只挂有空闲块的页。每页独立维护按地址递增的空闲链，块不会跨页。
static struct list g_slob_pages = {
    .prev = &g_slob_pages,
    .next = &g_slob_pages,
};

u64 count_free_slob_bytes() {
    u64 bytes = 0;
    bool intr_flag = local_intr_save();
    for (struct list* list = g_slob_pages.next; list != &g_slob_pages; list = list->next) {
        struct slob_page* slob = TO_STRUCT(struct slob_page, link, list);
        bytes += slob->available;
    }
    local_intr_restore(intr_flag);
    return bytes;
}

// 调用方已关闭中断。首次适配，从尾部切分以保留原空闲块的链表位置。
static void* alloc_slob_block(struct slob_page* slob, u64 size) {
    if (slob->available < size)
        return NULL;

    struct slob_block** link = &slob->first;
    while (*link && (*link)->size < size)
        link = &(*link)->next;
    struct slob_block* block = *link;
    if (!block)
        return NULL;

    if (block->size == size) {
        *link = block->next;
    } else {
        block->size -= size;
        block = (struct slob_block*) ((u8*) block + block->size);
    }
    slob->available -= size;
    if (!slob->available)
        del_list(&slob->link);
    return block;
}

void* malloc(u64 n) {
    if (!n || n > g_num_free_pages * PAGE_SIZE)
        return NULL;
    if (n > SLOB_CAPACITY) {
        struct page* page = alloc_pages(roundup(n, PAGE_SIZE) >> PAGE_SHIFT);
        return page ? (void*) page2va(page) : NULL;
    }

    u64 size = roundup(n, SLOB_UNIT);
    bool intr_flag = local_intr_save();
    for (struct list* list = g_slob_pages.next; list != &g_slob_pages; list = list->next) {
        struct slob_page* slob = TO_STRUCT(struct slob_page, link, list);
        void* ptr = alloc_slob_block(slob, size);
        if (ptr) {
            local_intr_restore(intr_flag);
            return ptr;
        }
    }
    local_intr_restore(intr_flag);

    // 申请物理页可能触发换页，在 SLOB 临界区外完成。新页初始化后再挂入链表。
    struct page* page = alloc_page();
    if (!page)
        return NULL;
    page->flags |= PAGE_SLOB;
    struct slob_page* slob = (struct slob_page*) page2va(page);
    slob->first = (struct slob_block*) (slob + 1);
    slob->available = SLOB_CAPACITY;
    *slob->first = (struct slob_block) { .size = SLOB_CAPACITY };

    intr_flag = local_intr_save();
    add_list(g_slob_pages.prev, &g_slob_pages, &slob->link);
    void* ptr = alloc_slob_block(slob, size);
    local_intr_restore(intr_flag);
    return ptr;
}

// 调用方已关闭中断。插回原页时检查区间不重叠，并合并两侧相邻空闲块。
static void free_slob_block(struct slob_page* slob, struct slob_block* block, u64 size) {
    struct slob_block* prev = NULL;
    struct slob_block* next = slob->first;
    while (next && (u64) next < (u64) block) {
        prev = next;
        next = next->next;
    }
    ASSERT(!prev || (u64) prev + prev->size <= (u64) block);
    ASSERT(!next || (u64) block + size <= (u64) next);

    if (prev && (u64) prev + prev->size == (u64) block) {
        prev->size += size;
        block = prev;
    } else {
        block->size = size;
        block->next = next;
        if (prev)
            prev->next = block;
        else
            slob->first = block;
    }
    if (next && (u64) block + block->size == (u64) next) {
        block->size += next->size;
        block->next = next->next;
    }

    if (!slob->available)
        add_list(&g_slob_pages, g_slob_pages.next, &slob->link);
    slob->available += size;
}

void free(void* ptr, u64 n) {
    if (!ptr)
        return;

    u64 addr = (u64) ptr;
    struct page* page = va2page(addr);
    ASSERT(n && n <= DRAM_END_VA - addr);
    if (n > SLOB_CAPACITY) {
        ASSERT(!get_offset(addr) && !(page->flags & PAGE_SLOB));
        free_pages(page, roundup(n, PAGE_SIZE) >> PAGE_SHIFT);
        return;
    }

    u64 size = roundup(n, SLOB_UNIT);
    ASSERT(addr % SLOB_UNIT == 0 && get_offset(addr) >= sizeof(struct slob_page));
    ASSERT(get_offset(addr) + size <= PAGE_SIZE);
    struct slob_page* slob = (struct slob_page*) page2va(page);
    bool intr_flag = local_intr_save();
    ASSERT(page->flags & PAGE_SLOB);
    ASSERT(slob->available <= SLOB_CAPACITY - size);
    free_slob_block(slob, ptr, size);
    if (slob->available == SLOB_CAPACITY) {
        ASSERT(slob->first->size == SLOB_CAPACITY && !slob->first->next);
        del_list(&slob->link);
        page->flags &= ~PAGE_SLOB;
        free_page(page);
    }
    local_intr_restore(intr_flag);
}
