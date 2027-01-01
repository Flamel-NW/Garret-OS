#include "syscall.h"
#include "stdio.h"
#include "assert.h"
#include "unistd.h"
#include "errno.h"
#include "stat.h"
#include "dirent.h"
#include "string.h"

i32 main(void) {
    char cwd[sizeof("disk:/")];
    ASSERT(sys_getcwd(cwd, sizeof(cwd) - 1) == -E_NO_MEM);
    ASSERT(sys_getcwd(cwd, sizeof(cwd)) == 0);
    ASSERT(strcmp(cwd, "disk:/") == 0);

    ASSERT(sys_open("/", O_WRONLY) == -E_IS_DIR);
    i32 fd = sys_open("/", O_RDONLY);
    ASSERT(fd >= 0);

    struct stat stat;
    ASSERT(sys_fstat(fd, &stat) == 0);
    ASSERT((stat.st_mode & S_IFMT) == S_IFDIR);

    char c;
    ASSERT(sys_read(fd, &c, 1) == -E_IS_DIR);

    // 前两项固定为 "." 和 ".."，其余文件的排列顺序由镜像决定。
    struct dirent entry = { 0 };
    i64 index = 0;
    bool is_found = false;
    i32 ret;
    while ((ret = sys_get_dir_entry(fd, &entry)) == 0) {
        ASSERT(entry.offset == index + 1);
        if (index == 0)
            ASSERT(strcmp(entry.name, ".") == 0);
        else if (index == 1)
            ASSERT(strcmp(entry.name, "..") == 0);
        else if (strcmp(entry.name, "dirtest") == 0) {
            ASSERT(!is_found);
            is_found = true;
        }
        index++;
    }
    ASSERT(ret == -E_NOENT);
    ASSERT(entry.offset == index);
    ASSERT(is_found);

    // 目录项序号由调用者保存，重置后可以从头遍历。
    entry.offset = 0;
    ASSERT(sys_get_dir_entry(fd, &entry) == 0);
    ASSERT(strcmp(entry.name, ".") == 0);
    ASSERT(entry.offset == 1);
    ASSERT(sys_close(fd) == 0);

    const char* paths[] = {
        "dirtest", "./dirtest", "../dirtest",
        "/dirtest", ":/dirtest", "disk:/dirtest", "disk://./dirtest"
    };
    for (u64 i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        fd = sys_open(paths[i], O_RDONLY);
        ASSERT(fd >= 0);
        ASSERT(sys_fstat(fd, &stat) == 0);
        ASSERT((stat.st_mode & S_IFMT) == S_IFREG);
        ASSERT(sys_get_dir_entry(fd, &entry) == -E_NOT_DIR);
        ASSERT(sys_close(fd) == 0);
    }

    ASSERT(sys_open("dirtest/", O_RDONLY) == -E_NOT_DIR);
    ASSERT(sys_open("dirtest/.", O_RDONLY) == -E_NOT_DIR);

    putstr("dirtest pass.\n");
    return 0;
}
