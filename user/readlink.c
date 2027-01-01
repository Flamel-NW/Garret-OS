#include "errno.h"
#include "file.h"
#include "syscall.h"
#include "unistd.h"

i32 main(i32 argc, char* argv[]) {
    if (argc != 2) {
        puterr("usage: readlink path\n");
        return -E_INVAL;
    }

    static char buf[MAX_FILE_PATH_LEN + 1];
    i32 len = sys_readlink(argv[1], buf, MAX_FILE_PATH_LEN);
    if (len < 0)
        return report_file_error("readlink: cannot read ", argv[1], len);
    buf[len++] = '\n';
    return write_output("readlink", buf, len);
}
