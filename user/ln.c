#include "errno.h"
#include "stdio.h"
#include "syscall.h"

i32 main(i32 argc, char* argv[]) {
    if (argc != 3) {
        putstr("usage: ln old_path new_path\n");
        return -E_INVAL;
    }

    i32 ret = sys_link(argv[1], argv[2]);
    if (ret) {
        putstr("ln: cannot link "); putstr(argv[1]);
        putstr(" to "); putstr(argv[2]);
        putstr(", error "); put_i64(ret, 10); putch('\n');
    }
    return ret;
}
