#include <prizma.h>
#include <stdio.h>
#include <stdlib.h>

int write_all(int fd, const void *buf, size_t len) {
    const char *p = buf;
    while (len) {
        int64_t n = write(fd, p, len);
        if (n <= 0) return -1;
        p += n;
        len -= n;
    }
    return 0;
}

int putchar(int c) {
    unsigned char byte = c;
    return write_all(1, &byte, 1) < 0 ? -1 : byte;
}

int puts(const char *s) {
    if (write_all(1, s, strlen(s)) < 0) return -1;
    return putchar('\n');
}

int printf(const char *fmt, ...) {
    char local[256], *buf = local;
    va_list ap, copy;
    va_start(ap, fmt);
    va_copy(copy, ap);
    int n = vsnprintf(local, sizeof(local), fmt, copy);
    va_end(copy);
    if (n >= (int)sizeof(local)) {
        buf = malloc((size_t)n + 1);
        if (buf) vsnprintf(buf, (size_t)n + 1, fmt, ap);
    }
    va_end(ap);
    if (!buf || n < 0 || write_all(1, buf, n) < 0) n = -1;
    if (buf != local) free(buf);
    return n;
}
