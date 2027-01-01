#include "stdio.h"
#include "string.h"
#include "unistd.h"

i32 main(i32 argc, char* argv[]) {
    bool newline = argc < 2 || strcmp(argv[1], "-n");
    i32 first = newline ? 1 : 2;
    for (i32 i = first; i < argc; i++) {
        i32 ret = 0;
        if (i != first)
            ret = write_all(FD_STDOUT, " ", 1);
        if (!ret)
            ret = write_all(FD_STDOUT, argv[i], strlen(argv[i]));
        if (ret)
            return ret;
    }
    return newline ? write_all(FD_STDOUT, "\n", 1) : 0;
}
