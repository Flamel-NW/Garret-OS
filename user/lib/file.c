#include "file.h"

#include "errno.h"
#include "stat.h"
#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "syscall.h"
#include "unistd.h"

#define ASCII_ETX   0x03    // Ctrl+C
#define ASCII_EOT   0x04    // Ctrl+D


i32 get_options(i32 argc, char* argv[], const char* options, bool* flags) {
    i32 first = 1;
    while (first < argc && argv[first][0] == '-' && argv[first][1]) {
        const char* arg = argv[first++];
        if (!strcmp(arg, "--"))
            break;
        for (const char* p = arg + 1; *p; p++) {
            const char* option = strchr(options, *p);
            if (!option)
                return -E_INVAL;
            flags[option - options] = true;
        }
    }
    return first;
}

i32 get_target_path(const char* source, const char* target, bool require_dir, char* path) {
    i32 fd = sys_open(target, O_RDONLY);
    bool is_dir = false;
    if (fd >= 0) {
        struct stat stat;
        i32 ret = sys_fstat(fd, &stat);
        i32 close_ret = sys_close(fd);
        if (ret || close_ret)
            return ret ? ret : close_ret;
        is_dir = (stat.st_mode & S_IFMT) == S_IFDIR;
    } else if (require_dir || fd != -E_NOENT)
        return fd;

    if (require_dir && !is_dir)
        return -E_NOT_DIR;
    u64 len = strlen(target);
    if (!len || !*source)
        return -E_INVAL;
    if (len > MAX_FILE_PATH_LEN)
        return -E_TOO_BIG;
    strcpy(path, target);
    if (!is_dir)
        return 0;

    // 同时支持 disk:name、disk:/name 和普通相对路径。
    const char* name = source;
    for (const char* p = source; *p; p++) {
        if (*p == '/' || *p == ':')
            name = p + 1;
    }
    if (!*name)
        return -E_INVAL;
    if (path[len - 1] != '/' && path[len - 1] != ':')
        path[len++] = '/';
    if (len + strlen(name) > MAX_FILE_PATH_LEN)
        return -E_TOO_BIG;
    strcpy(path + len, name);
    return 0;
}

i32 open_input(struct input_file* file, const char* path) {
    i32 fd = !strcmp(path, "-") ? FD_STDIN : sys_open(path, O_RDONLY);
    if (fd < 0)
        return fd;

    struct stat stat;
    i32 ret = sys_fstat(fd, &stat);
    if (!ret && (stat.st_mode & S_IFMT) == S_IFDIR)
        ret = -E_IS_DIR;
    if (ret) {
        if (fd != FD_STDIN)
            sys_close(fd);
        return ret;
    }

    file->fd = fd;
    file->type = stat.st_mode & S_IFMT;
    // 普通文件只读打开时已有的内容，避免 cat file >> file 不断读到自己的输出。
    file->remaining = stat.st_size;
    return 0;
}

i32 read_input(struct input_file* file, char* buf, u64 len) {
    if (file->type == S_IFCHR && len) {
        // 终端驱动会等到读满请求。逐字节读，控制键只在终端上生效。
        i32 ret = sys_read(file->fd, buf, 1);
        if (ret <= 0)
            return ret;
        if (*buf == ASCII_ETX || *buf == ASCII_EOT)
            return 0;
        if (*buf == '\r')
            *buf = '\n';
        return 1;
    }
    if (file->type == S_IFREG && file->remaining < len)
        len = file->remaining;
    i32 ret = sys_read(file->fd, buf, len);
    if (file->type == S_IFREG && ret > 0)
        file->remaining -= ret;
    return ret;
}

i32 close_input(struct input_file* file) {
    return file->fd == FD_STDIN ? 0 : sys_close(file->fd);
}

i32 write_output(const char* command, const void* buf, u64 len) {
    i32 ret = write_all(FD_STDOUT, buf, len);
    // 下游可在读完所需数据后提前退出，断管只返回错误码。
    if (ret && ret != -E_PIPE)
        report_file_error(command, ": cannot write stdout", ret);
    return ret;
}

// exec 只保留标准输入和输出。诊断直接写终端，避免混入管道或重定向文件。
i32 report_file_error(const char* message, const char* path, i32 ret) {
    i32 fd = sys_open("stdout:", O_WRONLY);
    if (fd >= 0) {
        char code[16];
        i32toa(ret, 10, code, sizeof(code));
        const char* parts[] = { message, path, ", error ", code, "\n" };
        for (u64 i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
            if (write_all(fd, parts[i], strlen(parts[i])))
                break;
        }
        sys_close(fd);
    }
    return ret;
}
