#include <prizma.h>
#include <stdio.h>

int main(int argc, char **argv) {
    if (argc < 2) { puts("Kullanım: touch <dosya...>"); return 1; }
    int failed = 0;
    for (int i = 1; i < argc; i++) {
        int fd = open_flags(argv[i], PRIZMA_O_WRITE | PRIZMA_O_CREATE);
        if (fd < 0) { printf("touch: %s: %s\n", argv[i], strerror_tr(fd)); failed = 1; }
        else close(fd);
    }
    return failed;
}
