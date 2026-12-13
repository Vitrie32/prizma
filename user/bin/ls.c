#include <prizma.h>
#include <stdio.h>

int main(int argc, char **argv) {
    if (argc > 2) { puts("Kullanım: ls [yol]"); return 1; }
    const char *path = argc == 2 ? argv[1] : "/";
    struct prizma_stat info;
    int err = stat(path, &info);
    if (!err && info.type != PRIZMA_TYPE_DIR) {
        printf("%8lu  %s\n", info.size, path);
        return 0;
    }
    if (!err) {
        struct prizma_dirent entry;
        for (uint64_t i = 0; !(err = readdir(path, i, &entry)); i++)
            printf("%8lu  %s%s\n", entry.size, entry.name, entry.type == PRIZMA_TYPE_DIR ? "/" : "");
        if (err == -PRIZMA_ENOENT) return 0;
    }
    printf("ls: %s: hata %d\n", path, err);
    return 1;
}
