#include <prizma.h>
#include <stdio.h>
#include <string.h>

/* cp <kaynak> <hedef>: copies one file; works across file systems (e.g. /bin to /home). */
int main(int argc, char **argv) {
    if (argc != 3) { puts("Kullanım: cp <kaynak> <hedef>"); return 1; }
    char target[PRIZMA_PATH_MAX];
    struct prizma_stat st;
    snprintf(target, sizeof(target), "%s", argv[2]);
    if (stat(argv[2], &st) == 0 && st.type == PRIZMA_TYPE_DIR) {
        const char *base = argv[1];
        for (const char *p = argv[1]; *p; p++) if (*p == '/' && p[1]) base = p + 1;
        snprintf(target, sizeof(target), "%s/%s", argv[2], base);
    }
    int in = open(argv[1]);
    if (in < 0) { printf("cp: %s: %s\n", argv[1], strerror_tr(in)); return 1; }
    int out = open_flags(target, PRIZMA_O_WRITE | PRIZMA_O_CREATE | PRIZMA_O_TRUNC);
    if (out < 0) { printf("cp: %s: %s\n", target, strerror_tr(out)); close(in); return 1; }
    char buf[4096];
    int64_t n, w = 0;
    while ((n = read(in, buf, sizeof(buf))) > 0 && (w = write(out, buf, n)) == n) {}
    close(in);
    close(out);
    if (n < 0 || w < 0) { printf("cp: %s\n", strerror_tr(n < 0 ? n : w)); return 1; }
    return 0;
}
