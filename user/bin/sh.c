#include <limits.h>
#include <prizma.h>
#include <stdio.h>
#include <string.h>

static void help(void) {
    puts("Builtins: exit [code], help");
    printf("Programs:");
    struct prizma_dirent entry;
    int result;
    for (uint64_t i = 0; (result = readdir("/bin", i, &entry)) == 0; i++)
        if (entry.type == PRIZMA_TYPE_FILE) printf(" %s", entry.name);
    putchar('\n');
    if (result != -PRIZMA_ENOENT) printf("help: readdir failed (%d)\n", result);
}

static void run(const char **argv) {
    const char *name = argv[0];
    if (!strcmp(name, "help")) { help(); return; }
    if (!strcmp(name, "exit")) {
        if (!argv[1]) exit(0);
        uint64_t value;
        bool neg = argv[1][0] == '-';
        if (argv[2] || !str_to_u64(argv[1] + neg, &value) ||
            value > (uint64_t)INT_MAX + neg) {
            puts("usage: exit [code]");
            return;
        }
        exit(neg ? -(int64_t)value : (int64_t)value);
    }
    char buf[PRIZMA_PATH_MAX];
    const char *path = name;
    if (!strchr(name, '/')) {
        if (snprintf(buf, sizeof(buf), "/bin/%s", name) >= (int)sizeof(buf)) {
            printf("%s: path too long\n", name);
            return;
        }
        path = buf;
    }
    int pid = spawn(path, argv);
    if (pid == -PRIZMA_ENOENT) printf("%s: command not found\n", name);
    else if (pid < 0) printf("%s: spawn failed (%d)\n", name, pid);
    else {
        int status;
        int result = waitpid(pid, &status);
        if (result < 0) printf("%s: waitpid failed (%d)\n", name, result);
        else if (status) printf("%s: exited with status %d\n", name, status);
    }
}

int main(void) {
    char line[512];
    const char *argv[sizeof(line) / 2 + 1];
    for (;;) {
        printf("\x1b[96mprizma$ \x1b[0m");
        int64_t n = read(0, line, sizeof(line) - 1);
        if (n <= 0) return n < 0;
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) n--;
        line[n] = 0;
        unsigned argc = 0;
        char *p = line;
        while (*p) {
            while (*p == ' ') p++;
            if (!*p) break;
            argv[argc++] = p;
            while (*p && *p != ' ') p++;
            if (*p) *p++ = 0;
        }
        argv[argc] = NULL;
        if (argc) run(argv);
    }
}
