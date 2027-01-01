#include "errno.h"
#include "file.h"
#include "stdio.h"
#include "syscall.h"

i32 main(i32 argc, char* argv[]) {
    bool force = false;
    i32 first = get_options(argc, argv, "f", &force);
    if (first < 0 || (first >= argc && !force)) {
        putstr("usage: rm [-f] [--] path ...\n");
        return -E_INVAL;
    }

    i32 result = 0;
    for (i32 i = first; i < argc; i++) {
        // unlink 只移除末级名称，删除软链接不会删除其目标。
        i32 ret = sys_unlink(argv[i]);
        if (ret && !(force && ret == -E_NOENT))
            result = report_file_error("rm: cannot remove ", argv[i], ret);
    }
    return result;
}
