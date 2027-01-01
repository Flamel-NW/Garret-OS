#include "errno.h"
#include "file.h"
#include "string.h"

static const struct {
    const char* name;
    const char* usage;
} g_commands[] = {
    { "help",     "help [command]             Show command usage\n" },
    { "sh",       "sh [command-file]          Run a script or read commands from stdin\n" },
    { "cd",       "cd [path]                  Change directory (default /)\n" },
    { "pwd",      "pwd                        Print the current directory\n" },
    { "ls",       "ls [-al] [path ...]        List all (-a) or show details (-l)\n" },
    { "mkdir",    "mkdir path ...             Create directories in order\n" },
    { "rmdir",    "rmdir path ...             Remove empty directories\n" },
    { "touch",    "touch [-c] path ...        Create missing files unless -c is given\n" },
    { "cp",       "cp source ... target       Copy regular files to a file or directory\n" },
    { "mv",       "mv source ... target       Rename or move files, links and directories\n" },
    { "rm",       "rm [-f] path ...           Remove files or links (-f ignores missing names)\n" },
    { "ln",       "ln [-s] target new_path    Create a hard or symbolic (-s) link\n" },
    { "readlink", "readlink path              Print the target of a symbolic link\n" },
    { "echo",     "echo [-n] [text ...]       Print text (-n omits the final newline)\n" },
    { "cat",      "cat [file ...]             Concatenate files or stdin\n" },
    { "grep",     "grep [-invF] pattern [file ...]   Match ^ . * $ in lines up to 64 KiB\n"
                  "    -i ignore ASCII case, -n number lines, -v invert, -F literal text\n" },
    { "wc",       "wc [-lwc] [file ...]       Count newlines, words and bytes\n" },
};

i32 main(i32 argc, char* argv[]) {
    if (argc > 2) {
        puterr("usage: help [command]\n");
        return -E_INVAL;
    }
    for (u64 i = 0; i < sizeof(g_commands) / sizeof(g_commands[0]); i++) {
        if (argc == 2 && strcmp(argv[1], g_commands[i].name))
            continue;
        const char* usage = g_commands[i].usage;
        i32 ret = write_output("help", usage, strlen(usage));
        if (ret || argc == 2)
            return ret;
    }
    if (argc == 2) {
        puterr("help: unknown command\n");
        return -E_NOENT;
    }
    const char notes[] =
        "\nUse double quotes for spaces.  < input   > replace   >> append   | pipe   ; next\n"
        "2> file redirects stderr, 2>> file appends.  2>&1 sends errors to stdout.\n"
        "Use > file 2>&1 for both streams, or 1>&2 to send stdout to stderr.\n"
        "cat, grep and wc read stdin with no files or with -. Ctrl+D ends terminal input.\n"
        "Press Ctrl+C at the prompt to quit the shell.\n";
    return write_output("help", notes, sizeof(notes) - 1);
}
