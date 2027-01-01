#include "errno.h"
#include "file.h"
#include "stat.h"
#include "stdio.h"
#include "syscall.h"
#include "unistd.h"

static i32 copy_file(i32 src_fd, const char* target) {
    struct stat src;
    i32 ret = sys_fstat(src_fd, &src);
    if (ret)
        return ret;
    if ((src.st_mode & S_IFMT) != S_IFREG)
        return (src.st_mode & S_IFMT) == S_IFDIR ? -E_IS_DIR : -E_INVAL;

    // 用独占创建区分新旧目标，失败时只能清理本次创建的文件。
    i32 fd = sys_open(target, O_WRONLY | O_CREATE | O_EXCL);
    bool created = fd >= 0;
    if (fd == -E_EXISTS)
        fd = sys_open(target, O_WRONLY);
    if (fd < 0)
        return fd;

    // 不同路径可能经软链接或硬链接指向源文件。只调整已核对过的描述符。
    struct stat dst;
    ret = sys_fstat(fd, &dst);
    if (!ret && ((dst.st_mode & S_IFMT) != S_IFREG || src.st_ino == dst.st_ino))
        ret = -E_INVAL;
    // 写入前一次申请所需块。扩展失败时 iFAT 归还新增块，原长度和内容仍有效。
    if (!ret && src.st_size != dst.st_size)
        ret = sys_ftruncate(fd, src.st_size);

    char buf[4096];
    u64 remaining = src.st_size;
    while (!ret && remaining) {
        i32 len = sys_read(src_fd, buf, remaining < sizeof(buf) ? remaining : sizeof(buf));
        if (len <= 0) {
            // 源在复制期间缩短，目标不能保留预分配区域或旧文件的尾部。
            ret = len < 0 ? len : sys_ftruncate(fd, src.st_size - remaining);
            break;
        }
        ret = write_all(fd, buf, len);
        remaining -= len;
    }
    if (ret && created) {
        i32 error = sys_unlink(target);
        if (error && error != -E_NOENT)
            report_file_error("cp: cannot remove ", target, error);
    }
    i32 close_ret = sys_close(fd);
    return ret ? ret : close_ret;
}

i32 main(i32 argc, char* argv[]) {
    i32 first = get_options(argc, argv, "", NULL);
    if (first < 0 || argc - first < 2) {
        putstr("usage: cp [--] source ... target\n");
        return -E_INVAL;
    }

    char path[MAX_FILE_PATH_LEN + 1];
    i32 result = 0;
    for (i32 i = first; i < argc - 1; i++) {
        i32 ret = get_target_path(argv[i], argv[argc - 1], argc - first > 2, path);
        if (ret)
            return report_file_error("cp: cannot access ", argv[argc - 1], ret);
        i32 fd = sys_open(argv[i], O_RDONLY);
        if (fd < 0) {
            result = report_file_error("cp: cannot open ", argv[i], fd);
            continue;
        }
        ret = copy_file(fd, path);
        i32 close_ret = sys_close(fd);
        if (ret || close_ret)
            result = report_file_error("cp: cannot copy to ", path, ret ? ret : close_ret);
    }
    return result;
}
