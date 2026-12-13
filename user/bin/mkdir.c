#include <prizma.h>
#include <stdio.h>

int main(int argc, char **argv) {
    if (argc < 2) { puts("Kullanım: mkdir <klasör...>"); return 1; }
    int failed = 0;
    for (int i = 1; i < argc; i++) {
        int r = mkdir(argv[i]);
        if (r < 0) { printf("mkdir: %s: %s\n", argv[i], strerror_tr(r)); failed = 1; }
    }
    return failed;
}
