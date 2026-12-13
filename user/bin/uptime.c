#include <prizma.h>
#include <stdio.h>

int main(void) {
    int64_t ms = uptime();
    if (ms < 0) { printf("uptime: error %ld\n", ms); return 1; }
    printf("%ld.%03ld seconds\n", ms / 1000, ms % 1000);
    return 0;
}
