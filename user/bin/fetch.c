/* fetch <adres> [dosya]: downloads a URL; prints it, or saves it to a file. */
#include <net.h>
#include <prizma.h>
#include <stdio.h>

int main(int argc, char **argv) {
    if (argc < 2) { puts("Kullanım: fetch <adres> [dosya]"); return 1; }
    struct fetch_result r;
    int rc = net_fetch(argv[1], &r);
    if (rc < 0) { printf("fetch: %s\n", r.error[0] ? r.error : strerror_tr(rc)); return 1; }
    if (argc > 2) {
        int fd = open_flags(argv[2], PRIZMA_O_WRITE | PRIZMA_O_CREATE | PRIZMA_O_TRUNC);
        if (fd < 0) { printf("fetch: %s: %s\n", argv[2], strerror_tr(fd)); fetch_free(&r); return 1; }
        write(fd, r.body, r.length);
        close(fd);
        printf("%s -> %s (%lu bayt, durum %d, %s)\n", r.final_url, argv[2], (unsigned long)r.length, r.status, r.content_type);
    } else {
        write_all(1, r.body, r.length);
        if (r.length && r.body[r.length - 1] != '\n') putchar('\n');
    }
    fetch_free(&r);
    return r.status >= 400;
}
