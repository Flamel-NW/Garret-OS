#include "errno.h"
#include "stdio.h"
#include "syscall.h"
#include "unistd.h"

i32 main(i32 argc, char* argv[]) {
    if (argc != 2) {
        putstr("usage: readlink path\n");
        return -E_INVAL;
    }

    static char buf[MAX_FILE_PATH_LEN + 1];
    i32 len = sys_readlink(argv[1], buf, MAX_FILE_PATH_LEN);
    if (len < 0) {
        putstr("readlink: cannot read "); putstr(argv[1]);
        putstr(", error "); put_i64(len, 10); putch('\n');
        return len;
    }
    buf[len++] = '\n';
    i32 written = 0;
    while (written < len) {
        i32 ret = sys_write(FD_STDOUT, buf + written, len - written);
        if (ret <= 0)
            return ret < 0 ? ret : -E_UNSPECIFIED;
        written += ret;
    }
    return 0;
}
