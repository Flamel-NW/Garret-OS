#ifndef __LIB_UNISTD_H__
#define __LIB_UNISTD_H__

#include "defs.h"

// syscall number
#define SYS_EXIT            1
#define SYS_FORK            2
#define SYS_WAIT            3
#define SYS_EXEC            4
#define SYS_CLONE           5
#define SYS_YIELD           10
#define SYS_SLEEP           11
#define SYS_KILL            12
#define SYS_GETTIME         17
#define SYS_GETPID          18
#define SYS_BRK             19
#define SYS_MMAP            20
#define SYS_MUNMAP          21
#define SYS_SHMEM           22

#define SYS_SET_PRIORITY    31

#define SYS_OPEN            100
#define SYS_CLOSE           101
#define SYS_READ            102
#define SYS_WRITE           103
#define SYS_SEEK            104
#define SYS_FSTAT           110
#define SYS_FSYNC           111
#define SYS_FTRUNCATE       112
#define SYS_SET_APPEND      113
#define SYS_CHDIR           120
#define SYS_GETCWD          121
#define SYS_UNLINK          122
#define SYS_LINK            123
#define SYS_SYMLINK         124
#define SYS_READLINK        125
#define SYS_MKDIR           126
#define SYS_RMDIR           127
#define SYS_GET_DIR_ENTRY   128
#define SYS_RENAME          129
#define SYS_DUP             130
#define SYS_PIPE            131
#define SYS_UNLINK_IF_SAME  132

/* SYS_FORK flags */
#define CLONE_VM            0x00000001  // set if VM shared between processes
#define CLONE_THREAD        0x00000002  // thread group
#define CLONE_FS            0x00000004  // share the working directory and file descriptor table

/* VFS open flags */
#define O_RDONLY            0           // read only
#define O_WRONLY            1           // write only
#define O_RDWR              2           // read and write
#define O_ACCMODE           3           // access mode mask

#define O_CREATE            0x00000004  // create file if it does not exist
#define O_EXCL              0x00000008  // fail if O_CREATE and file exists
#define O_TRUNC             0x00000010  // truncate file upon open
#define O_APPEND            0x00000020  // append on each write
#define O_NOFOLLOW          0x00000040  // open the final symlink itself for reading

#define FD_STDIN            0           // standard input
#define FD_STDOUT           1           // standard output
#define FD_STDERR           2           // standard error
#define FD_AUTO             INT32_MIN   // use the first free fd
#define PIPE_BUF_SIZE       512         // maximum atomic pipe write in bytes

/* VFS seek modes */
#define SEEK_SET            0           // relative to the beginning of the file
#define SEEK_CUR            1           // relative to the current offset
#define SEEK_END            2           // relative to the end of the file

#define MAX_DEV_NAME_LEN    31
#define MAX_FILE_NAME_LEN   255
#define MAX_FILE_PATH_LEN   4095
#define MAX_SYMLINK_DEPTH   10

/* SYS_EXEC limits */
#define MAX_EXEC_ARG_COUNT  32          // includes argv[0], excludes the trailing NULL
#define MAX_EXEC_ARG_LEN    4095        // bytes per argument, excluding '\0'

#endif // __LIB_UNISTD_H__
