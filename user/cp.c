#include "errno.h"
#include "file.h"
#include "stat.h"
#include "stdio.h"
#include "syscall.h"
#include "unistd.h"

struct source_file {
    i32 fd;
    struct stat stat;
};

static i32 open_source(const char* path, struct source_file* src) {
    src->fd = sys_open(path, O_RDONLY);
    if (src->fd < 0)
        return src->fd;
    i32 ret = sys_fstat(src->fd, &src->stat);
    if (!ret && (src->stat.st_mode & S_IFMT) != S_IFREG)
        ret = (src->stat.st_mode & S_IFMT) == S_IFDIR ? -E_IS_DIR : -E_INVAL;
    if (ret)
        sys_close(src->fd);
    return ret;
}

static i32 copy_file(const struct source_file* src, const char* target) {
    // 用独占创建区分新旧目标，失败时只能清理本次创建的文件。
    i32 fd = sys_open(target, O_WRONLY | O_CREATE | O_EXCL);
    bool created = fd >= 0;
    if (fd == -E_EXISTS)
        fd = sys_open(target, O_WRONLY);
    if (fd < 0)
        return fd;

    // 不同路径可能经软链接或硬链接指向源文件。只调整已核对过的描述符。
    struct stat dst;
    i32 ret = sys_fstat(fd, &dst);
    if (!ret && ((dst.st_mode & S_IFMT) != S_IFREG || src->stat.st_ino == dst.st_ino))
        ret = -E_INVAL;
    // 写入前一次申请所需块。扩展失败时 iFAT 归还新增块，原长度和内容仍有效。
    if (!ret && src->stat.st_size != dst.st_size)
        ret = sys_ftruncate(fd, src->stat.st_size);

    char buf[4096];
    u64 remaining = src->stat.st_size;
    while (!ret && remaining) {
        i32 len = sys_read(src->fd, buf, remaining < sizeof(buf) ? remaining : sizeof(buf));
        if (len <= 0) {
            // 源在复制期间缩短，目标不能保留预分配区域或旧文件的尾部。
            ret = len < 0 ? len : sys_ftruncate(fd, src->stat.st_size - remaining);
            break;
        }
        ret = write_all(fd, buf, len);
        remaining -= len;
    }
    if (ret && created) {
        i32 error = sys_unlink_if_same(target, fd);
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

    i32 count = argc - first - 1;
    const char* target = argv[argc - 1];
    i32 is_dir = check_target_dir(target, count > 1);
    if (is_dir < 0)
        return report_file_error("cp: cannot access ", target, is_dir);
    // 只让可复制的源参与查重，保留已检查的描述符，避免再次解析源路径。
    struct source_file sources[count];
    i32 result = 0;
    for (i32 i = first; i < argc - 1; i++) {
        i32 ret = open_source(argv[i], &sources[i - first]);
        if (ret) {
            result = report_file_error("cp: cannot open ", argv[i], ret);
            argv[i] = NULL;
        }
    }
    const char* duplicate = find_duplicate_name(argv + first, count);
    char path[MAX_FILE_PATH_LEN + 1];
    for (i32 i = first; i < argc - 1; i++) {
        if (!argv[i])
            continue;
        struct source_file* src = &sources[i - first];
        if (!duplicate) {
            i32 ret = get_target_path(argv[i], target, is_dir, path);
            if (ret)
                result = report_file_error("cp: invalid source ", argv[i], ret);
            else if ((ret = copy_file(src, path)) != 0)
                result = report_file_error("cp: cannot copy to ", path, ret);
        }
        i32 ret = sys_close(src->fd);
        if (ret)
            result = report_file_error("cp: cannot close ", argv[i], ret);
    }
    if (duplicate)
        return report_file_error("cp: duplicate target ", duplicate, -E_EXISTS);
    return result;
}
