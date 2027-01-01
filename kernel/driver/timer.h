#ifndef __KERNEL_DRIVER_TIMER_H__
#define __KERNEL_DRIVER_TIMER_H__

#include "defs.h"

#define TIMER_FREQ 10000000     // QEMU virt 的 timebase 为 10 MHz

extern volatile u64 g_ticks;

u64 get_cycles();
void init_timer();
// 设置下一次中断，返回已经过去的完整滴答数。
u64 set_next_timer();

#endif // __KERNEL_DRIVER_TIMER_H__
