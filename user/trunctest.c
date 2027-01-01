#include "syscall.h"
#include "stdio.h"
#include "assert.h"
#include "unistd.h"
#include "errno.h"
#include "stat.h"
#include "string.h"

#define IFAT_BLOCK_SIZE 4096

static char buf[2 * IFAT_BLOCK_SIZE + 1];

static void check_size(i32 fd, u64 size, u64 num_blocks) {
    struct stat stat;
    ASSERT(sys_fstat(fd, &stat) == 0);
    ASSERT(stat.st_size == size);
    ASSERT(stat.st_blocks == num_blocks);
}

i32 main(void) {
    const char* path = "trunctest.tmp";
    i32 old_fd = sys_open(path, O_CREATE | O_EXCL | O_RDWR);
    ASSERT(old_fd >= 0);

    memset(buf, 'A', sizeof(buf));
    ASSERT(sys_write(old_fd, buf, sizeof(buf)) == (i32) sizeof(buf));
    check_size(old_fd, sizeof(buf), 3);

    // 只读打开不能截断，单独指定 O_CREATE 也应保留已有内容。
    ASSERT(sys_open(path, O_RDONLY | O_TRUNC) == -E_INVAL);
    i32 fd = sys_open(path, O_CREATE | O_RDWR);
    ASSERT(fd >= 0);
    check_size(fd, sizeof(buf), 3);
    char c = 0;
    ASSERT(sys_read(fd, &c, 1) == 1);
    ASSERT(c == 'A');
    ASSERT(sys_close(fd) == 0);

    // 截断前把旧描述符定位到第三块开头。
    ASSERT(sys_seek(old_fd, 2 * IFAT_BLOCK_SIZE, SEEK_SET) == 0);
    fd = sys_open(path, O_RDWR | O_TRUNC);
    ASSERT(fd >= 0);
    check_size(old_fd, 0, 0);
    ASSERT(sys_read(old_fd, buf, 1) == 0);
    ASSERT(sys_read(fd, buf, 1) == 0);

    // 两次打开共享文件长度，分别保留自己的偏移。
    ASSERT(sys_write(fd, "B", 1) == 1);
    check_size(old_fd, 1, 1);
    ASSERT(sys_write(old_fd, "C", 1) == 1);
    check_size(fd, sizeof(buf), 3);
    ASSERT(sys_close(old_fd) == 0);
    ASSERT(sys_close(fd) == 0);

    // 重新打开，检查两次写入之间没有残留截断前的数据。
    fd = sys_open(path, O_RDONLY);
    ASSERT(fd >= 0);
    memset(buf, 'X', sizeof(buf));
    ASSERT(sys_read(fd, buf, sizeof(buf)) == (i32) sizeof(buf));
    ASSERT(buf[0] == 'B');
    for (u64 i = 1; i < sizeof(buf) - 1; i++)
        ASSERT(buf[i] == 0);
    ASSERT(buf[sizeof(buf) - 1] == 'C');
    ASSERT(sys_read(fd, buf, 1) == 0);
    ASSERT(sys_close(fd) == 0);
    ASSERT(sys_unlink(path) == 0);

    putstr("trunctest pass.\n");
    return 0;
}
