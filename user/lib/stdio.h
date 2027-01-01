#ifndef __USER_LIB_USER_STDIO_H__
#define __USER_LIB_USER_STDIO_H__

#include "defs.h"

#define EOF     (-1)

void putch(char c);
void putstr(const char* str);

// 返回一个无符号字节，文件结束或读取失败时返回 EOF。
i32 getch(void);
// len 包含结尾的 '\0'，缓冲区满时剩余输入留给下次读取。
char* getstr(char* str, u64 len);

void put_u64(u64 value, u8 base);
void put_i64(i64 value, u8 base);

#endif // __USER_LIB_USER_STDIO_H__
