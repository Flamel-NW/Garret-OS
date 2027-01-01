#include "syscall.h"
#include "stdio.h"
#include "assert.h"
#include "unistd.h"
#include "errno.h"
#include "stat.h"
#include "string.h"

i32 main(void) {
    const char* path = "filetest.tmp";
    const char data[] = "Hello, iFAT!";
    u64 len = sizeof(data) - 1;
    u32 open_flags = O_CREATE | O_EXCL | O_RDWR;
    struct stat stat;

    ASSERT(sys_open(path, O_RDONLY) == -E_NOENT);

    i32 fd = sys_open(path, open_flags);
    ASSERT(fd >= 0);
    ASSERT(sys_open(path, open_flags) == -E_EXISTS);

    ASSERT(sys_fstat(fd, &stat) == 0);
    ASSERT((stat.st_mode & S_IFMT) == S_IFREG);
    ASSERT(stat.st_nlinks == 1);
    ASSERT(stat.st_size == 0);
    ASSERT(stat.st_blocks == 0);

    ASSERT(sys_write(fd, data, len) == (i32) len);
    ASSERT(sys_fstat(fd, &stat) == 0);
    ASSERT(stat.st_size == len);
    ASSERT(stat.st_blocks == 1);
    ASSERT(sys_fsync(fd) == 0);
    ASSERT(sys_close(fd) == 0);

    fd = sys_open(path, O_RDONLY);
    ASSERT(fd >= 0);

    // 多请求一个字节，检查读取是否在文件末尾停止。
    char buf[sizeof(data)];
    ASSERT(sys_read(fd, buf, sizeof(buf)) == (i32) len);
    buf[len] = '\0';
    ASSERT(strcmp(buf, data) == 0);
    ASSERT(sys_read(fd, buf, 1) == 0);
    ASSERT(sys_close(fd) == 0);

    ASSERT(sys_unlink(path) == 0);
    ASSERT(sys_open(path, O_RDONLY) == -E_NOENT);

    putstr("filetest pass.\n");
    return 0;
}
