/* Stand-ins for the parts of the C library layer the host harness does not have: TLS (there is no
 * network, https fetches fail with a message) and call_on_stack (the host stack is big enough). */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

struct tls;
struct tls *tls_connect(int fd, const char *host, char *error, size_t esize) {
    (void)fd; (void)host;
    snprintf(error, esize, "TLS bu denemede yok");
    return NULL;
}
int64_t tls_read(struct tls *t, void *buf, size_t len) { (void)t; (void)buf; (void)len; return -1; }
int64_t tls_write(struct tls *t, const void *buf, size_t len) { (void)t; (void)buf; (void)len; return -1; }
void tls_free(struct tls *t) { (void)t; }

void *call_on_stack(void *stack, size_t size, void *(*fn)(void *), void *arg) { (void)stack; (void)size; return fn(arg); }
