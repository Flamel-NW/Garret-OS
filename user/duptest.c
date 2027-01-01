#include "syscall.h"
#include "stdio.h"
#include "assert.h"
#include "unistd.h"
#include "errno.h"

static void check_char(i32 fd, char expected) {
    char c = 0;
    ASSERT(sys_read(fd, &c, 1) == 1);
    ASSERT(c == expected);
}

i32 main(void) {
    const char* path = "duptest.tmp";
    i32 fd = sys_open(path, O_CREATE | O_EXCL | O_RDWR);
    ASSERT(fd >= 0);
    ASSERT(sys_write(fd, "ABCD", 4) == 4);
    ASSERT(sys_seek(fd, 1, SEEK_SET) == 0);

    i32 dup_fd = sys_dup(fd, FD_AUTO);
    ASSERT(dup_fd > fd);
    ASSERT(sys_dup(fd, -1) == -E_INVAL);
    ASSERT(sys_dup(fd, fd) == -E_BUSY);

    // 副本从偏移 1 覆盖 B，原描述符仍从偏移 1 读取。
    ASSERT(sys_write(dup_fd, "X", 1) == 1);
    ASSERT(sys_dup(fd, dup_fd) == -E_BUSY);
    check_char(fd, 'X');

    // 关闭原描述符后，副本仍可读取，并能复制回刚空出的槽位。
    ASSERT(sys_close(fd) == 0);
    ASSERT(sys_dup(fd, FD_AUTO) == -E_INVAL);
    check_char(dup_fd, 'C');
    ASSERT(sys_dup(dup_fd, FD_AUTO) == fd);

    i32 read_fd = sys_open(path, O_RDONLY);
    ASSERT(read_fd >= 0);
    i32 write_fd = sys_open(path, O_WRONLY);
    ASSERT(write_fd >= 0);
    ASSERT(sys_close(fd) == 0);
    ASSERT(sys_close(dup_fd) == 0);

    // 两个槽位都空闲，先指定较大的编号，再自动分配较小的编号。
    ASSERT(sys_dup(write_fd, dup_fd) == dup_fd);
    ASSERT(sys_dup(read_fd, FD_AUTO) == fd);
    ASSERT(sys_close(write_fd) == 0);
    ASSERT(sys_close(read_fd) == 0);

    // fd 只读，dup_fd 只写。失败的读写不应推进偏移。
    char c;
    ASSERT(sys_write(fd, "Z", 1) == -E_INVAL);
    ASSERT(sys_read(dup_fd, &c, 1) == -E_INVAL);
    ASSERT(sys_write(dup_fd, "Y", 1) == 1);
    check_char(fd, 'Y');
    check_char(fd, 'X');

    ASSERT(sys_close(dup_fd) == 0);
    ASSERT(sys_close(fd) == 0);
    ASSERT(sys_unlink(path) == 0);

    putstr("duptest pass.\n");
    return 0;
}
