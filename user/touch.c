#include "errno.h"
#include "file.h"
#include "stdio.h"
#include "syscall.h"
#include "unistd.h"

i32 main(i32 argc, char* argv[]) {
    bool no_create = false;
    i32 first = get_options(argc, argv, "c", &no_create);
    if (first < 0 || first >= argc) {
        putstr("usage: touch [-c] [--] path ...\n");
        return -E_INVAL;
    }

    // iFAT 没有时间戳。打开已有文件时保留原内容。
    i32 result = 0;
    for (i32 i = first; i < argc; i++) {
        i32 fd = sys_open(argv[i], O_WRONLY | (no_create ? 0 : O_CREATE));
        if (no_create && fd == -E_NOENT)
            continue;
        i32 ret = fd < 0 ? fd : sys_close(fd);
        if (ret)
            result = report_file_error("touch: cannot open ", argv[i], ret);
    }
    return result;
}
