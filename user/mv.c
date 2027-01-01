#include "errno.h"
#include "file.h"
#include "stat.h"
#include "stdio.h"
#include "string.h"
#include "syscall.h"
#include "unistd.h"

// 带末尾斜杠的源必须是目录。去掉斜杠后检查末级本身，不能误移指向目录的链接。
static i32 check_source(char* path) {
    u64 len = strlen(path);
    if (!len || path[len - 1] != '/')
        return len ? 0 : -E_INVAL;
    while (len && path[len - 1] == '/')
        len--;
    if (!len)
        return -E_INVAL;
    path[len] = '\0';

    i32 fd = sys_open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0)
        return fd;
    struct stat stat;
    i32 ret = sys_fstat(fd, &stat);
    i32 close_ret = sys_close(fd);
    if (ret || close_ret)
        return ret ? ret : close_ret;
    return (stat.st_mode & S_IFMT) == S_IFDIR ? 0 : -E_NOT_DIR;
}

i32 main(i32 argc, char* argv[]) {
    i32 first = get_options(argc, argv, "", NULL);
    if (first < 0 || argc - first < 2) {
        putstr("usage: mv [--] source ... target\n");
        return -E_INVAL;
    }

    char path[MAX_FILE_PATH_LEN + 1];
    i32 result = 0;
    for (i32 i = first; i < argc - 1; i++) {
        i32 ret = check_source(argv[i]);
        if (ret) {
            result = report_file_error("mv: cannot move ", argv[i], ret);
            continue;
        }
        ret = get_target_path(argv[i], argv[argc - 1], argc - first > 2, path);
        if (ret)
            return report_file_error("mv: cannot access ", argv[argc - 1], ret);
        ret = sys_rename(argv[i], path);
        if (ret)
            result = report_file_error("mv: cannot move ", argv[i], ret);
    }
    return result;
}
