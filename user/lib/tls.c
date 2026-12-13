/* Placeholder until BearSSL is in: https reports a clear error. */
#include "tls.h"
#include <stdio.h>

struct tls *tls_connect(int fd, const char *host, char *error, size_t esize) {
    (void)fd; (void)host;
    snprintf(error, esize, "HTTPS henüz desteklenmiyor");
    return NULL;
}
int64_t tls_read(struct tls *t, void *buf, size_t len) { (void)t; (void)buf; (void)len; return -1; }
int64_t tls_write(struct tls *t, const void *buf, size_t len) { (void)t; (void)buf; (void)len; return -1; }
void tls_free(struct tls *t) { (void)t; }
