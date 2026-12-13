#include <prizma.h>
#include <stdio.h>
#include <string.h>

/* Removes files and empty folders; -r also removes folders with everything inside. */
static int remove_tree(const char *path) {
    struct prizma_stat st;
    int r = stat(path, &st);
    if (r < 0) return r;
    if (st.type == PRIZMA_TYPE_DIR) {
        struct prizma_dirent e;
        char child[PRIZMA_PATH_MAX];
        /* Always read entry 0: each removal shifts the rest down. */
        while (readdir(path, 0, &e) == 0) {
            if (snprintf(child, sizeof(child), "%s/%s", path, e.name) >= (int)sizeof(child)) return -PRIZMA_ENAMETOOLONG;
            if ((r = remove_tree(child)) < 0) return r;
        }
    }
    return unlink(path);
}

int main(int argc, char **argv) {
    bool recursive = argc > 1 && !strcmp(argv[1], "-r");
    if (argc < 2 + recursive) { puts("Kullanım: rm [-r] <dosya...>"); return 1; }
    int failed = 0;
    for (int i = 1 + recursive; i < argc; i++) {
        int r = recursive ? remove_tree(argv[i]) : unlink(argv[i]);
        if (r < 0) {
            printf("rm: %s: %s%s\n", argv[i], strerror_tr(r), r == -PRIZMA_ENOTEMPTY ? " (rm -r ile silinir)" : "");
            failed = 1;
        }
    }
    return failed;
}
