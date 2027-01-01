#include "defs.h"
#include "ide.h"
#include "schedule.h"
#include "stdio.h"
#include "string.h"
#include "debug.h"
#include "swap.h"
#include "timer.h"
#include "trap.h"
#include "pmm.h"
#include "vmm.h"
#include "proc.h"
#include "fs.h"


i32 init_kernel() __attribute__((noreturn));

i32 init_kernel() {
    // 清bss段
    extern u8 edata[], end[];
    memset(edata, 0, end - edata);

    putstr("\n\n---Garret-OS is loading...---\n");
    putstr("Github:\thttps://github.com/Flamel-NW/Garret-OS\n");
    putstr("Email:\tflamel.nw@qq.com\n\n\n");

    print_memory_info();
    print_kernel_info();

    init_pmm();
    print_pages_info();

    init_idt();

    init_ide();
    init_swap();
    test_vmm();

    init_scheduler();
    init_proc();

    init_fs();

    init_timer();

    // 启动断点只检查异常返回，清零 a7 以免误匹配 EBREAK_MAGIC。
    register u64 a7 __asm__ ("a7") = 0;
    __asm__ volatile ("c.ebreak" :: "r" (a7));

    run_idle();
}
