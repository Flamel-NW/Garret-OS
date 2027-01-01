#include "stdio.h"

#include "errno.h"
#include "stdlib.h"
#include "string.h"
#include "syscall.h"
#include "unistd.h"


i32 write_all(i32 fd, const void* buf, u64 len) {
    const u8* src = buf;
    while (len) {
        u64 size = len < INT32_MAX ? len : INT32_MAX;
        i32 ret = sys_write(fd, src, size);
        if (ret <= 0)
            return ret < 0 ? ret : -E_UNSPECIFIED;
        src += ret;
        len -= ret;
    }
    return 0;
}

void putch(char c) {
    sys_write(FD_STDOUT, &c, sizeof(c));
}

void putstr(const char* str) {
    write_all(FD_STDOUT, str, strlen(str));
}

void puterr(const char* message) {
    write_all(FD_STDERR, message, strlen(message));
}

void write_error(const char* const parts[], i32 ret) {
    char code[16];
    const char* suffix[] = { ", error ", code, "\n", NULL };

    // 短诊断一次写完，避免多个进程的消息在管道中交错。长路径分段写，不截断。
    char buf[PIPE_BUF_SIZE];
    u64 used = 0;
    while (*parts || ret) {
        if (!*parts) {
            i32toa(ret, 10, code, sizeof(code));
            parts = suffix;
            ret = 0;
        }
        for (const char* s = *parts++; *s; s++) {
            if (used == sizeof(buf)) {
                if (write_all(FD_STDERR, buf, used))
                    return;
                used = 0;
            }
            buf[used++] = *s;
        }
    }
    if (used)
        write_all(FD_STDERR, buf, used);
}

i32 getch(void) {
    u8 c;
    return sys_read(FD_STDIN, &c, sizeof(c)) == 1 ? c : EOF;
}

char* getstr(char* str, u64 len) {
    if (!str || len < 2)
        return NULL;

    u64 i = 0;
    while (i < len - 1) {
        i32 c = getch();
        if (c == EOF) {
            if (!i)
                return NULL;
            break;
        }
        if (c == '\n' || c == '\r' || c == '\0')
            break;
        if (c == '\b') {
            if (i)
                i--;
            continue;
        }
        str[i++] = (char) c;
    }
    str[i] = '\0';
    return str;
}

void put_u64(u64 value, u8 base) {
    char buf[128];
    if (u64toa(value, base, buf, 128))
        putstr(buf);
    else
        puterr("u64toa error\n");
}

void put_i64(i64 value, u8 base) {
    char buf[128];
    if (i64toa(value, base, buf, 128))
        putstr(buf);
    else
        puterr("i64toa error\n");
}
