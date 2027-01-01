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
    bool need_dir = len && path[len - 1] == '/';
    while (len && path[len - 1] == '/')
        len--;
    if (!len)
        return -E_INVAL;
    path[len] = '\0';

    i32 fd = sys_open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0)
        return fd;
    if (!need_dir)
        return sys_close(fd);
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

    i32 count = argc - first - 1;
    const char* target = argv[argc - 1];
    i32 is_dir = check_target_dir(target, count > 1);
    if (is_dir < 0) {
        // 单源改名可替换末级链接本身。readlink 不展开末级，仍检查父目录和末尾斜杠。
        char c;
        bool path_error = is_dir == -E_LOOP || is_dir == -E_NOT_DIR ||
                          is_dir == -E_NO_DEV || is_dir == -E_TOO_BIG;
        if (count > 1 || !path_error || sys_readlink(target, &c, 1) != 1)
            return report_file_error("mv: cannot access ", target, is_dir);
        is_dir = 0;
    }

    // 先校验并去掉目录源末尾的斜杠，避免 a/x/ 和 b/x 绕过查重。
    i32 result = 0;
    for (i32 i = first; i < argc - 1; i++) {
        i32 ret = check_source(argv[i]);
        if (ret) {
            result = report_file_error("mv: cannot move ", argv[i], ret);
            argv[i] = NULL;
        }
    }
    const char* duplicate = find_duplicate_name(argv + first, count);
    if (duplicate)
        return report_file_error("mv: duplicate target ", duplicate, -E_EXISTS);

    char path[MAX_FILE_PATH_LEN + 1];
    for (i32 i = first; i < argc - 1; i++) {
        if (!argv[i])
            continue;
        i32 ret = get_target_path(argv[i], target, is_dir, path);
        if (!ret)
            ret = sys_rename(argv[i], path);
        if (ret)
            result = report_file_error("mv: cannot move ", argv[i], ret);
    }
    return result;
}
