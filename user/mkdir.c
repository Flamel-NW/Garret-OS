#include "errno.h"
#include "stdio.h"
#include "syscall.h"

i32 main(i32 argc, char* argv[]) {
    if (argc < 2) {
        putstr("usage: mkdir path ...\n");
        return -E_INVAL;
    }

    i32 result = 0;
    for (i32 i = 1; i < argc; i++) {
        i32 ret = sys_mkdir(argv[i]);
        if (ret) {
            putstr("mkdir: cannot create "); putstr(argv[i]);
            putstr(", error "); put_i64(ret, 10); putch('\n');
            result = ret;
        }
    }
    return result;
}
