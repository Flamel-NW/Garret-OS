#include "errno.h"
#include "file.h"
#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "unistd.h"

#define GREP_IGNORE_CASE    0
#define GREP_NUMBER         1
#define GREP_INVERT         2
#define GREP_FIXED          3
#define GREP_LINE_SIZE      (64 * 1024)

struct grep_options {
    bool flags[4];
    const char* pattern;
    bool multiple;
};

static char g_line[GREP_LINE_SIZE + 1];

static char lower_case(char c) {
    return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

// 沿用 xv6 grep 的 ^ . * $。按模式逐项更新可能的结束位置，避免多组 * 递归回溯。
static bool match_line(const struct grep_options* options, u64 len) {
    static bool match[GREP_LINE_SIZE + 1];
    const char* pattern = options->pattern;
    bool fixed = options->flags[GREP_FIXED];
    bool ignore_case = options->flags[GREP_IGNORE_CASE];
    bool anchored = !fixed && *pattern == '^';
    if (anchored)
        pattern++;
    match[0] = true;
    memset(match + 1, !anchored, len);

    while (*pattern) {
        char c = *pattern++;
        if (!fixed && c == '$' && !*pattern)
            return match[len];
        bool any = !fixed && c == '.';
        if (!fixed && c == '\\' && *pattern)
            c = *pattern++;
        bool repeat = !fixed && *pattern == '*';
        if (repeat)
            pattern++;
        if (ignore_case)
            c = lower_case(c);

        // 普通字符从上一轮的左邻位置转移。* 还允许零次，或从本轮左邻继续重复。
        bool prev = match[0];
        match[0] = repeat && prev;
        for (u64 i = 1; i <= len; i++) {
            char ch = g_line[i - 1];
            bool equal = any || c == (ignore_case ? lower_case(ch) : ch);
            bool old = match[i];
            match[i] = repeat ? old || (match[i - 1] && equal) : prev && equal;
            prev = old;
        }
    }
    for (u64 i = 0; i <= len; i++) {
        if (match[i])
            return true;
    }
    return false;
}

static i32 print_line(const struct grep_options* options, const char* path, u64 number, u64 len) {
    if (options->multiple) {
        i32 ret = write_all(FD_STDOUT, path, strlen(path));
        if (!ret)
            ret = write_all(FD_STDOUT, ":", 1);
        if (ret)
            return ret;
    }
    if (options->flags[GREP_NUMBER]) {
        char buf[21];
        u64toa(number, 10, buf, sizeof(buf));
        u64 size = strlen(buf);
        buf[size++] = ':';
        i32 ret = write_all(FD_STDOUT, buf, size);
        if (ret)
            return ret;
    }
    g_line[len++] = '\n';
    return write_all(FD_STDOUT, g_line, len);
}

static i32 grep_file(const struct grep_options* options, const char* path, bool* found) {
    struct input_file file;
    i32 ret = open_input(&file, path);
    if (ret)
        return report_file_error("grep: cannot open ", path, ret);

    char buf[4096];
    u64 len = 0;
    u64 number = 0;
    while (true) {
        i32 size = read_input(&file, buf, sizeof(buf));
        if (size < 0) {
            ret = report_file_error("grep: cannot read ", path, size);
            break;
        }
        // 仅当最后一行还有数据时补上换行，不为以换行结尾的文件多算一行。
        bool eof = !size;
        if (eof && len) {
            buf[0] = '\n';
            size = 1;
        } else if (eof)
            break;

        for (i32 i = 0; i < size; i++) {
            if (buf[i] != '\n') {
                if (len == GREP_LINE_SIZE) {
                    ret = report_file_error("grep: line too long in ", path, -E_TOO_BIG);
                    break;
                }
                g_line[len++] = buf[i];
                continue;
            }
            number++;
            if (match_line(options, len) != options->flags[GREP_INVERT]) {
                *found = true;
                ret = print_line(options, path, number, len);
                if (ret)
                    break;
            }
            len = 0;
        }
        if (ret || eof)
            break;
    }
    i32 close_ret = close_input(&file);
    return ret ? ret : close_ret;
}

i32 main(i32 argc, char* argv[]) {
    struct grep_options options = { 0 };
    i32 first = get_options(argc, argv, "invF", options.flags);
    if (first < 0 || first >= argc) {
        putstr("usage: grep [-invF] [--] pattern [file ...]\n");
        return -E_INVAL;
    }
    options.pattern = argv[first++];
    options.multiple = argc - first > 1;
    bool found = false;
    i32 result = 0;
    i32 count = first < argc ? argc - first : 1;
    for (i32 i = 0; i < count; i++) {
        const char* path = first < argc ? argv[first + i] : "-";
        i32 ret = grep_file(&options, path, &found);
        if (ret == -E_PIPE || ret == -E_NO_SPACE)
            return ret;
        if (ret)
            result = ret;
    }
    return result ? result : !found;
}
