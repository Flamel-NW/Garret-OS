#include "errno.h"
#include "file.h"
#include "stdio.h"
#include "unistd.h"

i32 main(i32 argc, char* argv[]) {
    i32 first = get_options(argc, argv, "", NULL);
    if (first < 0) {
        putstr("usage: cat [--] [file ...]\n");
        return -E_INVAL;
    }
    i32 result = 0;
    i32 count = first < argc ? argc - first : 1;
    for (i32 i = 0; i < count; i++) {
        const char* path = first < argc ? argv[first + i] : "-";
        struct input_file file;
        i32 ret = open_input(&file, path);
        if (ret) {
            result = report_file_error("cat: cannot open ", path, ret);
            continue;
        }

        char buf[4096];
        while ((ret = read_input(&file, buf, sizeof(buf))) > 0) {
            i32 error = write_all(FD_STDOUT, buf, ret);
            if (error) {
                close_input(&file);
                return error;
            }
        }
        i32 close_ret = close_input(&file);
        if (ret || close_ret)
            result = report_file_error("cat: cannot read ", path, ret ? ret : close_ret);
    }
    return result;
}
