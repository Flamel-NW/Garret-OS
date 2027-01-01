#include "file.h"
#include "stdio.h"
#include "string.h"
#include "syscall.h"
#include "unistd.h"

i32 main(void) {
    static char path[MAX_FILE_PATH_LEN + 1];
    i32 ret = sys_getcwd(path, sizeof(path));
    if (ret) {
        putstr("pwd: cannot get current directory, error "); put_i64(ret, 10); putch('\n');
        return ret;
    }

    u64 len = strlen(path);
    path[len++] = '\n';
    return write_output("pwd", path, len);
}
