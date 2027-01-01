#include "errno.h"
#include "stdio.h"
#include "string.h"
#include "syscall.h"

i32 main(i32 argc, char* argv[]) {
    bool symbolic = argc > 1 && !strcmp(argv[1], "-s");
    if (argc != (symbolic ? 4 : 3)) {
        putstr("usage: ln [-s] target new_path\n");
        return -E_INVAL;
    }

    const char* target = argv[argc - 2];
    const char* path = argv[argc - 1];
    i32 ret = symbolic ? sys_symlink(target, path) : sys_link(target, path);
    if (ret) {
        putstr("ln: cannot link "); putstr(target);
        putstr(" to "); putstr(path);
        putstr(", error "); put_i64(ret, 10); putch('\n');
    }
    return ret;
}
