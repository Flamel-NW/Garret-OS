#include "syscall.h"
#include "stdio.h"
#include "assert.h"
#include "unistd.h"
#include "errno.h"
#include "stat.h"
#include "string.h"

i32 main(void) {
    const char* old_path = "linktest.tmp";
    const char* new_path = "linktest.link";
    const char data[] = "hello";
    u64 len = sizeof(data) - 1;
    struct stat stat;

    i32 fd = sys_open(old_path, O_CREATE | O_EXCL | O_RDWR);
    ASSERT(fd >= 0);
    ASSERT(sys_write(fd, data, len) == (i32) len);
    ASSERT(sys_close(fd) == 0);

    ASSERT(sys_link(old_path, new_path) == 0);
    fd = sys_open(new_path, O_RDONLY);
    ASSERT(fd >= 0);
    ASSERT(sys_fstat(fd, &stat) == 0 && stat.st_nlinks == 2);
    ASSERT(sys_close(fd) == 0);

    // 删除原名后，通过另一个名称重新打开同一份数据。
    ASSERT(sys_unlink(old_path) == 0);
    ASSERT(sys_open(old_path, O_RDONLY) == -E_NOENT);
    fd = sys_open(new_path, O_RDONLY);
    ASSERT(fd >= 0);
    char buf[sizeof(data)];
    ASSERT(sys_read(fd, buf, sizeof(buf)) == (i32) len);
    buf[len] = '\0';
    ASSERT(strcmp(buf, data) == 0);

    ASSERT(sys_link(new_path, new_path) == -E_EXISTS);
    ASSERT(sys_fstat(fd, &stat) == 0 && stat.st_nlinks == 1);
    ASSERT(sys_unlink(new_path) == 0);
    ASSERT(sys_fstat(fd, &stat) == 0 && stat.st_nlinks == 0);
    ASSERT(sys_link(new_path, old_path) == -E_NOENT);
    ASSERT(sys_close(fd) == 0);
    ASSERT(sys_link(".", old_path) == -E_IS_DIR);

    putstr("linktest pass.\n");
    return 0;
}
