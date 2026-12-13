#include <limits.h>
#include <prizma.h>
#include <stdio.h>
#include <string.h>

static bool redirected;

static void help(void) {
    puts("Yerleşik komutlar: exit [kod], help");
    printf("Programlar:");
    struct prizma_dirent entry;
    int result;
    for (uint64_t i = 0; (result = readdir("/bin", i, &entry)) == 0; i++)
        if (entry.type == PRIZMA_TYPE_FILE) printf(" %s", entry.name);
    putchar('\n');
    if (result != -PRIZMA_ENOENT) printf("help: klasör okunamadı (%d)\n", result);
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
            puts("Kullanım: exit [kod]");
            return;
        }
        exit(neg ? -(int64_t)value : (int64_t)value);
    }
    char buf[PRIZMA_PATH_MAX];
    const char *path = name;
    if (!strchr(name, '/')) {
        if (snprintf(buf, sizeof(buf), "/bin/%s", name) >= (int)sizeof(buf)) {
            printf("%s: yol çok uzun\n", name);
            return;
        }
        path = buf;
    }
    const int fds[] = {0, 1, 2};
    int pid = redirected ? spawn_fds(path, argv, fds) : spawn(path, argv);
    if (pid == -PRIZMA_ENOENT) printf("%s: komut bulunamadı\n", name);
    else if (pid < 0) printf("%s: başlatılamadı (%d)\n", name, pid);
    else {
        int status;
        int result = waitpid(pid, &status);
        if (result < 0) printf("%s: süreç beklenemedi (%d)\n", name, result);
        else if (status) printf("%s: çıkış durumu %d\n", name, status);
    }
}

/* A pipe is a byte stream. Consume exactly one command, leaving child stdin intact. */
static int64_t command_line(char *line, size_t size) {
    if (!redirected) return read(0,line,size);
    size_t used = 0;
    for (;;) {
        char c;
        int64_t n = read(0,&c,1);
        if (n <= 0) return used ? (int64_t)used : n;
        if (used < size) line[used++] = c;
        if (c == '\n') return used;
    }
}

int main(int argc,char **args) {
    redirected = argc > 1 && !strcmp(args[1],"--pipes");
    char line[512];
    const char *argv[sizeof(line) / 2 + 1];
    for (;;) {
        printf("\x1b[96mprizma$ \x1b[0m");
        int64_t n = command_line(line, sizeof(line) - 1);
        if (n <= 0) return n < 0;
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) n--;
        line[n] = 0;
        unsigned argc = 0;
        char *p = line;
        while (*p) {
            while (*p == ' ' || *p == '\t') p++;
            if (!*p) break;
            argv[argc++] = p;
            while (*p && *p != ' ' && *p != '\t') p++;
            if (*p) *p++ = 0;
        }
        argv[argc] = NULL;
        if (argc) run(argv);
    }
}
