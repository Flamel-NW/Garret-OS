#include "errno.h"
#include "file.h"
#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "unistd.h"

#define WC_LINES    0
#define WC_WORDS    1
#define WC_BYTES    2
#define WC_FIELDS   3

static i32 count_file(const char* path, u64* counts) {
    struct input_file file;
    i32 ret = open_input(&file, path);
    if (ret)
        return ret;

    // 单词可能跨越文件块或多次管道读取，只在进入非空白区域时计数。
    bool in_word = false;
    char buf[4096];
    while ((ret = read_input(&file, buf, sizeof(buf))) > 0) {
        counts[WC_BYTES] += ret;
        for (i32 i = 0; i < ret; i++) {
            char c = buf[i];
            if (c == '\n')
                counts[WC_LINES]++;
            if (c == ' ' || (c >= '\t' && c <= '\r'))
                in_word = false;
            else if (!in_word) {
                counts[WC_WORDS]++;
                in_word = true;
            }
        }
    }
    i32 close_ret = close_input(&file);
    return ret ? ret : close_ret;
}

static i32 print_counts(const bool* fields, const u64* counts, const char* name) {
    // 每个 u64 最多 20 位，字段间以一个空格分隔。
    char line[WC_FIELDS * 21 + MAX_FILE_PATH_LEN + 1];
    char* p = line;
    for (i32 i = 0; i < WC_FIELDS; i++) {
        if (!fields[i])
            continue;
        if (p != line)
            *p++ = ' ';
        u64toa(counts[i], 10, p, 21);
        p += strlen(p);
    }
    if (name) {
        *p++ = ' ';
        u64 len = strlen(name);
        memcpy(p, name, len);
        p += len;
    }
    *p++ = '\n';
    return write_all(FD_STDOUT, line, p - line);
}

i32 main(i32 argc, char* argv[]) {
    bool fields[WC_FIELDS] = { 0 };
    i32 first = get_options(argc, argv, "lwc", fields);
    if (first < 0) {
        putstr("usage: wc [-lwc] [--] [file ...]\n");
        return first;
    }
    if (!fields[WC_LINES] && !fields[WC_WORDS] && !fields[WC_BYTES])
        fields[WC_LINES] = fields[WC_WORDS] = fields[WC_BYTES] = true;

    u64 total[WC_FIELDS] = { 0 };
    i32 result = 0;
    i32 count = first < argc ? argc - first : 1;
    for (i32 i = 0; i < count; i++) {
        const char* path = first < argc ? argv[first + i] : "-";
        u64 counts[WC_FIELDS] = { 0 };
        i32 ret = count_file(path, counts);
        if (ret) {
            result = report_file_error("wc: cannot read ", path, ret);
            continue;
        }
        for (i32 j = 0; j < WC_FIELDS; j++)
            total[j] += counts[j];
        ret = print_counts(fields, counts, first < argc ? path : NULL);
        if (ret)
            return ret;
    }
    if (argc - first > 1) {
        i32 ret = print_counts(fields, total, "total");
        if (ret)
            return ret;
    }
    return result;
}
