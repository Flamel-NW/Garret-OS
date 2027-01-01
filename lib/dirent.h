#ifndef __LIB_DIRENT_H__
#define __LIB_DIRENT_H__

#include "defs.h"
#include "unistd.h"

struct dirent {
    i64 offset;                         // index of the next directory entry
    char name[MAX_FILE_NAME_LEN + 1];   // null-terminated file name
};

#endif // __LIB_DIRENT_H__