#include "syscall.h"
#include "stdio.h"
#include "assert.h"
#include "unistd.h"
#include "errno.h"
#include "stat.h"
#include "string.h"

#define IFAT_BLOCK_SIZE 4096

static char buf[IFAT_BLOCK_SIZE + 1];

static void check_size(i32 fd, u64 size, u64 num_blocks) {
    struct stat stat;
    ASSERT(sys_fstat(fd, &stat) == 0);
    ASSERT(stat.st_size == size);
    ASSERT(stat.st_blocks == num_blocks);
}

i32 main(void) {
    const char* path = "fulltest.tmp";
    const char* reserve_path = "fulltest.reserve";
    u32 open_flags = O_CREATE | O_EXCL | O_RDWR;

    i32 fd = sys_open(path, open_flags);
    ASSERT(fd >= 0);

    // 预留一个数据块，稍后通过截断精确释放这一块。
    i32 reserve_fd = sys_open(reserve_path, open_flags);
    ASSERT(reserve_fd >= 0);
    ASSERT(sys_write(reserve_fd, "R", 1) == 1);
    ASSERT(sys_close(reserve_fd) == 0);

    memset(buf, 'A', sizeof(buf));
    u64 num_blocks = 0;
    i32 ret;
    while ((ret = sys_write(fd, buf, IFAT_BLOCK_SIZE)) == IFAT_BLOCK_SIZE)
        num_blocks++;
    ASSERT(ret == -E_NO_SPACE);
    ASSERT(num_blocks > 0);
    u64 size = num_blocks * IFAT_BLOCK_SIZE;
    check_size(fd, size, num_blocks);

    // 磁盘已满，覆盖末字节可以成功，追加的字节无法写入。
    ASSERT(sys_seek(fd, -1, SEEK_END) == 0);
    ASSERT(sys_write(fd, "BC", 2) == 1);
    ASSERT(sys_write(fd, "C", 1) == -E_NO_SPACE);
    ASSERT(sys_seek(fd, -2, SEEK_CUR) == 0);
    char tail[3];
    ASSERT(sys_read(fd, tail, sizeof(tail)) == 2);
    ASSERT(tail[0] == 'A' && tail[1] == 'B');
    check_size(fd, size, num_blocks);

    // 只剩一个空闲块，跳过一整块再写需要两个新块。
    reserve_fd = sys_open(reserve_path, O_RDWR | O_TRUNC);
    ASSERT(reserve_fd >= 0);
    ASSERT(sys_seek(fd, IFAT_BLOCK_SIZE, SEEK_END) == 0);
    ASSERT(sys_write(fd, "X", 1) == -E_NO_SPACE);
    check_size(fd, size, num_blocks);

    // 上次失败应归还补零时分配的块，另一文件恰好能写入一块。
    ASSERT(sys_write(reserve_fd, buf, sizeof(buf)) == IFAT_BLOCK_SIZE);
    check_size(reserve_fd, IFAT_BLOCK_SIZE, 1);
    ASSERT(sys_write(reserve_fd, "X", 1) == -E_NO_SPACE);
    ASSERT(sys_close(reserve_fd) == 0);
    ASSERT(sys_unlink(reserve_path) == 0);

    // 失败的写入应保留偏移，向前退一块正好回到原文件尾。
    ASSERT(sys_seek(fd, -IFAT_BLOCK_SIZE, SEEK_CUR) == 0);
    ASSERT(sys_write(fd, "C", 1) == 1);
    check_size(fd, size + 1, num_blocks + 1);
    ASSERT(sys_seek(fd, -2, SEEK_CUR) == 0);
    ASSERT(sys_read(fd, tail, sizeof(tail)) == 2);
    ASSERT(tail[0] == 'B' && tail[1] == 'C');

    ASSERT(sys_close(fd) == 0);
    ASSERT(sys_unlink(path) == 0);

    putstr("fulltest pass.\n");
    return 0;
}
