#include "syscall.h"

i32 main(i32 argc, char* argv[]);

void user_main(i32 argc, char* argv[]) {
    i32 ret = main(argc, argv);
    sys_exit(ret);
}

