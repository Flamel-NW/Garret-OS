#include "dirent.h"
#include "errno.h"
#include "stat.h"
#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "syscall.h"
#include "unistd.h"

#define LS_U64_DIGITS   20  // u64 的最大十进制位数

struct ls_options {
    bool all;
    bool long_format;
    bool multiple;
};

// 一行最多包含三个带分隔符的数字字段、完整路径和软链接目标。
static char g_line[2 * MAX_FILE_PATH_LEN + 3 * (LS_U64_DIGITS + 1) + sizeof("l  -> \n")];

static char file_type(u32 mode) {
    switch (mode & S_IFMT) {
        case S_IFREG: return 'r';
        case S_IFDIR: return 'd';
        case S_IFLNK: return 'l';
        case S_IFCHR: return 'c';
        case S_IFBLK: return 'b';
        case S_IFIFO: return 'p';
        default: return '?';
    }
}

static i32 report_error(const char* path, i32 ret) {
    putstr("ls: cannot access "); putstr(path);
    putstr(", error "); put_i64(ret, 10); putch('\n');
    return ret;
}

// 保留末级软链接，悬空链接和循环链接也能列出。路径末尾的斜杠由 VFS 处理。
static i32 open_path(const char* path, struct stat* stat) {
    i32 fd = sys_open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0)
        return report_error(path, fd);
    i32 ret = sys_fstat(fd, stat);
    if (ret) {
        sys_close(fd);
        return report_error(path, ret);
    }
    return fd;
}

// 尽量整行写入管道或重定向文件，短写时从剩余部分继续。
static i32 write_line(char* end) {
    *end++ = '\n';
    char* start = g_line;
    while (start < end) {
        i32 ret = sys_write(FD_STDOUT, start, end - start);
        if (ret <= 0)
            return ret < 0 ? ret : -E_UNSPECIFIED;
        start += ret;
    }
    return 0;
}

static char* append_number(char* p, u64 value, u32 width) {
    char buf[LS_U64_DIGITS + 1];
    u64toa(value, 10, buf, sizeof(buf));
    u64 len = strlen(buf);
    *p++ = ' ';
    if (len < width) {
        memset(p, ' ', width - len);
        p += width - len;
    }
    memcpy(p, buf, len);
    return p + len;
}

static i32 print_entry(const char* name, i32 fd, const struct stat* stat) {
    char* p = g_line;
    if (stat) {
        *p++ = file_type(stat->st_mode);
        // 按默认镜像的 inode 数、块数和字节数留出列宽，更大的值完整输出。
        p = append_number(p, stat->st_nlinks, 3);
        p = append_number(p, stat->st_blocks, 4);
        p = append_number(p, stat->st_size, 8);
        *p++ = ' ';
    }

    u64 len = strlen(name);
    memcpy(p, name, len);
    p += len;
    if (stat && (stat->st_mode & S_IFMT) == S_IFLNK) {
        // 从同一个描述符读取目标，避免再次查找时同名目录项已被替换。
        const char arrow[] = " -> ";
        memcpy(p, arrow, sizeof(arrow) - 1);
        p += sizeof(arrow) - 1;
        i32 ret = sys_read(fd, p, MAX_FILE_PATH_LEN);
        if (ret < 0 || (u64) ret != stat->st_size)
            return report_error(name, ret < 0 ? ret : -E_UNSPECIFIED);
        p += ret;
    }
    return write_line(p);
}

static i32 list_dir(i32 fd, const char* path, const struct ls_options* options) {
    static char child[MAX_FILE_PATH_LEN + 1];
    u64 len = strlen(path);
    if (options->multiple) {
        memcpy(g_line, path, len);
        g_line[len] = ':';
        i32 ret = write_line(g_line + len + 1);
        if (ret)
            return ret;
    }
    if (options->long_format) {
        memcpy(child, path, len);
        if (path[len - 1] != '/' && path[len - 1] != ':')
            child[len++] = '/';
    }

    struct dirent entry = { 0 };
    i32 result = 0;
    i32 ret;
    while ((ret = sys_get_dir_entry(fd, &entry)) == 0) {
        if (!options->all && entry.name[0] == '.')
            continue;

        if (!options->long_format) {
            ret = print_entry(entry.name, -1, NULL);
        } else {
            if (len + strlen(entry.name) > MAX_FILE_PATH_LEN) {
                result = report_error(entry.name, -E_TOO_BIG);
                continue;
            }
            strcpy(child + len, entry.name);
            struct stat stat;
            i32 child_fd = open_path(child, &stat);
            if (child_fd < 0) {
                result = child_fd;
                continue;
            }
            ret = print_entry(entry.name, child_fd, &stat);
            sys_close(child_fd);
        }
        if (ret)
            return ret;
    }
    return ret == -E_NOENT ? result : report_error(path, ret);
}

static i32 list_path(const char* path, const struct ls_options* options) {
    struct stat stat;
    i32 fd = open_path(path, &stat);
    if (fd < 0)
        return fd;

    i32 ret;
    if ((stat.st_mode & S_IFMT) == S_IFDIR)
        ret = list_dir(fd, path, options);
    else
        ret = print_entry(path, fd, options->long_format ? &stat : NULL);
    sys_close(fd);
    return ret;
}

i32 main(i32 argc, char* argv[]) {
    struct ls_options options = { 0 };
    i32 first = 1;
    while (first < argc && argv[first][0] == '-' && argv[first][1]) {
        const char* arg = argv[first++];
        if (!strcmp(arg, "--"))
            break;
        for (const char* p = arg + 1; *p; p++) {
            if (*p == 'a')
                options.all = true;
            else if (*p == 'l')
                options.long_format = true;
            else {
                putstr("usage: ls [-al] [--] [path ...]\n");
                return -E_INVAL;
            }
        }
    }

    if (first >= argc)
        return list_path(".", &options);

    options.multiple = argc - first > 1;
    i32 result = 0;
    for (i32 i = first; i < argc; i++) {
        i32 ret = list_path(argv[i], &options);
        if (ret)
            result = ret;
    }
    return result;
}
