#include "assert.h"

#include "defs.h"
#include "stdio.h"
#include "syscall.h"
#include "errno.h"
#include "stdlib.h"


static bool is_panic = false;

static void panic_dead() __attribute__((noreturn));

static void panic_dead() {
    sys_exit(-E_PANIC);
    while (true)
        continue;
}


static void report_assert(const char* message, const char* file, const char* func,
        i32 line, const char* str) {
    char number[16];
    i32toa(line, 10, number, sizeof(number));
    const char* parts[] = {
        message, file, ", func: ", func, ", line: ", number, ".\n", str, "\n\n", NULL
    };
    write_error(parts, 0);
}

void warn(const char* file, const char* func, i32 line, const char* str) {
    report_assert("user warning at file: ", file, func, line, str);
}

void panic(const char* file, const char* func, i32 line, const char* str) {
    if (!is_panic) {
        is_panic = true;
        report_assert("user panic at file: ", file, func, line, str);
    }
    panic_dead();
}
