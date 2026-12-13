#include <prizma.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

FILE __stdio_files[3] = { { 0 }, { 1 }, { 2 } };

int vfprintf(FILE *f, const char *fmt, va_list ap) {
    char local[256], *buf = local;
    va_list copy;
    va_copy(copy, ap);
    int n = vsnprintf(local, sizeof(local), fmt, copy);
    va_end(copy);
    if (n >= (int)sizeof(local)) {
        buf = malloc((size_t)n + 1);
        if (buf) vsnprintf(buf, (size_t)n + 1, fmt, ap);
    }
    if (!buf || n < 0 || write_all(f->fd, buf, n) < 0) n = -1;
    if (buf != local) free(buf);
    return n;
}

int vprintf(const char *fmt, va_list ap) { return vfprintf(stdout, fmt, ap); }

int fprintf(FILE *f, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vfprintf(f, fmt, ap);
    va_end(ap);
    return n;
}

int fputs(const char *s, FILE *f) { return write_all(f->fd, s, strlen(s)) < 0 ? EOF : 0; }

int fputc(int c, FILE *f) {
    unsigned char byte = c;
    return write_all(f->fd, &byte, 1) < 0 ? EOF : byte;
}

int putc(int c, FILE *f) { return fputc(c, f); }

size_t fwrite(const void *data, size_t size, size_t count, FILE *f) {
    if (!size || !count) return 0;
    return write_all(f->fd, data, size * count) < 0 ? 0 : count;
}

int fflush(FILE *f) { (void)f; return 0; }
