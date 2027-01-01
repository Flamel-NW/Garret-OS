#include "syscall.h"
#include "stdio.h"
#include "assert.h"
#include "unistd.h"
#include "errno.h"
#include "stat.h"
#include "string.h"

#define IFAT_BLOCK_SIZE 4096

static char buf[IFAT_BLOCK_SIZE + 1];

static void write_data(i32 fd, char c) {
    ASSERT(sys_seek(fd, 0, SEEK_SET) == 0);
    memset(buf, c, sizeof(buf));
    ASSERT(sys_write(fd, buf, sizeof(buf)) == (i32) sizeof(buf));
}

static void check_data(i32 fd, char expected) {
    ASSERT(sys_seek(fd, 0, SEEK_SET) == 0);
    memset(buf, 0, sizeof(buf));
    ASSERT(sys_read(fd, buf, sizeof(buf)) == (i32) sizeof(buf));
    for (u64 i = 0; i < sizeof(buf); i++)
        ASSERT(buf[i] == expected);
    ASSERT(sys_read(fd, buf, 1) == 0);
}

i32 main(void) {
    const char* path = "unlinktest.tmp";
    const char* last_path = "unlinktest.last";
    u32 open_flags = O_CREATE | O_EXCL | O_RDWR;
    struct stat stat;

    ASSERT(sys_unlink(".") == -E_INVAL);
    ASSERT(sys_unlink("..") == -E_INVAL);

    i32 fd = sys_open(path, open_flags);
    ASSERT(fd >= 0);
    write_data(fd, 'A');
    i32 old_fd = sys_dup(fd, FD_AUTO);
    ASSERT(old_fd >= 0);
    ASSERT(sys_fstat(old_fd, &stat) == 0);
    ASSERT(stat.st_nlinks == 1);

    // 删除目录项后，两个描述符仍指向原文件。
    ASSERT(sys_unlink(path) == 0);
    ASSERT(sys_open(path, O_RDONLY) == -E_NOENT);
    ASSERT(sys_unlink(path) == -E_NOENT);
    ASSERT(sys_fstat(fd, &stat) == 0);
    ASSERT(stat.st_nlinks == 0);
    ASSERT(stat.st_size == sizeof(buf));
    ASSERT(stat.st_blocks == 2);
    ASSERT(sys_close(fd) == 0);

    // 同名新文件与原文件应各自拥有独立的块链。
    fd = sys_open(path, open_flags);
    ASSERT(fd >= 0);
    ASSERT(sys_fstat(fd, &stat) == 0);
    ASSERT(stat.st_nlinks == 1);
    ASSERT(stat.st_size == 0);
    write_data(fd, 'B');
    check_data(old_fd, 'A');
    write_data(old_fd, 'C');
    check_data(old_fd, 'C');
    ASSERT(sys_close(old_fd) == 0);

    // 原文件的最后一个引用已释放，再创建一个占两块的文件。
    i32 last_fd = sys_open(last_path, open_flags);
    ASSERT(last_fd >= 0);
    write_data(last_fd, 'D');
    ASSERT(sys_close(last_fd) == 0);
    check_data(fd, 'B');
    ASSERT(sys_close(fd) == 0);

    // 删除非末项后，原末项仍应能按名称打开。
    ASSERT(sys_unlink(path) == 0);
    ASSERT(sys_open(path, O_RDONLY) == -E_NOENT);
    fd = sys_open(last_path, O_RDONLY);
    ASSERT(fd >= 0);
    check_data(fd, 'D');
    ASSERT(sys_close(fd) == 0);
    ASSERT(sys_unlink(last_path) == 0);
    ASSERT(sys_open(last_path, O_RDONLY) == -E_NOENT);

    putstr("unlinktest pass.\n");
    return 0;
}
