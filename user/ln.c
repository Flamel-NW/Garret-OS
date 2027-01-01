#include "errno.h"
#include "file.h"
#include "string.h"
#include "syscall.h"

i32 main(i32 argc, char* argv[]) {
    bool symbolic = argc > 1 && !strcmp(argv[1], "-s");
    if (argc != (symbolic ? 4 : 3)) {
        puterr("usage: ln [-s] target new_path\n");
        return -E_INVAL;
    }

    const char* target = argv[argc - 2];
    const char* path = argv[argc - 1];
    i32 ret = symbolic ? sys_symlink(target, path) : sys_link(target, path);
    if (ret) {
        const char* parts[] = { "ln: cannot link ", target, " to ", path, NULL };
        write_error(parts, ret);
    }
    return ret;
}
