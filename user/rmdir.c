#include "errno.h"
#include "file.h"
#include "syscall.h"

i32 main(i32 argc, char* argv[]) {
    if (argc < 2) {
        puterr("usage: rmdir path ...\n");
        return -E_INVAL;
    }

    i32 result = 0;
    for (i32 i = 1; i < argc; i++) {
        i32 ret = sys_rmdir(argv[i]);
        if (ret)
            result = report_file_error("rmdir: cannot remove ", argv[i], ret);
    }
    return result;
}
