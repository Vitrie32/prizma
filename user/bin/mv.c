#include <prizma.h>
#include <stdio.h>
#include <string.h>

/* mv <kaynak> <hedef>: if the target is an existing folder, the source moves into it. */
int main(int argc, char **argv) {
    if (argc != 3) { puts("Kullanım: mv <kaynak> <hedef>"); return 1; }
    char target[PRIZMA_PATH_MAX];
    struct prizma_stat st;
    snprintf(target, sizeof(target), "%s", argv[2]);
    if (stat(argv[2], &st) == 0 && st.type == PRIZMA_TYPE_DIR) {
        const char *base = argv[1];
        for (const char *p = argv[1]; *p; p++) if (*p == '/' && p[1]) base = p + 1;
        snprintf(target, sizeof(target), "%s/%s", argv[2], base);
    }
    int r = rename(argv[1], target);
    if (r < 0) { printf("mv: %s: %s\n", argv[1], strerror_tr(r)); return 1; }
    return 0;
}
