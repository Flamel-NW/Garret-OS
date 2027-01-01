#include "syscall.h"
#include "stdio.h"
#include "assert.h"
#include "unistd.h"
#include "errno.h"
#include "stat.h"
#include "string.h"

#define IFAT_BLOCK_SIZE 4096

static char buf[2 * IFAT_BLOCK_SIZE];

static void check_data(i32 fd, const char* data) {
    u64 len = strlen(data);
    ASSERT(len < sizeof(buf));
    ASSERT(sys_read(fd, buf, len) == (i32) len);
    buf[len] = '\0';
    ASSERT(strcmp(buf, data) == 0);
}

i32 main(void) {
    const char* path = "seektest.tmp";
    i32 fd = sys_open(path, O_CREATE | O_EXCL | O_RDWR);
    ASSERT(fd >= 0);

    // 写满第一块，再从块末尾前两个字节开始跨块写入。
    memset(buf, 'A', IFAT_BLOCK_SIZE);
    ASSERT(sys_write(fd, buf, IFAT_BLOCK_SIZE) == IFAT_BLOCK_SIZE);
    ASSERT(sys_seek(fd, -2, SEEK_CUR) == 0);
    ASSERT(sys_write(fd, "BCDE", 4) == 4);

    struct stat stat;
    u64 old_size = IFAT_BLOCK_SIZE + 2;
    ASSERT(sys_fstat(fd, &stat) == 0);
    ASSERT(stat.st_size == old_size);
    ASSERT(stat.st_blocks == 2);

    // 定位失败后，仍应从原来的位置读取。
    ASSERT(sys_seek(fd, IFAT_BLOCK_SIZE - 3, SEEK_SET) == 0);
    ASSERT(sys_seek(fd, -1, SEEK_SET) == -E_INVAL);
    ASSERT(sys_seek(fd, INT64_MAX, SEEK_CUR) == -E_TOO_BIG);
    check_data(fd, "ABCDE");

    // 从文件尾向前定位，覆盖边界两侧的 C 和 D。
    ASSERT(sys_seek(fd, 0, SEEK_SET) == 0);
    ASSERT(sys_seek(fd, -3, SEEK_END) == 0);
    ASSERT(sys_write(fd, "xy", 2) == 2);

    // 越过文件尾两个块，单独定位不应扩展文件。
    ASSERT(sys_seek(fd, sizeof(buf), SEEK_END) == 0);
    ASSERT(sys_fstat(fd, &stat) == 0);
    ASSERT(stat.st_size == old_size);
    ASSERT(stat.st_blocks == 2);
    ASSERT(sys_read(fd, buf, 1) == 0);

    ASSERT(sys_write(fd, "Z", 1) == 1);
    ASSERT(sys_fstat(fd, &stat) == 0);
    ASSERT(stat.st_size == old_size + sizeof(buf) + 1);
    ASSERT(stat.st_blocks == 4);

    // 从旧文件尾开始，逐字节检查补零区域。
    ASSERT(sys_seek(fd, old_size, SEEK_SET) == 0);
    memset(buf, 'X', sizeof(buf));
    ASSERT(sys_read(fd, buf, sizeof(buf)) == (i32) sizeof(buf));
    for (u64 i = 0; i < sizeof(buf); i++)
        ASSERT(buf[i] == 0);
    check_data(fd, "Z");
    ASSERT(sys_read(fd, buf, 1) == 0);

    // 从链尾重新定位到第一块，检查覆盖范围和相邻数据。
    ASSERT(sys_seek(fd, IFAT_BLOCK_SIZE - 3, SEEK_SET) == 0);
    check_data(fd, "ABxyE");

    ASSERT(sys_close(fd) == 0);
    ASSERT(sys_unlink(path) == 0);

    putstr("seektest pass.\n");
    return 0;
}
