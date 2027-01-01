#include "errno.h"
#include "file.h"
#include "stat.h"
#include "stdio.h"
#include "string.h"
#include "syscall.h"
#include "unistd.h"

#define SH_BUF_SIZE     4096
#define SH_WHITESPACE   " \t\r\n"
#define SH_SYMBOLS      "<|>&;"
#define TOKEN_WORD      'w'
#define TOKEN_APPEND    '+'
#define TOKEN_DUP       '='
#define ASCII_ETX       0x03    // Ctrl+C


struct cmd_line {
    char* next;
    char pending_symbol;
};

struct redirect {
    i32 fd;
    i32 op;
    const char* target;
};

struct saved_fd {
    bool restore;
    i32 backup;         // 负值表示重定向前该描述符已关闭
};

struct command {
    i32 argc;
    i32 num_redirects;
    const char** argv;
    struct redirect redirects[FD_STDERR + 1];
};

// 读到一行返回 1，正常结束返回 0，读失败保留错误码。
static i32 readline(i32 fd, u64* remaining, i32 echo_fd, char** line_store) {
    static char buf[SH_BUF_SIZE];
    if (echo_fd >= 0) {
        i32 ret = write_all(echo_fd, "$ ", 2);
        if (ret)
            return ret;
    }

    u64 len = 0;
    while (true) {
        // 读错误时丢弃当前行，只有正常到达文件末尾才保留未换行的内容。
        u8 c;
        i32 ret = *remaining ? sys_read(fd, &c, sizeof(c)) : 0;
        if (ret < 0)
            return ret;
        if (!ret) {
            if (!len)
                return 0;
            break;
        }
        // 按实际读出的字节扣减，换行、退格和超过行缓冲区的字符也占脚本长度。
        if (*remaining != UINT64_MAX)
            (*remaining)--;

        if (c == '\n' || c == '\r' || c == ASCII_ETX) {
            if (echo_fd >= 0) {
                ret = write_all(echo_fd, "\n", 1);
                if (ret)
                    return ret;
            }
            if (c == ASCII_ETX)
                return 0;
            break;
        }
        if (c == '\b' && len) {
            len--;
            if (echo_fd >= 0)
                ret = write_all(echo_fd, "\b \b", 3);
        } else if ((c >= ' ' || c == '\t') && len < sizeof(buf) - 1) {
            buf[len++] = (char) c;
            if (echo_fd >= 0)
                ret = write_all(echo_fd, &c, 1);
        }
        if (ret < 0)
            return ret;
    }
    buf[len] = '\0';
    *line_store = buf;
    return 1;
}

// 无论符号是否紧邻上一个单词，>> 和 >& 都必须连续。
static i32 get_symbol(struct cmd_line* cmd, char symbol) {
    if (symbol == '>' && (*cmd->next == '>' || *cmd->next == '&'))
        return *cmd->next++ == '>' ? TOKEN_APPEND : TOKEN_DUP;
    return symbol;
}

// 单词直接保存在原缓冲区中。单字符符号返回自身，行尾返回 0。
static i32 gettoken(struct cmd_line* cmd, char** word_store, i32* output_fd) {
    if (output_fd)
        *output_fd = FD_STDOUT;
    *word_store = NULL;
    if (cmd->pending_symbol) {
        char symbol = cmd->pending_symbol;
        cmd->pending_symbol = '\0';
        return get_symbol(cmd, symbol);
    }

    while (*cmd->next && strchr(SH_WHITESPACE, *cmd->next))
        cmd->next++;
    if (!*cmd->next)
        return 0;
    // 只在词首识别紧挨 > 的裸编号。x2>file、"2">file 和 2 >file 都保留参数。
    if (output_fd && (*cmd->next == '1' || *cmd->next == '2') && cmd->next[1] == '>')
        *output_fd = *cmd->next++ - '0';
    if (strchr(SH_SYMBOLS, *cmd->next))
        return get_symbol(cmd, *cmd->next++);

    char* word = cmd->next;
    char* dst = word;
    bool is_quoted = false;
    while (*cmd->next) {
        char c = *cmd->next++;
        if (c == '"')
            is_quoted = !is_quoted;
        else if (!is_quoted && strchr(SH_WHITESPACE, c))
            break;
        else if (!is_quoted && strchr(SH_SYMBOLS, c)) {
            // 单词与符号紧邻时，结尾的 '\0' 可能覆盖该符号。
            cmd->pending_symbol = c;
            break;
        }
        else
            *dst++ = c;
    }
    if (is_quoted)
        return -E_INVAL;

    *dst = '\0';
    *word_store = word;
    return TOKEN_WORD;
}

// 接管刚分配的描述符，避免脚本、管道或备份占用原本关闭的标准流。
// 复制期间保留已占用的低编号槽位，FD_AUTO 最多再复制三次就能避开 0 至 2。
static i32 private_fd(i32 fd) {
    if (fd < 0 || fd > FD_STDERR)
        return fd;
    i32 copy = private_fd(sys_dup(fd, FD_AUTO));
    sys_close(fd);
    return copy;
}

static i32 open_pipe(i32 fds[2]) {
    i32 ret = sys_pipe(fds);
    if (ret)
        return ret;
    for (i32 i = 0; i < 2; i++) {
        fds[i] = private_fd(fds[i]);
        if (fds[i] < 0) {
            sys_close(fds[1 - i]);
            return fds[i];
        }
    }
    return 0;
}

// sys_dup 要求目标槽位空闲。复制标准描述符时仍保留源描述符。
static i32 copy_fd(i32 from_fd, i32 to_fd) {
    if (from_fd == to_fd)
        return 0;

    i32 ret = sys_close(to_fd);
    if (!ret || ret == -E_INVAL)
        ret = sys_dup(from_fd, to_fd);
    return ret < 0 ? ret : 0;
}

static i32 move_fd(i32 from_fd, i32 to_fd) {
    if (from_fd == to_fd)
        return 0;
    i32 ret = copy_fd(from_fd, to_fd);
    i32 close_ret = sys_close(from_fd);
    return ret ? ret : close_ret;
}

static i32 add_redirect(struct command* command, i32 fd, i32 op, const char* target) {
    if (op == TOKEN_DUP && strcmp(target, "1") && strcmp(target, "2")) {
        puterr("sh: invalid output descriptor\n");
        return -E_INVAL;
    }

    struct redirect* redirects = command->redirects;
    i32 count = command->num_redirects;
    for (i32 i = 0; i < count; i++) {
        if (redirects[i].fd == fd) {
            puterr("sh: duplicate redirection\n");
            return -E_INVAL;
        }
    }
    redirects[count] = (struct redirect) { .fd = fd, .op = op, .target = target };
    command->num_redirects++;
    return 0;
}

// 每次解析一段，返回分隔符 '|'、行尾 0 或负错误码。
static i32 parse_cmd(struct cmd_line* cmd, struct command* command, const char** argv) {
    command->num_redirects = 0;
    i32 argc = 0;
    char* word;
    i32 token, fd;
    while ((token = gettoken(cmd, &word, &fd)) > 0 && token != '|') {
        if (token == TOKEN_WORD) {
            if (argc == MAX_EXEC_ARG_COUNT) {
                puterr("sh: too many arguments\n");
                return -E_TOO_BIG;
            }
            argv[argc++] = word;
        } else if (token == '<' || token == '>' || token == TOKEN_APPEND || token == TOKEN_DUP) {
            i32 op = token;
            if (op == '<')
                fd = FD_STDIN;
            // 文件名位置也要识别下一个重定向。只有 >& 后的编号可紧接 >，如 2>&1>out。
            i32 target_fd;
            token = gettoken(cmd, &word, op == TOKEN_DUP ? NULL : &target_fd);
            if (token < 0)
                break;
            if (token != TOKEN_WORD || !*word) {
                puterr("sh: missing redirection path\n");
                return -E_INVAL;
            }
            i32 ret = add_redirect(command, fd, op, word);
            if (ret)
                return ret;
        } else {
            char op[] = { (char) token, '\n', '\0' };
            const char* parts[] = { "sh: unsupported operator ", op, NULL };
            write_error(parts, 0);
            return -E_UNIMP;
        }
    }
    if (token < 0) {
        puterr("sh: unmatched double quote\n");
        return token;
    }
    if (!argc || !*argv[0]) {
        puterr("sh: empty command name\n");
        return -E_INVAL;
    }

    argv[argc] = NULL;
    command->argc = argc;
    command->argv = argv;
    return token;
}

static i32 parse_pipeline(char* line, struct command* cmds, const char** argv) {
    struct cmd_line cmd = { .next = line };
    i32 count = 0;
    i32 token;
    do {
        struct command* command = &cmds[count];
        token = parse_cmd(&cmd, command, argv);
        if (token < 0)
            return token;
        argv += command->argc + 1;
        count++;
    } while (token == '|');
    return count;
}

static i32 redirect_fd(const struct redirect* redirect, struct saved_fd* saved) {
    i32 fd = redirect->fd;
    if (saved) {
        // fd 一定在 0 至 2 之间，FD_AUTO 返回 -E_INVAL 表示源描述符未打开。
        i32 backup = private_fd(sys_dup(fd, FD_AUTO));
        if (backup < 0 && backup != -E_INVAL)
            return backup;
        saved[fd] = (struct saved_fd) { .restore = true, .backup = backup };
    }

    if (redirect->op == TOKEN_DUP) {
        // 源流可能已关闭，先确认它有效，避免 2>&1 失败时连诊断也丢失。
        i32 source = redirect->target[0] - '0';
        struct stat stat;
        i32 ret = sys_fstat(source, &stat);
        return ret ? ret : copy_fd(source, fd);
    }

    // fork 和 dup 后偏移独立，两个输出都使用追加写。只有 > 在打开时截断。
    u32 flags = fd == FD_STDIN ? O_RDONLY : O_WRONLY | O_CREATE | O_APPEND;
    if (redirect->op == '>')
        flags |= O_TRUNC;
    i32 new_fd = sys_open(redirect->target, flags);
    return new_fd < 0 ? new_fd : move_fd(new_fd, fd);
}

// 输出按出现顺序处理，2>&1 复制此时的标准输出，之后改写 1 不影响 2。
static i32 apply_redirects(const struct command* command, struct saved_fd* saved) {
    const struct redirect* early_input = NULL;
    i32 input_error = 0;
    for (i32 i = 0; i < command->num_redirects; i++) {
        const struct redirect* redirect = &command->redirects[i];
        // >out <missing 不能截断 out。提前打开输入，但在原来的位置报告错误，
        // 让 >out 2>err <missing 仍能将诊断写入 err。
        if (redirect->fd == FD_STDOUT && redirect->op != TOKEN_DUP) {
            for (i32 j = i + 1; j < command->num_redirects; j++) {
                if (command->redirects[j].fd == FD_STDIN) {
                    early_input = &command->redirects[j];
                    input_error = redirect_fd(early_input, saved);
                    break;
                }
            }
        }
        // 输入失败时跳过输出文件和依赖它的 2>&1。
        if (input_error && (redirect->fd == FD_STDOUT || redirect->op == TOKEN_DUP))
            continue;
        i32 ret = redirect == early_input ? input_error : redirect_fd(redirect, saved);
        if (ret)
            return report_file_error("sh: cannot redirect ", redirect->target, ret);
    }
    return 0;
}

static i32 run_cd(const struct command* command) {
    // 独立的 cd 在父 Shell 内执行。重定向或切换目录中途失败也要恢复原描述符。
    struct saved_fd saved[FD_STDERR + 1] = { 0 };
    i32 ret = apply_redirects(command, saved);
    if (!ret) {
        if (command->argc > 2) {
            puterr("usage: cd [path]\n");
            ret = -E_INVAL;
        } else {
            const char* path = command->argc == 2 ? command->argv[1] : "/";
            ret = sys_chdir(path);
            if (ret)
                report_file_error("sh: cannot cd ", path, ret);
        }
    }

    for (i32 fd = FD_STDIN; fd <= FD_STDERR; fd++) {
        if (!saved[fd].restore)
            continue;
        if (saved[fd].backup < 0) {
            // 打开目标失败时该槽位可能仍然空闲。
            sys_close(fd);
            continue;
        }
        i32 error = move_fd(saved[fd].backup, fd);
        if (error && !ret)
            ret = error;
    }
    return ret;
}

static i32 runcmd(const struct command* command, i32 read_fd, i32 write_fd) {
    // 先接入管道，再应用显式重定向，使 2>&1 也能将错误送入下游。
    if (read_fd >= 0) {
        i32 ret = move_fd(read_fd, FD_STDIN);
        if (ret)
            return report_file_error("sh: cannot connect pipe input", NULL, ret);
    }
    if (write_fd >= 0) {
        i32 ret = move_fd(write_fd, FD_STDOUT);
        if (ret)
            return report_file_error("sh: cannot connect pipe output", NULL, ret);
    }

    if (!strcmp(command->argv[0], "cd"))
        return run_cd(command);
    i32 ret = apply_redirects(command, NULL);
    if (ret)
        return ret;

    // 参数字符串仍在输入缓冲区中，sys_exec 会在替换地址空间前复制它们。
    const char* path = command->argv[0];
    u64 len = strlen(path);
    ret = sys_exec(path, len, command->argc, command->argv);
    // 镜像中的程序都在启动根。仅当裸命令名在当前目录未找到时再试根目录。
    if (ret == -E_NOENT && len <= MAX_FILE_NAME_LEN && !strchr(path, '/') && !strchr(path, ':')) {
        char root_path[MAX_FILE_NAME_LEN + 2] = "/";
        strcpy(root_path + 1, path);
        ret = sys_exec(root_path, len + 1, command->argc, command->argv);
    }
    if (ret == -E_INVAL_ELF) {
        const char* parts[] = { "sh: invalid executable ", path, "\n", NULL };
        write_error(parts, 0);
    } else if (ret)
        report_file_error("sh: cannot execute ", path, ret);
    return ret;
}

static i32 wait_pipeline(const i32* pids, i32 count) {
    // 所有段都启动后才能等待，否则写端可能在读者启动前就填满管道。
    i32 wait_ret = 0;
    i32 status = 0;
    for (i32 i = 0; i < count; i++) {
        i32 ret = sys_wait(pids[i], i == count - 1 ? &status : NULL);
        if (ret)
            wait_ret = ret;
    }

    if (wait_ret)
        return report_file_error("sh: wait failed", NULL, wait_ret);
    return status;
}

static i32 run_pipeline(const struct command* cmds, i32 count) {
    // 只有独立的 cd 改变 Shell 本身的工作目录。管道中的 cd 随子进程退出。
    if (count == 1 && !strcmp(cmds[0].argv[0], "cd"))
        return run_cd(&cmds[0]);

    i32 ret = 0;
    i32 pids[count];
    i32 started = 0;
    i32 read_fd = -1;
    while (started < count) {
        i32 fds[2] = { -1, -1 };
        if (started + 1 < count) {
            ret = open_pipe(fds);
            if (ret) {
                report_file_error("sh: pipe failed", NULL, ret);
                break;
            }
        }

        i32 pid = sys_fork();
        if (!pid) {
            if (fds[0] >= 0)
                sys_close(fds[0]);
            sys_exit(runcmd(&cmds[started], read_fd, fds[1]));
        }

        // 父进程只保留下一段的读端，后续子进程不能继承前面管道的写端。
        if (read_fd >= 0)
            sys_close(read_fd);
        if (fds[1] >= 0)
            sys_close(fds[1]);
        read_fd = fds[0];
        if (pid < 0) {
            ret = report_file_error("sh: fork failed", NULL, pid);
            break;
        }
        pids[started++] = pid;
    }

    // 创建中途失败时，已启动的命令还可能阻塞在终端输入上。
    if (read_fd >= 0)
        sys_close(read_fd);
    if (started < count) {
        for (i32 i = 0; i < started; i++)
            sys_kill(pids[i]);
    }

    i32 status = wait_pipeline(pids, started);
    return ret ? ret : status;
}

// 分号分隔整条管道，双引号内的分号和竖线都属于单词。
static char* split_cmd(char* line, u64* num_cmds) {
    *num_cmds = 1;
    bool is_quoted = false;
    while (*line) {
        if (*line == '"')
            is_quoted = !is_quoted;
        else if (*line == '|' && !is_quoted)
            (*num_cmds)++;
        else if (*line == ';' && !is_quoted) {
            *line = '\0';
            return line + 1;
        }
        line++;
    }
    return NULL;
}

// 普通文件的偏移在 fork 后独立。脚本由本进程独占，exec 会关闭非标准描述符。
static i32 open_script(const char* path, bool* interactive, u64* remaining) {
    struct stat stat;
    i32 ret = sys_fstat(FD_STDIN, &stat);
    if (ret)
        return ret;
    u32 type = stat.st_mode & S_IFMT;
    *remaining = UINT64_MAX;
    *interactive = !path && type == S_IFCHR;
    if (!path && (*interactive || type == S_IFIFO))
        return FD_STDIN;

    i32 fd = private_fd(path ? sys_open(path, O_RDONLY) : sys_dup(FD_STDIN, FD_AUTO));
    if (fd < 0) {
        if (path)
            report_file_error("sh: cannot redirect ", path, fd);
        return fd;
    }
    ret = sys_fstat(fd, &stat);
    if (ret) {
        sys_close(fd);
        return ret;
    }
    if ((stat.st_mode & S_IFMT) == S_IFDIR) {
        puterr("sh: input is a directory\n");
        sys_close(fd);
        return -E_IS_DIR;
    }
    // 只执行打开时已有的脚本内容。即使通过其他名称追加，也不会读回本次输出。
    if ((stat.st_mode & S_IFMT) == S_IFREG)
        *remaining = stat.st_size;

    // sh 文件名 保留另外传入的文件或管道。没有数据输入时给子命令 EOF，
    // 避免嵌套 sh 重读脚本或抢走外层交互 Shell 的下一行。
    if (!path || type == S_IFCHR) {
        i32 fds[2];
        ret = open_pipe(fds);
        if (!ret) {
            sys_close(fds[1]);
            ret = move_fd(fds[0], FD_STDIN);
        }
        if (ret) {
            sys_close(fd);
            return ret;
        }
    }
    return fd;
}

// iFAT 的 fsync 会同步整卷。命令即使失败也可能已经创建、截断了重定向文件。
static i32 sync_root() {
    i32 fd = sys_open("/", O_RDONLY);
    if (fd < 0)
        return fd;

    i32 ret = sys_fsync(fd);
    i32 close_ret = sys_close(fd);
    return ret ? ret : close_ret;
}

i32 main(i32 argc, char* argv[]) {
    // 外部程序传入的输出文件可能未设置 O_APPEND。先启用追加，再让 fork 和
    // 2>&1 复制该标志，避免各自独立的文件偏移在同一条命令内覆盖彼此的输出。
    for (i32 fd = FD_STDOUT; fd <= FD_STDERR; fd++) {
        struct stat stat;
        i32 ret = sys_fstat(fd, &stat);
        if (!ret && (stat.st_mode & S_IFMT) == S_IFREG)
            ret = sys_set_append(fd, true);
        // 允许启动方关闭标准流或传入只读描述符，命令仍可显式重定向。
        if (ret && ret != -E_INVAL)
            return report_file_error("sh: cannot prepare output", NULL, ret);
    }

    if (argc > 2) {
        puterr("usage: sh [command-file]\n");
        return -E_INVAL;
    }
    bool interactive;
    u64 remaining;
    i32 fd = open_script(argc == 2 ? argv[1] : NULL, &interactive, &remaining);
    if (fd < 0)
        return fd;

    // 提示符和按键回显只送到终端，命令诊断仍由标准错误重定向。
    i32 echo_fd = -1;
    if (interactive) {
        echo_fd = private_fd(sys_open("stdout:", O_WRONLY));
        if (echo_fd < 0)
            return report_file_error("sh: cannot open terminal", NULL, echo_fd);
    }
    i32 status = 0;
    char* next = NULL;
    bool need_sync = false;
    while (true) {
        char* line = next;
        if (!line) {
            // 同一输入行的各段管道都已结束，再刷盘并显示下一次提示符。
            if (need_sync) {
                i32 ret = sync_root();
                if (ret)
                    report_file_error("sh: cannot sync /", NULL, ret);
                need_sync = false;
            }
            i32 ret = readline(fd, &remaining, echo_fd, &line);
            if (ret <= 0) {
                if (ret < 0 || interactive)
                    status = ret;
                break;
            }
        }
        u64 num_cmds;
        next = split_cmd(line, &num_cmds);
        while (*line && strchr(SH_WHITESPACE, *line))
            line++;
        if (!*line)
            continue;

        // 即使解析失败，诊断也可能写入外层 Shell 重定向的标准错误文件。
        need_sync = interactive;

        // 各段共用参数表，每段的 NULL 结束符可由分隔符和行尾计入。
        u64 slots = num_cmds * (MAX_EXEC_ARG_COUNT + 1);
        struct command cmds[num_cmds];
        const char* args[slots < SH_BUF_SIZE ? slots : SH_BUF_SIZE];
        i32 count = parse_pipeline(line, cmds, args);
        // 失败后仍可执行下一条命令。脚本以最后一条非空命令的状态退出。
        status = count < 0 ? count : run_pipeline(cmds, count);
    }
    if (echo_fd >= 0)
        sys_close(echo_fd);
    if (fd != FD_STDIN)
        sys_close(fd);
    return status;
}
