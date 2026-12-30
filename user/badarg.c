#include "stdio.h"
#include "assert.h"
#include "syscall.h"

#define MAGIC   0xbeaf

i32 main() {
    i32 pid;
    i32 code;

    if (!(pid = sys_fork())) {
        putstr("fork ok.\n");
        for (i32 i = 0; i < 10; i++) {
            sys_yield();
        }
        sys_exit(MAGIC);
    }
    ASSERT(pid > 0);
    ASSERT(sys_wait(-1, NULL) != 0);
    ASSERT(sys_wait(pid, (void*) 0xC0000000) != 0);
    ASSERT(sys_wait(pid, &code) == 0 && code == MAGIC);

    putstr("badarg pass.\n");
    return 0;
}