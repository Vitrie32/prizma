/* The few operating system services the scripting layer needs. Kept apart so the QuickJS files
 * stay free of the Prizma-specific headers (the host harness builds them with the host libc). */
#include "jsio.h"
#include <prizma.h>
#include <stdlib.h>

int64_t uf_now_ms(void) { return uptime(); }

char *uf_file_read(const char *path, size_t *len) {
    struct prizma_stat st;
    if (stat(path, &st) < 0 || st.type != PRIZMA_TYPE_FILE || st.size > 4 * 1024 * 1024) return NULL;
    int fd = open(path);
    if (fd < 0) return NULL;
    char *buf = malloc(st.size + 1);
    size_t n = 0;
    while (buf && n < st.size) {
        int64_t got = read(fd, buf + n, st.size - n);
        if (got <= 0) break;
        n += (size_t)got;
    }
    close(fd);
    if (!buf) return NULL;
    buf[n] = 0;
    *len = n;
    return buf;
}

bool uf_file_write(const char *path, const char *data, size_t len) {
    int fd = open_flags(path, PRIZMA_O_WRITE | PRIZMA_O_CREATE | PRIZMA_O_TRUNC);
    if (fd < 0) return false;
    bool ok = !len || write(fd, data, len) == (int64_t)len;
    close(fd);
    return ok;
}

void uf_make_dir(const char *path) { mkdir(path); }
