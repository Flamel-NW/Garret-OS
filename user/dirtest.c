#include "syscall.h"
#include "stdio.h"
#include "assert.h"
#include "unistd.h"
#include "errno.h"
#include "stat.h"
#include "dirent.h"
#include "string.h"

// 对照 xv6 user/usertests.c 的 subdir，iFAT 用 rmdir 删除目录。
static void test_subdir(void) {
    u32 flags = O_CREATE | O_EXCL | O_RDWR;
    ASSERT(sys_mkdir("dd") == 0);
    i32 fd = sys_open("dd/ff", flags);
    ASSERT(fd >= 0);
    ASSERT(sys_write(fd, "ff", 2) == 2);
    ASSERT(sys_close(fd) == 0);
    ASSERT(sys_rmdir("dd") == -E_NOT_EMPTY);

    ASSERT(sys_mkdir("/dd/dd") == 0);
    fd = sys_open("dd/dd/ff", flags);
    ASSERT(fd >= 0);
    ASSERT(sys_write(fd, "FF", 2) == 2);
    ASSERT(sys_close(fd) == 0);

    char buf[3];
    fd = sys_open("dd/dd/../ff", O_RDONLY);
    ASSERT(fd >= 0);
    ASSERT(sys_read(fd, buf, sizeof(buf)) == 2);
    ASSERT(buf[0] == 'f' && buf[1] == 'f');
    ASSERT(sys_close(fd) == 0);
    ASSERT(sys_link("dd/dd/ff", "dd/dd/ffff") == 0);
    ASSERT(sys_unlink("dd/dd/ff") == 0);
    ASSERT(sys_open("dd/dd/ff", O_RDONLY) == -E_NOENT);

    ASSERT(sys_chdir("dd") == 0);
    ASSERT(sys_chdir("dd/../../dd") == 0);
    ASSERT(sys_chdir("dd/../../../dd") == 0);
    char cwd[sizeof("disk:/dd")];
    ASSERT(sys_getcwd(cwd, sizeof(cwd)) == 0);
    ASSERT(strcmp(cwd, "disk:/dd") == 0);
    ASSERT(sys_chdir("./..") == 0);

    fd = sys_open("dd/dd/ffff", O_RDONLY);
    ASSERT(fd >= 0);
    ASSERT(sys_read(fd, buf, sizeof(buf)) == 2);
    ASSERT(buf[0] == 'F' && buf[1] == 'F');
    ASSERT(sys_close(fd) == 0);
    ASSERT(sys_open("dd/dd/ff", O_RDONLY) == -E_NOENT);

    ASSERT(sys_open("dd/ff/ff", flags) == -E_NOT_DIR);
    ASSERT(sys_open("dd/xx/ff", flags) == -E_NOENT);
    ASSERT(sys_open("dd", O_CREATE | O_EXCL) == -E_EXISTS);
    ASSERT(sys_open("dd", O_RDWR) == -E_IS_DIR);
    ASSERT(sys_open("dd", O_WRONLY) == -E_IS_DIR);
    ASSERT(sys_link("dd/ff/ff", "dd/dd/xx") == -E_NOT_DIR);
    ASSERT(sys_link("dd/xx/ff", "dd/dd/xx") == -E_NOENT);
    ASSERT(sys_link("dd/ff", "dd/dd/ffff") == -E_EXISTS);
    ASSERT(sys_mkdir("dd/ff/ff") == -E_NOT_DIR);
    ASSERT(sys_mkdir("dd/xx/ff") == -E_NOENT);
    ASSERT(sys_mkdir("dd/dd/ffff") == -E_EXISTS);
    ASSERT(sys_unlink("dd/xx/ff") == -E_NOENT);
    ASSERT(sys_unlink("dd/ff/ff") == -E_NOT_DIR);
    ASSERT(sys_chdir("dd/ff") == -E_NOT_DIR);
    ASSERT(sys_chdir("dd/xx") == -E_NOENT);

    ASSERT(sys_unlink("dd/dd/ffff") == 0);
    ASSERT(sys_unlink("dd/ff") == 0);
    ASSERT(sys_rmdir("dd") == -E_NOT_EMPTY);
    ASSERT(sys_rmdir("dd/dd") == 0);
    ASSERT(sys_rmdir("dd") == 0);
}

// 对照 xv6 user/usertests.c 的 rmdot，直接和经父目录访问都不能删除特殊项。
static void test_rmdot(void) {
    ASSERT(sys_mkdir("dots") == 0);
    ASSERT(sys_chdir("dots") == 0);
    ASSERT(sys_rmdir(".") == -E_INVAL);
    ASSERT(sys_rmdir("..") == -E_INVAL);
    ASSERT(sys_chdir("/") == 0);
    ASSERT(sys_rmdir("dots/.") == -E_INVAL);
    ASSERT(sys_rmdir("dots/..") == -E_INVAL);
    ASSERT(sys_rmdir("dots") == 0);
}

i32 main(void) {
    ASSERT(sys_chdir("/") == 0);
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

    test_subdir();
    test_rmdot();
    putstr("dirtest pass.\n");
    return 0;
}
