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

static i32 runcmd(char* line) {
    struct cmd_line cmd = { .next = line };
    const char* argv[MAX_EXEC_ARG_COUNT + 1];
    const char* input = NULL;
    const char* output = NULL;
    i32 argc = 0;
    char* word;
    i32 token;

    while ((token = gettoken(&cmd, &word)) > 0) {
        if (token == TOKEN_WORD) {
            if (argc == MAX_EXEC_ARG_COUNT) {
                putstr("sh: too many arguments\n");
                return -E_TOO_BIG;
            }
            argv[argc++] = word;
        } else if (token == '<' || token == '>') {
            const char** path = token == '<' ? &input : &output;
            token = gettoken(&cmd, &word);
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
    if (!argc && !input && !output)
        return 0;
    if (!argc || !*argv[0]) {
        putstr("sh: empty command name\n");
        return -E_INVAL;
    }

    // 先检查完整命令并打开输入，避免语法错误或输入失败时截断输出文件。
    if (input) {
        i32 ret = reopen(FD_STDIN, input, O_RDONLY);
        if (ret)
            return ret;
    }

    // exec 成功时内核会关闭备份。失败时恢复标准输出，避免错误信息写入文件。
    i32 saved_stdout = -1;
    if (output) {
        saved_stdout = sys_dup(FD_STDOUT, FD_AUTO);
        if (saved_stdout < 0) {
            putstr("sh: cannot save stdout\n");
            return saved_stdout;
        }
        i32 ret = reopen(FD_STDOUT, output, O_WRONLY | O_CREATE | O_TRUNC);
        if (ret) {
            sys_close(saved_stdout);
            return ret;
        }
    }

    // 参数字符串仍在输入缓冲区中，sys_exec 会在替换地址空间前复制它们。
    argv[argc] = NULL;
    i32 ret = sys_exec(argv[0], strlen(argv[0]), argc, argv);
    if (saved_stdout >= 0)
        move_fd(saved_stdout, FD_STDOUT);
    if (ret) {
        putstr("sh: cannot execute "); putstr(argv[0]);
        putstr(", error "); put_i64(ret, 10); putch('\n');
    }
    return ret;
}

// 父进程保留同一行的后续命令，双引号内的分号留给 gettoken 处理。
static char* split_cmd(char* line) {
    bool is_quoted = false;
    while (*line) {
        if (*line == '"')
            is_quoted = !is_quoted;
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
    bool is_input_file = argc == 2 || (stat.st_mode & S_IFMT) == S_IFREG;
    bool is_output_file = !sys_fstat(FD_STDOUT, &stat) && (stat.st_mode & S_IFMT) == S_IFREG;

    const char* prompt = is_input_file ? NULL : "$ ";
    char* next = NULL;
    while (true) {
        char* line = next ? next : readline(prompt);
        if (!line)
            break;
        next = split_cmd(line);
        while (*line && strchr(SH_WHITESPACE, *line))
            line++;
        if (!*line)
            continue;

        i32 pid = sys_fork();
        if (pid < 0) {
            putstr("sh: fork failed, error "); put_i64(pid, 10); putch('\n');
            continue;
        }
        // 执行失败时从子进程的 main 返回，由 user_main 调用 sys_exit。
        if (!pid)
            return runcmd(line);

        i32 status;
        ret = sys_wait(pid, &status);
        // fork 后父子进程的偏移量独立，后续输出不能覆盖子进程写入的内容。
        if (is_output_file) {
            i32 seek_ret = sys_seek(FD_STDOUT, 0, SEEK_END);
            if (seek_ret)
                return seek_ret;
        }
        if (ret) {
            putstr("sh: wait failed, error "); put_i64(ret, 10); putch('\n');
        } else if (status == -E_INVAL_ELF) {
            // 校验 ELF 时旧地址空间已释放，子进程无法返回 runcmd 报错。
            putstr("sh: invalid executable\n");
        }
    }
    return 0;
}
