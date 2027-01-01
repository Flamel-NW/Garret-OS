#include "syscall.h"
#include "stdio.h"
#include "assert.h"
#include "unistd.h"
#include "errno.h"
#include "stat.h"
#include "stdlib.h"
#include "string.h"

// 沿用 xv6 symlinktest 的 NINODE + 2 个同时存在的软链接。
#define SYMLINK_COUNT 52

static void test_symlink(void) {
    const char a[] = "/symlinktest.a";
    const char b[] = "/symlinktest.b";
    struct stat stat;
    char buf[sizeof(a)];
    i32 fd1 = sys_open(a, O_CREATE | O_EXCL | O_RDWR);
    ASSERT(fd1 >= 0);
    ASSERT(sys_symlink(a, b) == 0);
    ASSERT(sys_write(fd1, "abcd", 4) == 4);
    ASSERT(sys_fstat(fd1, &stat) == 0 && stat.st_nlinks == 1);

    i32 fd2 = sys_open(b, O_RDONLY | O_NOFOLLOW);
    ASSERT(fd2 >= 0);
    ASSERT(sys_fstat(fd2, &stat) == 0 && (stat.st_mode & S_IFMT) == S_IFLNK);
    ASSERT(stat.st_size == sizeof(a) - 1);
    ASSERT(sys_close(fd2) == 0);
    ASSERT(sys_readlink(b, buf, sizeof(buf)) == sizeof(a) - 1);
    buf[sizeof(a) - 1] = '\0';
    ASSERT(strcmp(buf, a) == 0);
    buf[0] = buf[1] = '#';
    ASSERT(sys_readlink(b, buf, 1) == 1 && buf[0] == '/' && buf[1] == '#');

    fd2 = sys_open(b, O_RDWR);
    ASSERT(fd2 >= 0);
    ASSERT(sys_read(fd2, buf, 1) == 1 && buf[0] == 'a');
    ASSERT(sys_unlink(a) == 0);
    ASSERT(sys_open(b, O_RDWR) == -E_NOENT);
    ASSERT(sys_symlink(b, a) == 0);
    ASSERT(sys_open(b, O_RDWR) == -E_LOOP);
    ASSERT(sys_close(fd1) == 0);
    ASSERT(sys_close(fd2) == 0);
    ASSERT(sys_unlink(a) == 0);
    ASSERT(sys_unlink(b) == 0);

    ASSERT(sys_symlink("symlinktest.missing", "symlinktest.c") == 0);
    ASSERT(sys_open("symlinktest.c", O_CREATE | O_EXCL | O_RDWR) == -E_EXISTS);
    ASSERT(sys_unlink("symlinktest.c") == 0);

    ASSERT(sys_symlink("symlinktest.2", "symlinktest.1") == 0);
    ASSERT(sys_symlink("symlinktest.3", "symlinktest.2") == 0);
    ASSERT(sys_symlink("symlinktest.4", "symlinktest.3") == 0);
    fd1 = sys_open("symlinktest.4", O_CREATE | O_EXCL | O_RDWR);
    ASSERT(fd1 >= 0);
    fd2 = sys_open("symlinktest.1", O_RDWR);
    ASSERT(fd2 >= 0);
    ASSERT(sys_write(fd2, "#", 1) == 1);
    ASSERT(sys_read(fd1, buf, 1) == 1 && buf[0] == '#');
    ASSERT(sys_close(fd1) == 0);
    ASSERT(sys_close(fd2) == 0);
    ASSERT(sys_unlink("symlinktest.1") == 0);
    ASSERT(sys_unlink("symlinktest.2") == 0);
    ASSERT(sys_unlink("symlinktest.3") == 0);

    const char prefix[] = "symlinktest.link";
    u64 prefix_len = sizeof(prefix) - 1;
    char names[SYMLINK_COUNT][sizeof(prefix) + 2];
    for (u32 i = 0; i < SYMLINK_COUNT; i++) {
        strcpy(names[i], prefix);
        ASSERT(u32toa(i, 10, names[i] + prefix_len, sizeof(names[i]) - prefix_len));
        ASSERT(sys_symlink("symlinktest.4", names[i]) == 0);
    }
    for (u32 i = 0; i < SYMLINK_COUNT; i++) {
        fd1 = sys_open(names[i], O_RDONLY);
        ASSERT(fd1 >= 0);
        ASSERT(sys_read(fd1, buf, sizeof(buf)) == 1 && buf[0] == '#');
        ASSERT(sys_close(fd1) == 0);
        ASSERT(sys_unlink(names[i]) == 0);
    }
    ASSERT(sys_unlink("symlinktest.4") == 0);

    ASSERT(sys_symlink("/symlinktest", a) == 0);
    fd1 = sys_open(a, O_RDONLY);
    ASSERT(fd1 >= 0);
    ASSERT(sys_close(fd1) == 0);
    ASSERT(sys_unlink(a) == 0);
}

static void test_concurrent_symlink(void) {
    const char* path = "symlinktest.y";
    i32 pids[2];
    u32 count = sizeof(pids) / sizeof(pids[0]);
    ASSERT(sys_symlink("symlinktest", path) == 0);
    for (u32 i = 0; i < count; i++) {
        pids[i] = sys_fork();
        ASSERT(pids[i] >= 0);
        if (!pids[i]) {
            srand(97 + i);
            for (u32 j = 0; j < 100; j++) {
                if (rand() % 3) {
                    i32 ret = sys_unlink(path);
                    ASSERT(!ret || ret == -E_NOENT);
                    continue;
                }
                i32 ret = sys_symlink("symlinktest", path);
                ASSERT(!ret || ret == -E_EXISTS);
                i32 fd = sys_open(path, O_RDONLY | O_NOFOLLOW);
                if (fd == -E_NOENT)
                    continue;
                ASSERT(fd >= 0);
                struct stat stat;
                ASSERT(sys_fstat(fd, &stat) == 0 && (stat.st_mode & S_IFMT) == S_IFLNK);
                ASSERT(sys_close(fd) == 0);
            }
            sys_exit(0);
        }
    }
    for (u32 i = 0; i < count; i++) {
        i32 status;
        ASSERT(sys_wait(pids[i], &status) == 0 && status == 0);
    }
    i32 ret = sys_unlink(path);
    ASSERT(!ret || ret == -E_NOENT);
}

i32 main(void) {
    test_symlink();
    test_concurrent_symlink();
    putstr("symlinktest pass.\n");
    return 0;
}
