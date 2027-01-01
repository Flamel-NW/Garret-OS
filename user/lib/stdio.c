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
        putstr("u64toa error\n");
}

void put_i64(i64 value, u8 base) {
    char buf[128];
    if (i64toa(value, base, buf, 128))
        putstr(buf);
    else
        putstr("i64toa error\n");
}
