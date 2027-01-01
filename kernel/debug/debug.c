#include "debug.h"
#include "defs.h"
#include "stdio.h"
#include "pmm.h"
#include "memlayout.h"


// print_kernel_info -- print the information about kernel, including the location
// of kernel entry, the start addresses of data and text segements, the start
// address of free memory and how many mamory that kernel has used.
void print_kernel_info() {
    extern u8 etext[], edata[], end[], init_kernel[];
    putstr("Special kernel symbols:\n");
    putstr("\tentry\t\t0x"); put_u64((u64) init_kernel, 16); putstr("\t(virtual)\n");
    putstr("\tetext\t\t0x"); put_u64((u64) etext, 16); putstr("\t(virtual)\n");
    putstr("\tedata\t\t0x"); put_u64((u64) edata, 16); putstr("\t(virtual)\n");
    putstr("\tend\t\t0x"); put_u64((u64) end, 16); putstr("\t(virtual)\n\n");
}

static void print_address(const char* name, u64 addr) {
    putch('\t'); putstr(name); putstr("\t0x"); put_u64(addr, 16); putch('\n');
}

void print_memory_info() {
    putstr("Memory layout:\n");
    print_address("DRAM_BEGIN_PA", DRAM_BEGIN_PA);
    print_address("DRAM_BEGIN_VA", DRAM_BEGIN_VA);
    print_address("DRAM_END_PA", DRAM_END_PA);
    print_address("DRAM_END_VA", DRAM_END_VA);
    print_address("KERNEL_BEGIN_PA", KERNEL_BEGIN_PA);
    print_address("KERNEL_BEGIN_VA", KERNEL_BEGIN_VA);
    print_address("KERNEL_END_PA", KERNEL_END_PA);
    print_address("KERNEL_END_VA", KERNEL_END_VA);
    print_address("USER_BEGIN_VA", USER_BEGIN);
    print_address("USER_END_VA", USER_END);
    putch('\n');
}

void print_pages_info () {
    putstr("Pages infomation:\n");

    putstr("\tg_pages begin\n"); 
    putstr("\t\t\t0x"); put_u64((u64) g_pages, 16); putstr("\t(virtual)\n");
    
    putstr("\tg_pages end\n"); 
    putstr("\t\t\t0x"); 
    put_u64((u64) (g_pages + g_num_qemu_pages + g_num_kernel_pages + g_num_free_pages), 16);
    putstr("\t(virtual)\n");
    
    putstr("\tnumber of qemu-reserved pages (0 ~ DRAM_BEGIN)\n");
    putstr("\t\t\t"); put_u64((u64) g_num_qemu_pages, 10); putch('\n');

    putstr("\tnumber of kernel-reserved pages (DRAM_BEGIN ~ KERNEL_END)\n");
    putstr("\t\t\t"); put_u64((u64) g_num_kernel_pages, 10); putch('\n');

    putstr("\tnumber of free pages (KERNEL_END_PA ~ DRAM_END_PA)\n");
    putstr("\t\t\t"); put_u64((u64) g_num_free_pages, 10); 
    putstr("\n\n");
}

