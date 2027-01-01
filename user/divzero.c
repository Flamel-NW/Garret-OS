#include "assert.h"
#include "stdio.h"

i32 main() {
    // C 的整数除零没有定义，直接检查 RISC-V 的有符号除法指令。
    i32 value;
    __asm__ volatile ("divw %0, %1, zero" : "=r" (value) : "r" (1));
    putstr("value is "); put_i64(value, 16); putstr(" (should be -1 in RISC-V).\n");
    ASSERT(value == -1);
    putstr("divzero pass.\n");
    return 0;
}
