/* Stand-ins for the parts of the C library layer the host harness does not have: TLS (there is no
 * network, https fetches fail with a message) and call_on_stack (the host stack is big enough).
 *
 * Fake web: with PZ_FAKE_WEB=dir set, http(s)://host/path is served from dir/host/path (a path that ends in
 * "/" means index.html; the query is ignored). That lets the harness replay a saved copy of a real site,
 * scripts and style sheets included. Everything else goes to the real libnet (net.c is built with its
 * entry points renamed real_net_*). */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../user/include/net.h"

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

int real_net_fetch(const char *url, struct fetch_result *out);
int real_net_post(const char *url, const char *content_type, const void *body, size_t len, struct fetch_result *out);

static int fake_web(const char *url, struct fetch_result *out) {
    const char *root = getenv("PZ_FAKE_WEB");
    const char *rest = !strncmp(url, "https://", 8) ? url + 8 : !strncmp(url, "http://", 7) ? url + 7 : NULL;
    if (!root || !rest) return 1;
    char path[2048];
    size_t n = (size_t)snprintf(path, sizeof(path), "%s/", root);
    for (const char *p = rest; *p && *p != '?' && *p != '#' && n + 80 < sizeof(path);) {
        const char *end = p;
        while (*end && *end != '/' && *end != '?' && *end != '#') end++;
        if (end - p > 120) { /* very long path parts (script bundles) are stored as a short prefix and a hash */
            uint32_t h = 2166136261u;
            for (const char *q = p; q < end; q++) h = (h ^ (unsigned char)*q) * 16777619u;
            n += (size_t)snprintf(path + n, sizeof(path) - n, "%.40s~%08x", p, h);
        } else { memcpy(path + n, p, (size_t)(end - p)); n += (size_t)(end - p); }
        p = end;
        if (*p == '/') path[n++] = *p++;
    }
    path[n] = 0;
    if (path[n - 1] == '/') snprintf(path + n, sizeof(path) - n, "index.html");
    FILE *f = fopen(path, "rb");
    if (!f) return 1;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)size + 1);
    if (!buf || fread(buf, 1, (size_t)size, f) != (size_t)size) { fclose(f); free(buf); return 1; }
    fclose(f);
    buf[size] = 0;
    memset(out, 0, sizeof(*out));
    out->status = 200;
    out->body = buf;
    out->length = (size_t)size;
    snprintf(out->final_url, sizeof(out->final_url), "%s", url);
    const char *dot = strrchr(path, '.');
    const char *type = dot && !strcmp(dot, ".css") ? "text/css" : dot && !strcmp(dot, ".js") ? "application/javascript" :
                       dot && !strcmp(dot, ".png") ? "image/png" : dot && !strcmp(dot, ".json") ? "application/json" : "text/html; charset=utf-8";
    snprintf(out->content_type, sizeof(out->content_type), "%s", type);
    return 0;
}

int net_fetch(const char *url, struct fetch_result *out) {
    return fake_web(url, out) == 0 ? 0 : real_net_fetch(url, out);
}
int net_post(const char *url, const char *content_type, const void *body, size_t len, struct fetch_result *out) {
    return real_net_post(url, content_type, body, len, out);
}
