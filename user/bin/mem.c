#include <prizma.h>
#include <stdio.h>

int main(void) {
    struct prizma_sysinfo info;
    int err = sysinfo(&info);
    if (err < 0) { printf("mem: sysinfo failed (%d)\n", err); return 1; }
    printf("Total: %lu KiB\nUsed:  %lu KiB\nFree:  %lu KiB\n", info.mem_total / 1024,
           (info.mem_total - info.mem_free) / 1024, info.mem_free / 1024);
    return 0;
}
