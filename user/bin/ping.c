#include <prizma.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    if (argc < 2) { puts("Kullanım: ping <adres> [sayı]"); return 1; }
    int count = argc > 2 ? atoi(argv[2]) : 4;
    uint32_t ip;
    int r = resolve(argv[1], &ip);
    if (r < 0) { printf("ping: %s bulunamadı (%d)\n", argv[1], r); return 1; }
    printf("%s (%u.%u.%u.%u) adresine ping:\n", argv[1], ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
    int ok = 0;
    for (int i = 0; i < count; i++) {
        int ms = ping(ip, 3000);
        if (ms >= 0) { printf("  yanıt: %d ms\n", ms); ok++; }
        else printf("  yanıt yok\n");
        if (i + 1 < count) sleep(500);
    }
    printf("%d/%d yanıt\n", ok, count);
    return ok ? 0 : 1;
}
