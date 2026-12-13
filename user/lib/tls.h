#pragma once
/* TLS client on a connected TCP socket (BearSSL underneath). */
#include <stddef.h>
#include <stdint.h>

struct tls;
/* Performs the handshake and verifies the certificate for host. NULL with a Turkish message in error on failure. */
struct tls *tls_connect(int fd, const char *host, char *error, size_t esize);
int64_t tls_read(struct tls *t, void *buf, size_t len);    /* 0 at the end of the stream */
int64_t tls_write(struct tls *t, const void *buf, size_t len);
void tls_free(struct tls *t);
