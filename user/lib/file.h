#ifndef __USER_LIB_FILE_H__
#define __USER_LIB_FILE_H__

#include "defs.h"

struct input_file {
    i32 fd;
    u32 type;
    u64 remaining;
};

// "-" 表示借用标准输入，其余路径由 close_input 释放。
i32 open_input(struct input_file* file, const char* path);
i32 read_input(struct input_file* file, char* buf, u64 len);
i32 close_input(struct input_file* file);
i32 report_file_error(const char* message, const char* path, i32 ret);

#endif // __USER_LIB_FILE_H__
