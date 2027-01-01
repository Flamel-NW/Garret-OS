#ifndef __LIB_STAT_H__
#define __LIB_STAT_H__

#include "defs.h"

#define S_IFMT      070000      // file type mask
#define S_IFREG     010000      // regular file
#define S_IFDIR     020000      // directory
#define S_IFLNK     030000      // symbolic link
#define S_IFCHR     040000      // character device
#define S_IFBLK     050000      // block device
#define S_IFIFO     060000      // FIFO or pipe

struct stat {
    u32 st_mode;        // file type and permissions
    u32 st_ino;         // iFAT inode number, 0 for devices and pipes
    u64 st_nlinks;      // number of hard links
    u64 st_blocks;      // number of blocks
    u64 st_size;        // size in bytes
};

#endif // __LIB_STAT_H__
