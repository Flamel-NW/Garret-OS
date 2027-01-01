#include "timer.h"

#include "defs.h"
#include "riscv.h"
#include "stdio.h"
#include "sbi.h"


volatile u64 g_ticks;

// QEMU virt 的 timebase 为 10 MHz，每 10 ms 计一个滴答。
#define TIMER_INTERVAL 100000

static u64 g_next_timer;

static u64 get_cycles() {
    u64 n;
    __asm__ volatile (
        "rdtime %0"
        : "=r" (n)
    );
    return n;
}

void init_timer() {
    g_ticks = 0;
    g_next_timer = get_cycles() + TIMER_INTERVAL;
    sbi_set_timer(g_next_timer);
    CSRRS(sie, SIR_STI);

    putstr("setup timer interrupts\n\n");
}

u64 set_next_timer() {
    // 以原定期限为基准，关中断期间错过的滴答一次补齐。
    u64 now = get_cycles();
    u64 ticks = 0;
    if (now >= g_next_timer) {
        ticks = (now - g_next_timer) / TIMER_INTERVAL + 1;
        g_next_timer += ticks * TIMER_INTERVAL;
    }
    sbi_set_timer(g_next_timer);
    return ticks;
}
