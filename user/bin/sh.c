#include <limits.h>
#include <prizma.h>
#include <stdio.h>
#include <string.h>

static bool redirected;

static void help(void) {
    puts("Yerleşik komutlar: cd [klasör], pwd, exit [kod], help");
    puts("Yönlendirme: komut > dosya, komut >> dosya, komut < dosya");
    printf("Programlar:");
    struct prizma_dirent entry;
    int result;
    for (uint64_t i = 0; (result = readdir(PRIZMA_PROGRAMS, i, &entry)) == 0; i++)
        if (entry.type == PRIZMA_TYPE_FILE) printf(" %s", entry.name);
    putchar('\n');
    if (result != -PRIZMA_ENOENT) printf("help: klasör okunamadı (%d)\n", result);
}

static void run(const char **argv) {
    /* Pull "> file", ">> file" and "< file" out of the argument list. */
    int in = -1, out = -1;
    unsigned kept = 0;
    for (unsigned i = 0; argv[i]; i++) {
        bool append = !strcmp(argv[i], ">>");
        if (!strcmp(argv[i], ">") || append || !strcmp(argv[i], "<")) {
            const char *file = argv[i + 1];
            if (!file) { puts("sh: yönlendirme için dosya adı eksik"); goto done; }
            int fd = argv[i][0] == '<' ? open(file)
                   : open_flags(file, PRIZMA_O_WRITE | PRIZMA_O_CREATE | (append ? PRIZMA_O_APPEND : PRIZMA_O_TRUNC));
            if (fd < 0) { printf("sh: %s: %s\n", file, strerror_tr(fd)); goto done; }
            if (argv[i][0] == '<') { if (in >= 0) close(in); in = fd; }
            else { if (out >= 0) close(out); out = fd; }
            i++;
            continue;
        }
        argv[kept++] = argv[i];
    }
    argv[kept] = NULL;
    if (!kept) goto done;
    const char *name = argv[0];
    if (!strcmp(name, "help")) { help(); goto done; }
    if (!strcmp(name, "pwd")) {
        char cwd[PRIZMA_PATH_MAX];
        if (getcwd(cwd, sizeof(cwd)) >= 0) puts(cwd);
        goto done;
    }
    if (!strcmp(name, "cd")) {
        int r = chdir(argv[1] ? argv[1] : PRIZMA_HOME);
        if (r < 0) printf("cd: %s: %s\n", argv[1], strerror_tr(r));
        goto done;
    }
    if (!strcmp(name, "exit")) {
        if (!argv[1]) exit(0);
        uint64_t value;
        bool neg = argv[1][0] == '-';
        if (argv[2] || !str_to_u64(argv[1] + neg, &value) ||
            value > (uint64_t)INT_MAX + neg) {
            puts("Kullanım: exit [kod]");
            goto done;
        }
        exit(neg ? -(int64_t)value : (int64_t)value);
    }
    char buf[PRIZMA_PATH_MAX];
    const char *path = name;
    if (!strchr(name, '/') && !strchr(name, ':')) {
        if (snprintf(buf, sizeof(buf), PRIZMA_PROGRAMS "/%s", name) >= (int)sizeof(buf)) {
            printf("%s: yol çok uzun\n", name);
            goto done;
        }
        path = buf;
    }
    /* -1 means "the console" to spawn_fds; when we run over pipes, pass our own fds instead. */
    int fds[] = { in >= 0 ? in : redirected ? 0 : -1, out >= 0 ? out : redirected ? 1 : -1, redirected ? 2 : -1 };
    int pid = spawn_fds(path, argv, fds);
    if (pid == -PRIZMA_ENOENT) printf("%s: komut bulunamadı\n", name);
    else if (pid < 0) printf("%s: başlatılamadı (%d)\n", name, pid);
    else {
        int status;
        int result = waitpid(pid, &status);
        if (result < 0) printf("%s: süreç beklenemedi (%d)\n", name, result);
        else if (status) printf("%s: çıkış durumu %d\n", name, status);
    }
done:
    if (in >= 0) close(in);
    if (out >= 0) close(out);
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
        char cwd[PRIZMA_PATH_MAX] = "?";
        getcwd(cwd, sizeof(cwd));
        printf("\x1b[96mprizma:%s$ \x1b[0m", cwd);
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
