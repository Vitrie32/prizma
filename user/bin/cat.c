#include <prizma.h>
#include <stdio.h>

int main(int argc, char **argv) {
    if (argc < 2) { puts("Kullanım: cat <dosya...>"); return 1; }
    int failed = 0;
    char buf[1024];
    for (int i = 1; i < argc; i++) {
        int fd = open(argv[i]);
        if (fd < 0) { printf("cat: %s: açılamadı (%d)\n", argv[i], fd); failed = 1; continue; }
        int64_t n;
        while ((n = read(fd, buf, sizeof(buf))) > 0) {
            if (write_all(1, buf, n) < 0) { close(fd); return 1; }
        }
        close(fd);
        if (n < 0) { printf("cat: %s: okunamadı (%ld)\n", argv[i], n); failed = 1; }
    }
    return failed;
}
