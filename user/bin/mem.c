#include <prizma.h>
#include <stdio.h>

int main(void) {
    struct prizma_sysinfo info;
    int err = sysinfo(&info);
    if (err < 0) { printf("mem: sistem bilgisi alınamadı (%d)\n", err); return 1; }
    printf("Toplam: %lu KiB\nKullanılan:  %lu KiB\nBoş:  %lu KiB\n", info.mem_total / 1024,
           (info.mem_total - info.mem_free) / 1024, info.mem_free / 1024);
    return 0;
}
