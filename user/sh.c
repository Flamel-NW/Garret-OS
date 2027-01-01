#include "errno.h"
#include "stat.h"
#include "stdio.h"
#include "string.h"
#include "syscall.h"
#include "unistd.h"

#define SH_BUF_SIZE     4096
#define SH_WHITESPACE   " \t\r\n"
#define SH_SYMBOLS      "<|>&;"
#define TOKEN_WORD      'w'
#define ASCII_ETX       0x03    // Ctrl+C


struct cmd_line {
    char* next;
    char pending_symbol;
};

struct command {
    i32 argc;
    const char** argv;
    const char* input;
    const char* output;
};

// prompt 为 NULL 时不显示提示符，也不回显输入。
static char* readline(const char* prompt) {
    static char buf[SH_BUF_SIZE];
    if (prompt)
        putstr(prompt);

    u64 len = 0;
    while (true) {
        // 读错误时丢弃当前行，只有正常到达文件末尾才保留未换行的内容。
        u8 c;
        i32 ret = sys_read(FD_STDIN, &c, sizeof(c));
        if (ret < 0)
            return NULL;
        if (!ret) {
            if (!len)
                return NULL;
            break;
        }

        if (c == '\n' || c == '\r' || c == ASCII_ETX) {
            if (prompt)
                putch('\n');
            if (c == ASCII_ETX)
                return NULL;
            break;
        }
        if (c == '\b' && len) {
            len--;
            if (prompt)
                putstr("\b \b");
        }
        else if ((c >= ' ' || c == '\t') && len < sizeof(buf) - 1) {
            buf[len++] = (char) c;
            if (prompt)
                putch((char) c);
        }
    }
    buf[len] = '\0';
    return buf;
}

// 单词直接保存在原缓冲区中。符号返回自身，行尾返回 0。
static i32 gettoken(struct cmd_line* cmd, char** word_store) {
    *word_store = NULL;
    if (cmd->pending_symbol) {
        char symbol = cmd->pending_symbol;
        cmd->pending_symbol = '\0';
        return symbol;
    }

    while (*cmd->next && strchr(SH_WHITESPACE, *cmd->next))
        cmd->next++;
    if (!*cmd->next)
        return 0;
    if (strchr(SH_SYMBOLS, *cmd->next))
        return *cmd->next++;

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

// sys_dup 要求目标槽位空闲。无论复制是否成功，都释放临时描述符。
static i32 move_fd(i32 from_fd, i32 to_fd) {
    if (from_fd == to_fd)
        return 0;

    i32 ret = sys_close(to_fd);
    if (!ret || ret == -E_INVAL)
        ret = sys_dup(from_fd, to_fd);
    i32 close_ret = sys_close(from_fd);
    return ret < 0 ? ret : close_ret;
}

static i32 reopen(i32 fd, const char* path, u32 open_flags) {
    // 先打开文件，打开失败时仍能通过原来的标准输出报错。
    i32 new_fd = sys_open(path, open_flags);
    i32 ret = new_fd < 0 ? new_fd : move_fd(new_fd, fd);
    if (ret) {
        putstr("sh: cannot redirect "); putstr(path);
        putstr(", error "); put_i64(ret, 10); putch('\n');
    }
    return ret;
}

// 每次解析一段，返回分隔符 '|'、行尾 0 或负错误码。
static i32 parse_cmd(struct cmd_line* cmd, struct command* command, const char** argv) {
    const char* input = NULL;
    const char* output = NULL;
    i32 argc = 0;
    char* word;
    i32 token;

    while ((token = gettoken(cmd, &word)) > 0 && token != '|') {
        if (token == TOKEN_WORD) {
            if (argc == MAX_EXEC_ARG_COUNT) {
                putstr("sh: too many arguments\n");
                return -E_TOO_BIG;
            }
            argv[argc++] = word;
        } else if (token == '<' || token == '>') {
            const char** path = token == '<' ? &input : &output;
            token = gettoken(cmd, &word);
            if (token < 0)
                break;
            if (token != TOKEN_WORD || !*word) {
                putstr("sh: missing redirection path\n");
                return -E_INVAL;
            }
            if (*path) {
                putstr("sh: duplicate redirection\n");
                return -E_INVAL;
            }
            *path = word;
        } else {
            putstr("sh: unsupported operator ");
            putch((char) token);
            putch('\n');
            return -E_UNIMP;
        }
    }
    if (token < 0) {
        putstr("sh: unmatched double quote\n");
        return token;
    }
    if (!argc || !*argv[0]) {
        putstr("sh: empty command name\n");
        return -E_INVAL;
    }

    argv[argc] = NULL;
    *command = (struct command) {
        .argc = argc,
        .argv = argv,
        .input = input,
        .output = output,
    };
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

static i32 runcmd(const struct command* command, i32 read_fd, i32 write_fd) {
    // 显式重定向优先，尽早释放被覆盖的管道端，让对端能收到 EOF 或断管错误。
    if (command->input && read_fd >= 0)
        sys_close(read_fd);
    if (command->output && write_fd >= 0)
        sys_close(write_fd);

    // 先打开输入，避免输入失败时截断输出文件。
    if (command->input) {
        i32 ret = reopen(FD_STDIN, command->input, O_RDONLY);
        if (ret)
            return ret;
    } else if (read_fd >= 0) {
        i32 ret = move_fd(read_fd, FD_STDIN);
        if (ret) {
            putstr("sh: cannot connect pipe input\n");
            return ret;
        }
    }

    // exec 成功时内核会关闭备份。失败时恢复标准输出，避免错误信息写入文件或管道。
    i32 saved_stdout = -1;
    if (command->output || write_fd >= 0) {
        saved_stdout = sys_dup(FD_STDOUT, FD_AUTO);
        if (saved_stdout < 0) {
            putstr("sh: cannot save stdout\n");
            return saved_stdout;
        }
        i32 ret = command->output
            ? reopen(FD_STDOUT, command->output, O_WRONLY | O_CREATE | O_TRUNC)
            : move_fd(write_fd, FD_STDOUT);
        if (ret) {
            move_fd(saved_stdout, FD_STDOUT);
            if (!command->output)
                putstr("sh: cannot connect pipe output\n");
            return ret;
        }
    }

    // 参数字符串仍在输入缓冲区中，sys_exec 会在替换地址空间前复制它们。
    const char* path = command->argv[0];
    i32 ret = sys_exec(path, strlen(path), command->argc, command->argv);
    if (saved_stdout >= 0)
        move_fd(saved_stdout, FD_STDOUT);
    if (ret) {
        putstr("sh: cannot execute "); putstr(path);
        putstr(", error "); put_i64(ret, 10); putch('\n');
    }
    return ret;
}

// 上游 exec 成功会关闭标准输出备份，失败则向备份写入诊断后退出。
// 只等备份关闭，不等程序执行完毕，此时上游可以阻塞在数据管道上。
static i32 collect_errors(i32 fds[2]) {
    sys_close(fds[1]);
    char buf[MAX_FILE_NAME_LEN + 1];
    i32 len;
    while ((len = sys_read(fds[0], buf, sizeof(buf) - 1)) > 0) {
        buf[len] = '\0';
        putstr(buf);
    }
    sys_close(fds[0]);
    return len;
}

static i32 wait_pipeline(const i32* pids, i32 count, bool is_output_file) {
    // 所有段都启动后才能等待，否则写端可能在读者启动前就填满管道。
    i32 wait_ret = 0;
    bool invalid_exec = false;
    for (i32 i = 0; i < count; i++) {
        i32 status;
        i32 ret = sys_wait(pids[i], &status);
        if (ret) {
            // 退出码写回失败时，子进程仍可回收。
            if (ret == -E_INVAL)
                sys_wait(pids[i], NULL);
            wait_ret = ret;
        } else if (status == -E_INVAL_ELF) {
            // 校验 ELF 时旧地址空间已释放，子进程无法返回 runcmd 报错。
            invalid_exec = true;
        }
    }

    // fork 后父子进程的偏移量独立，后续输出不能覆盖子进程写入的内容。
    if (is_output_file) {
        i32 ret = sys_seek(FD_STDOUT, 0, SEEK_END);
        if (ret)
            return ret;
    }
    if (wait_ret) {
        putstr("sh: wait failed, error "); put_i64(wait_ret, 10); putch('\n');
    }
    if (invalid_exec)
        putstr("sh: invalid executable\n");
    return 0;
}

static i32 run_pipeline(const struct command* cmds, i32 count, bool is_output_file) {
    // 普通文件的偏移量不共享。由父进程先写上游的启动错误，末段再继承更新后的偏移。
    i32 errors[2] = { -1, -1 };
    if (is_output_file && count > 1) {
        i32 ret = sys_pipe(errors);
        if (ret) {
            putstr("sh: pipe failed, error "); put_i64(ret, 10); putch('\n');
            return 0;
        }
    }

    i32 pids[count];
    i32 started = 0;
    i32 read_fd = -1;
    while (started < count) {
        i32 fds[2] = { -1, -1 };
        if (started + 1 < count) {
            i32 ret = sys_pipe(fds);
            if (ret) {
                putstr("sh: pipe failed, error "); put_i64(ret, 10); putch('\n');
                break;
            }
        } else if (errors[0] >= 0) {
            i32 ret = collect_errors(errors);
            errors[0] = -1;
            if (ret) {
                putstr("sh: cannot read pipe errors\n");
                break;
            }
        }

        i32 pid = sys_fork();
        if (!pid) {
            if (fds[0] >= 0)
                sys_close(fds[0]);
            if (errors[0] >= 0) {
                sys_close(errors[0]);
                i32 ret = move_fd(errors[1], FD_STDOUT);
                if (ret)
                    sys_exit(ret);
            }
            sys_exit(runcmd(&cmds[started], read_fd, fds[1]));
        }

        // 父进程只保留下一段的读端，后续子进程不能继承前面管道的写端。
        if (read_fd >= 0)
            sys_close(read_fd);
        if (fds[1] >= 0)
            sys_close(fds[1]);
        read_fd = fds[0];
        if (pid < 0) {
            putstr("sh: fork failed, error "); put_i64(pid, 10); putch('\n');
            break;
        }
        pids[started++] = pid;
    }

    // 创建中途失败时，已启动的命令还可能阻塞在终端输入上。
    if (read_fd >= 0)
        sys_close(read_fd);
    if (errors[0] >= 0) {
        sys_close(errors[0]);
        sys_close(errors[1]);
    }
    if (started < count) {
        for (i32 i = 0; i < started; i++)
            sys_kill(pids[i]);
    }

    return wait_pipeline(pids, started, is_output_file);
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

i32 main(i32 argc, char* argv[]) {
    if (argc > 2) {
        putstr("usage: sh [command-file]\n");
        return -E_INVAL;
    }
    i32 ret;
    if (argc == 2) {
        ret = reopen(FD_STDIN, argv[1], O_RDONLY);
        if (ret)
            return ret;
    }

    struct stat stat;
    ret = sys_fstat(FD_STDIN, &stat);
    if (ret)
        return ret;
    if ((stat.st_mode & S_IFMT) == S_IFDIR) {
        putstr("sh: input is a directory\n");
        return -E_IS_DIR;
    }
    bool interactive = argc == 1 && (stat.st_mode & S_IFMT) == S_IFCHR;
    bool is_output_file = !sys_fstat(FD_STDOUT, &stat) && (stat.st_mode & S_IFMT) == S_IFREG;

    const char* prompt = interactive ? "$ " : NULL;
    char* next = NULL;
    while (true) {
        char* line = next ? next : readline(prompt);
        if (!line)
            break;
        u64 num_cmds;
        next = split_cmd(line, &num_cmds);
        while (*line && strchr(SH_WHITESPACE, *line))
            line++;
        if (!*line)
            continue;

        // 各段共用参数表，每段的 NULL 结束符可由分隔符和行尾计入。
        u64 slots = num_cmds * (MAX_EXEC_ARG_COUNT + 1);
        struct command cmds[num_cmds];
        const char* args[slots < SH_BUF_SIZE ? slots : SH_BUF_SIZE];
        i32 count = parse_pipeline(line, cmds, args);
        if (count < 0)
            continue;
        ret = run_pipeline(cmds, count, is_output_file);
        if (ret)
            return ret;
    }
    return 0;
}
