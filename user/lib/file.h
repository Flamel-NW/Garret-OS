#ifndef __USER_LIB_FILE_H__
#define __USER_LIB_FILE_H__

#include "defs.h"

struct input_file {
    i32 fd;
    u32 type;
    u64 remaining;
};

// 识别可合并的无参数选项，按 options 中的位置设置 flags，返回首个操作数的下标。
i32 get_options(i32 argc, char* argv[], const char* options, bool* flags);
// 目标为目录返回 1，直接使用目标名返回 0，失败返回负错误码。
i32 check_target_dir(const char* target, bool require_dir);
const char* find_duplicate_name(char* sources[], i32 count);
// path 至少有 MAX_FILE_PATH_LEN + 1 字节。
i32 get_target_path(const char* source, const char* target, bool is_dir, char* path);

// "-" 表示借用标准输入，其余路径由 close_input 释放。
i32 open_input(struct input_file* file, const char* path);
i32 read_input(struct input_file* file, char* buf, u64 len);
i32 close_input(struct input_file* file);
i32 write_output(const char* command, const void* buf, u64 len);
void puterr(const char* message);
// parts 以 NULL 结束，ret 非零时在末尾补上错误码和换行。
void write_error(const char* const parts[], i32 ret);
i32 report_file_error(const char* message, const char* path, i32 ret);

#endif // __USER_LIB_FILE_H__
