#include "pmm.h"

#include "assert.h"
#include "defs.h"
#include "errno.h"
#include "best_fit_pmm.h"
#include "memlayout.h"
#include "page.h"
#include "stdio.h"
#include "sync.h"
#include "stdlib.h"
#include "string.h"
#include "swap.h"
#include "vmm.h"


// pages (include kernel-reserved and free)
struct page* g_pages;

// amount of kernel-reserved pages
u64 g_num_qemu_pages = DRAM_BEGIN_PA / PAGE_SIZE;

// amount of kernel-reserved pages
u64 g_num_kernel_pages;

// amount of free pages
u64 g_num_free_pages = (DRAM_END_PA - KERNEL_END_PA) / PAGE_SIZE;

// physical memory management
static const struct pm_manager* g_pm_manager;

// boot page table
pte_t* g_bpt;

static void test_page();

// init_pm_manager - initialize a pm_manager instance
static void init_pm_manager() {
    g_pm_manager = &g_best_fit_pm_manager;
    putstr("physical memory menager: "); putstr(g_pm_manager->name); putch('\n');
    putch('\n');
    g_pm_manager->init();
}

// init_memmap - call pmm->init_memmp to build page struct for free memory
static void init_memmap(struct page* base, u64 n) {
    g_pm_manager->init_memmap(base, n);
}

// alloc_pages - call pmm->alloc_pages to allocate a continuous n * PAGE_SIZE memory
struct page* alloc_pages(u64 n) {
    struct page* page = NULL;
    while (true) {
        bool intr_flag = local_intr_save();
        {
            page = g_pm_manager->alloc_pages(n);
        }
        local_intr_restore(intr_flag);

        if (page || n > 1 || !g_swap_init_flag || !g_test_vmm)
            break;
        
        //页不够了 就要换出点空
        swap_out(g_test_vmm, n);
    }
   return page;
}

// free_pages - call pmm->free_pages to free continuous n * PAGE_SIZE memory
void free_pages(struct page* base, u64 n) {
    bool intr_flag = local_intr_save();
    {
        g_pm_manager->free_pages(base, n);
    }
    local_intr_restore(intr_flag);
}

// count_free_pages - call pmm->count_free_pages to get the size (num * PAGE_SIZE) of current free memory
u64 count_free_pages() {
    u64 ret;
    bool intr_flag = local_intr_save();
    {
        ret = g_pm_manager->count_free_pages();
    }
    local_intr_restore(intr_flag);
    return ret;
}

struct free_area* get_free_area() {
    return g_pm_manager->free_area;
}

static void init_page() {
    extern u8 end[];

    g_pages = (struct page*) roundup((u64) end, PAGE_SIZE);
    g_num_kernel_pages = (KERNEL_END_PA - DRAM_BEGIN_PA) / PAGE_SIZE;

    // g_pages 按绝对物理页号索引，包含 DRAM 起始地址之前的页号。
    u64 num_reserved = g_num_qemu_pages + g_num_kernel_pages;
    u64 num_pages = num_reserved + g_num_free_pages;
    u64 size = num_pages * sizeof(*g_pages);
    ASSERT(kernel_access((u64) g_pages, (u64) g_pages + size));

    for (u64 i = 0; i < num_pages; i++)
        g_pages[i].flags = i < num_reserved ? PAGE_RESERVED : 0;

    init_memmap(&g_pages[num_reserved], g_num_free_pages);
}

// get_page - get related page struct for addr using a gpte
struct page* get_page(pte_t* p_gpt, u64 addr, pte_t** pp_pte) {
    pte_t* p_pte = get_pte(p_gpt, addr, 0);
    if (pp_pte)
        *pp_pte = p_pte;
    if (p_pte && *p_pte & PTE_V)
        return pte2page(*p_pte);
    else
        return NULL;
}

// init_pmm - initialize the physical memory management
void init_pmm() {
    // We need to alloc/free the physical memory (granularity is 4KB or other size).
    // So a framework of physical memory manager (struct pm_manager) is defined in pmm.h
    
    // First we should init a physical memory manager(pmm) based on the framework.
    // Then pmm can alloc/free the physical memory.
    // Now the best_fit/best_fit/worst_fit/buddy_system pmm are available.
    init_pm_manager();
    
    // detect physical memory space, reserve already used memory
    // then use pmm->init_memmap to create free page list
    init_page();

    extern u8 boot_page_table_sv39[];
    g_bpt = (pte_t*) boot_page_table_sv39;

    // use pmm->test to verify the correctness of the alloc/free function in a pmm
    g_pm_manager->test();
    putstr("pmm test succeed!\n\n");

    test_page();
}

// get_pte - get pte and return the kernel virtual address of this pte for addr
//           if the PT contains this pte didn't exist, alloc a page for PT
pte_t* get_pte(pte_t* p_gpt, u64 addr, bool need_create) {
    pte_t* p_gpte = &p_gpt[get_gptx(addr)];
    if (!(*p_gpte & PTE_V)) {
        struct page* page;
        if (!need_create || !(page = alloc_page()))
            return NULL;
        page->ref = 1;
        memset((void*) page2va(page), 0, PAGE_SIZE);
        *p_gpte = ppn2pte(page2ppn(page), PTE_V);
    }

    pte_t* p_mpte = &((pte_t*) pte2va(*p_gpte))[get_mptx(addr)];
    if (!(*p_mpte & PTE_V)) {
        struct page* page;
        if (!need_create || !(page = alloc_page()))
            return NULL;
        page->ref = 1;
        memset((void*) page2va(page), 0, PAGE_SIZE);
        *p_mpte = ppn2pte(page2ppn(page), PTE_V);
    }
    return &((pte_t*) pte2va(*p_mpte))[get_ptx(addr)];
}

void del_range(pte_t* p_gpt, u64 start, u64 end) {
    ASSERT(start % PAGE_SIZE == 0 && end % PAGE_SIZE == 0);
    ASSERT(user_access(start, end));

    do {
        pte_t* p_pte = get_pte(p_gpt, start, 0);
        if (!p_pte) {
            start = rounddown(start + MP_SIZE, MP_SIZE);
            continue;
        }
        if (*p_pte)
            del_page(p_gpt, start);
        start += PAGE_SIZE;
    } while(start && start < end);
}

// 仅用于销毁地址空间，调用前已解除所有用户页映射。
void free_range(pte_t* p_gpt, u64 start, u64 end) {
    ASSERT(start % PAGE_SIZE == 0 && end % PAGE_SIZE == 0);
    ASSERT(user_access(start, end));

    for (u64 i = get_gptx(start); i <= get_gptx(end - 1); i++) {
        pte_t gpte = p_gpt[i];
        if (!(gpte & PTE_V))
            continue;

        ASSERT(!(gpte & (PTE_R | PTE_W | PTE_X)));
        pte_t* p_mpt = (pte_t*) pte2va(gpte);
        for (u64 j = 0; j < PT_SIZE; j++) {
            pte_t mpte = p_mpt[j];
            if (!(mpte & PTE_V))
                continue;

            ASSERT(!(mpte & (PTE_R | PTE_W | PTE_X)));
            p_mpt[j] = 0;
            free_page(pte2page(mpte));
        }
        p_gpt[i] = 0;
        free_page(pte2page(gpte));
    }
}

// copy_range - copy content of memory (start, end) of one process A to another process B
//              CALL GRAPH: copy_vmm -> dup_vmm -> copy_range
i32 copy_range(pte_t* from, pte_t* to, u64 start, u64 end) {
    ASSERT(start % PAGE_SIZE == 0 && end % PAGE_SIZE == 0);
    ASSERT(user_access(start, end));

    // copy content by page unit.
    do {
        // call get_pte to find process A's pte according to the addr start
        pte_t* p_pte = get_pte(from, start, 0);
        if (!p_pte) {
            start = rounddown(start + MP_SIZE, MP_SIZE);
            continue;
        }

        if (*p_pte & PTE_V) {
            u32 flags = *p_pte & PTE_USER;
            struct page* page = pte2page(*p_pte);
            struct page* new_page = alloc_page();
            if (!new_page)
                return -E_NO_MEM;

            memcpy((void*) page2va(new_page), (void*) page2va(page), PAGE_SIZE);

            i32 ret = add_page(to, new_page, start, flags);
            if (ret) {
                // 映射失败的页尚未挂入子进程页表，del_vmas() 无法回收它。
                free_page(new_page);
                return ret;
            }
        }

        start += PAGE_SIZE;
    } while (start && start < end);

    return 0;
}

// add_page - build a map of pa of a page with the addr 
i32 add_page(pte_t* p_gpt, struct page* page, u64 addr, u32 flags) {
    pte_t* p_pte = get_pte(p_gpt, addr, 1);
    if (!p_pte)
        return -E_NO_MEM;
    page->ref++;
    if (*p_pte & PTE_V) {
        struct page* p = pte2page(*p_pte);
        if (p == page)
            page->ref--;
        else 
            del_page(p_gpt, addr);
    }
    *p_pte = ppn2pte(page2ppn(page), PTE_V | flags);
    flush_tlb();
    return 0;
}

// del_page - free an page struct which is related addr and clean(invalidate) pte which is related addr
void del_page(pte_t* p_gpt, u64 addr) {
    pte_t* p_pte = get_pte(p_gpt, addr, 0);
    if (p_pte && *p_pte & PTE_V) {
        struct page* page = pte2page(*p_pte);
        *p_pte = 0;
        flush_tlb();
        page->ref--;
        if (!page->ref)
            free_page(page);
    }
}

// alloc_page_gpte - allocate a page size memory & setup an addr map in a gigapage
struct page* alloc_page_gpte(pte_t* p_gpt, u64 addr, u32 flags) {
    struct page* page = alloc_page();
    if (page) {
        if (add_page(p_gpt, page, addr, flags)) {
            free_page(page);
            return NULL;
        }
        if (g_swap_init_flag && g_test_vmm) {
            swap_set_swappable(g_test_vmm, page);
            page->pra_addr = addr;
            ASSERT(page->ref == 1);
        }
    }
    return page;
}

// 启动自测独占 g_bpt[0]，只使用第一张末级页表。
void free_test_page_table() {
    pte_t gpte = g_bpt[0];
    ASSERT((gpte & PTE_V) && !(gpte & (PTE_R | PTE_W | PTE_X)));
    pte_t* p_mpt = (pte_t*) pte2va(gpte);
    pte_t mpte = p_mpt[0];
    ASSERT((mpte & PTE_V) && !(mpte & (PTE_R | PTE_W | PTE_X)));

    // 启动页表仍在使用，先断开测试映射，再归还两级页表。
    g_bpt[0] = 0;
    flush_tlb();
    free_page(pte2page(mpte));
    free_page(pte2page(gpte));
}

static void test_page() {
    u64 num_free_pages = count_free_pages();

    ASSERT(g_bpt != NULL && get_offset((u64) g_bpt) == 0);
    ASSERT(get_page(g_bpt, 0, NULL) == NULL);

    struct page* p1;
    struct page* p2;
    p1 = alloc_page();
    ASSERT(add_page(g_bpt, p1, 0, 0) == 0);
    ASSERT(get_page(g_bpt, 0, NULL) == p1);

    pte_t* p_pte = get_pte(g_bpt, 0x0, 0);
    ASSERT(p_pte != NULL);
    ASSERT(pte2page(*p_pte) == p1);
    ASSERT(p1->ref == 1);

    p_pte = (pte_t*) pte2va(g_bpt[0]);
    p_pte = (pte_t*) pte2va(p_pte[0]) + 1;
    ASSERT(get_pte(g_bpt, PAGE_SIZE, 0) == p_pte);

    p2 = alloc_page();
    ASSERT(add_page(g_bpt, p2, PAGE_SIZE, PTE_W | PTE_V) == 0);
    ASSERT((p_pte = get_pte(g_bpt, PAGE_SIZE, 0)) != NULL);
    ASSERT((*p_pte & PTE_W) != 0);
    ASSERT(p2->ref == 1);

    ASSERT(add_page(g_bpt, p1, PAGE_SIZE, 0) == 0);
    ASSERT(p1->ref == 2);
    ASSERT(p2->ref == 0);
    p_pte = get_pte(g_bpt, PAGE_SIZE, 0);
    ASSERT(p_pte != NULL);
    ASSERT(pte2page(*p_pte) == p1);

    del_page(g_bpt, 0);
    ASSERT(p1->ref == 1);
    ASSERT(p2->ref == 0);

    del_page(g_bpt, PAGE_SIZE);
    ASSERT(p1->ref == 0);
    ASSERT(p2->ref == 0);

    ASSERT(pte2page(g_bpt[0])->ref == 1);

    free_test_page_table();
    ASSERT(num_free_pages == count_free_pages());

    num_free_pages = count_free_pages();

    // DRAM 直接映射使用 1 GiB 根表叶子项，不能按普通三级页表向下查找。
    for (u64 va = DRAM_BEGIN_VA; va < DRAM_END_VA; va += PAGE_SIZE) {
        pte_t gpte = g_bpt[get_gptx(va)];
        ASSERT((gpte & PTE_USER) == (PTE_V | PTE_R | PTE_W | PTE_X));
        u64 pa = (pte2ppn(gpte) << PAGE_SHIFT) + (va & (GP_SIZE - 1));
        ASSERT(pa == va - VA_PA_OFFSET);
    }

    ASSERT(g_bpt[0] == 0);

    struct page* p = alloc_page();
    ASSERT(add_page(g_bpt, p, 0x100, PTE_W | PTE_R | PTE_V) == 0);
    ASSERT(p->ref == 1);
    ASSERT(add_page(g_bpt, p, 0x100 + PAGE_SIZE, PTE_W | PTE_R | PTE_V) == 0);
    ASSERT(p->ref == 2);

    pte_t* t_pte1 = get_pte(g_bpt, 0x100, 0);
    pte_t* t_pte2 = get_pte(g_bpt, 0x100 + PAGE_SIZE, 0);

    ppn_t t_ppn1 = pte2ppn(*t_pte1);
    ppn_t t_ppn2 = pte2ppn(*t_pte2);

    u64 t_addr1 = pte2va(*t_pte1);
    u64 t_addr2 = pte2va(*t_pte2);

    const char *str = "ucore: Hello world!!";
    strcpy((void *)0x100, str);
    ASSERT(strcmp((void *)0x100, (void *)(0x100 + PAGE_SIZE)) == 0);

    *(char *)(page2va(p) + 0x100) = '\0';
    ASSERT(strlen((const char *)0x100) == 0);

    del_page(g_bpt, 0x100);
    del_page(g_bpt, 0x100 + PAGE_SIZE);
    free_test_page_table();
    ASSERT(num_free_pages == count_free_pages());

    putstr("test_page() succeed!\n\n");
}

// 调试用 Sv39 地址翻译。只检查页表结构，不模拟当前特权级的访问权限。
// 返回物理地址，翻译失败返回 0。
u64 va2pa_mmu(pte_t* p_gpt, u64 va) {
    // 高位必须与虚拟地址的符号位一致。
    u64 high = va >> (GPTX_SHIFT + PT_SHIFT - 1);
    if (!p_gpt || (high && high != UINT64_MAX >> (GPTX_SHIFT + PT_SHIFT - 1)))
        return 0;

    putstr("[MMU] VA = 0x"); put_u64(va, 16); putch('\n');
    pte_t* table = p_gpt;
    for (i32 shift = GPTX_SHIFT; shift >= PTX_SHIFT; shift -= PT_SHIFT) {
        u64 index = (va >> shift) & (PT_SIZE - 1);
        pte_t pte = table[index];
        putstr("  PTE["); put_u64(index, 10); putstr("] = 0x"); put_u64(pte, 16); putch('\n');
        if (!(pte & PTE_V) || (pte >> 54) || ((pte & PTE_W) && !(pte & PTE_R)))
            return 0;

        u64 pa = pte2ppn(pte) << PAGE_SHIFT;
        if (pte & (PTE_R | PTE_X)) {
            // 启动直接映射在根表就是叶子，低 30 位均来自虚拟地址。
            u64 mask = (1ULL << shift) - 1;
            if (pa & mask)
                return 0;
            pa |= va & mask;
            putstr("  PA = 0x"); put_u64(pa, 16); putch('\n');
            return pa;
        }

        if (shift == PTX_SHIFT || (pte & (PTE_U | PTE_A | PTE_D)) ||
                pa < DRAM_BEGIN_PA || pa >= DRAM_END_PA)
            return 0;
        table = (pte_t*) pa2va(pa);
    }
    return 0;
}
