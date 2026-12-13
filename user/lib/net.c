/* libnet: HTTP/1.1 client over the kernel's TCP sockets; https goes through tls.c (BearSSL).
 * Requests use "Connection: close", so a response ends when the server closes the connection. */
#include <net.h>
#include <prizma.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tls.h"

#define MAX_BODY (16u * 1024 * 1024)
#define USER_AGENT "Mozilla/5.0 (Prizma; x86_64) Ufuk/0.5"

struct url { bool https, file; char host[256]; uint16_t port; char path[1024]; };

static bool lower_prefix(const char *s, const char *p) {
    for (; *p; s++, p++) {
        char c = *s >= 'A' && *s <= 'Z' ? (char)(*s + 32) : *s;
        if (c != *p) return false;
    }
    return true;
}

static bool parse_url(const char *s, struct url *u) {
    memset(u, 0, sizeof(*u));
    if (lower_prefix(s, "https://")) { u->https = true; u->port = 443; s += 8; }
    else if (lower_prefix(s, "http://")) { u->port = 80; s += 7; }
    else { u->file = true; snprintf(u->path, sizeof(u->path), "%s", s); return true; }
    size_t h = 0;
    while (*s && *s != '/' && *s != ':' && *s != '?' && *s != '#') { if (h + 1 >= sizeof(u->host)) return false; u->host[h++] = *s++; }
    if (!h) return false;
    if (*s == ':') {
        uint64_t port = 0;
        s++;
        while (*s >= '0' && *s <= '9') port = port * 10 + (uint64_t)(*s++ - '0');
        if (!port || port > 65535) return false;
        u->port = (uint16_t)port;
    }
    size_t p = 0;
    if (*s != '/') u->path[p++] = '/';
    while (*s && *s != '#' && p + 1 < sizeof(u->path)) u->path[p++] = *s++;
    return true;
}

/* ---- transport: a plain socket or a TLS session over one ---- */

struct conn { int fd; struct tls *tls; };

static int64_t conn_write(struct conn *c, const void *buf, size_t len) {
    if (c->tls) return tls_write(c->tls, buf, len);
    size_t done = 0;
    while (done < len) {
        int64_t n = write(c->fd, (const char *)buf + done, len - done);
        if (n <= 0) return n ? n : -PRIZMA_EPIPE;
        done += (size_t)n;
    }
    return (int64_t)done;
}

static int64_t conn_read(struct conn *c, void *buf, size_t len) {
    return c->tls ? tls_read(c->tls, buf, len) : read(c->fd, buf, len);
}

static void conn_close(struct conn *c) {
    if (c->tls) tls_free(c->tls);
    if (c->fd >= 0) close(c->fd);
}

static int conn_open(const struct url *u, struct conn *c, char *error, size_t esize) {
    c->fd = -1;
    c->tls = NULL;
    uint32_t ip;
    int r = resolve(u->host, &ip);
    if (r < 0) {
        snprintf(error, esize, r == -PRIZMA_ENETDOWN ? "Ağ bağlantısı yok" : "Sunucu bulunamadı: %s", u->host);
        return r;
    }
    c->fd = socket(PRIZMA_SOCK_TCP);
    if (c->fd < 0) { snprintf(error, esize, "Bağlantı açılamadı"); return c->fd; }
    r = connect(c->fd, ip, u->port, 10000);
    if (r < 0) {
        snprintf(error, esize, r == -PRIZMA_ETIMEDOUT ? "%s yanıt vermedi" : "%s bağlantıyı reddetti", u->host);
        conn_close(c);
        return r;
    }
    if (u->https) {
        c->tls = tls_connect(c->fd, u->host, error, esize);
        if (!c->tls) { conn_close(c); return -PRIZMA_EIO; }
    }
    return 0;
}

/* ---- HTTP ---- */

static const char *header(const char *headers, const char *name) {
    size_t n = strlen(name);
    for (const char *line = headers; line && *line;) {
        if (lower_prefix(line, name) && line[n] == ':') {
            const char *v = line + n + 1;
            while (*v == ' ' || *v == '\t') v++;
            return v;
        }
        line = strchr(line, '\n');
        if (line) line++;
    }
    return NULL;
}

static void copy_value(char *out, size_t size, const char *v) {
    size_t i = 0;
    while (v && v[i] && v[i] != '\r' && v[i] != '\n' && i + 1 < size) { out[i] = v[i]; i++; }
    out[i] = 0;
}

/* Undoes chunked transfer encoding in place; returns the new length. */
static size_t dechunk(char *body, size_t len) {
    size_t in = 0, out = 0;
    while (in < len) {
        size_t size = 0;
        while (in < len && body[in] != '\r' && body[in] != '\n' && body[in] != ';') {
            char ch = body[in++];
            int d = ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1;
            if (d < 0) return out;
            size = size * 16 + (size_t)d;
        }
        while (in < len && body[in] != '\n') in++;
        in++;
        if (!size || in + size > len) {
            if (size && in < len) { memmove(body + out, body + in, len - in); out += len - in; }
            break;
        }
        memmove(body + out, body + in, size);
        out += size;
        in += size;
        if (in < len && body[in] == '\r') in++;
        if (in < len && body[in] == '\n') in++;
    }
    return out;
}

static int read_file_url(const char *path, struct fetch_result *out) {
    struct prizma_stat st;
    int r = stat(path, &st);
    if (r < 0 || st.type != PRIZMA_TYPE_FILE) {
        snprintf(out->error, sizeof(out->error), "Dosya bulunamadı: %s", path);
        return r < 0 ? r : -PRIZMA_EISDIR;
    }
    int fd = open(path);
    if (fd < 0) { snprintf(out->error, sizeof(out->error), "Dosya açılamadı"); return fd; }
    out->body = malloc(st.size + 1);
    size_t used = 0;
    int64_t n = 0;
    while (out->body && used < st.size && (n = read(fd, out->body + used, st.size - used)) > 0) used += (size_t)n;
    close(fd);
    if (!out->body) return -PRIZMA_ENOMEM;
    out->body[used] = 0;
    out->length = used;
    out->status = 200;
    size_t l = strlen(path);
    const char *type = l > 4 && !strcmp(path + l - 4, ".png") ? "image/png"
                     : (l > 4 && !strcmp(path + l - 4, ".jpg")) || (l > 5 && !strcmp(path + l - 5, ".jpeg")) ? "image/jpeg"
                     : l > 4 && !strcmp(path + l - 4, ".css") ? "text/css"
                     : (l > 5 && !strcmp(path + l - 5, ".html")) || (l > 4 && !strcmp(path + l - 4, ".htm")) ? "text/html; charset=utf-8"
                     : "text/plain; charset=utf-8";
    snprintf(out->content_type, sizeof(out->content_type), "%s", type);
    return 0;
}

static int request(const char *method, const char *url, const char *ctype, const void *body, size_t blen,
                   struct fetch_result *out, int redirects) {
    struct url u;
    snprintf(out->final_url, sizeof(out->final_url), "%s", url);
    if (!parse_url(url, &u)) { snprintf(out->error, sizeof(out->error), "Geçersiz adres"); return -PRIZMA_EINVAL; }
    if (u.file) return read_file_url(u.path, out);

    struct conn c;
    int r = conn_open(&u, &c, out->error, sizeof(out->error));
    if (r < 0) return r;
    char head[2048];
    int n = snprintf(head, sizeof(head),
                     "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: " USER_AGENT "\r\nAccept: text/html,*/*;q=0.8\r\n"
                     "Accept-Language: tr-TR,tr;q=0.9,en;q=0.7\r\nAccept-Encoding: identity\r\nConnection: close\r\n",
                     method, u.path, u.host);
    if (body) n += snprintf(head + n, sizeof(head) - (size_t)n, "Content-Type: %s\r\nContent-Length: %lu\r\n", ctype, (unsigned long)blen);
    n += snprintf(head + n, sizeof(head) - (size_t)n, "\r\n");
    if (conn_write(&c, head, (size_t)n) < 0 || (body && blen && conn_write(&c, body, blen) < 0)) {
        snprintf(out->error, sizeof(out->error), "İstek gönderilemedi");
        conn_close(&c);
        return -PRIZMA_EIO;
    }

    size_t cap = 65536, len = 0;
    char *buf = malloc(cap + 1);
    int64_t got;
    while (buf && (got = conn_read(&c, buf + len, cap - len)) > 0) {
        len += (size_t)got;
        if (len == cap) {
            if (cap >= MAX_BODY) break;
            char *more = realloc(buf, cap * 2 + 1);
            if (!more) break;
            buf = more;
            cap *= 2;
        }
    }
    conn_close(&c);
    if (!buf) return -PRIZMA_ENOMEM;
    buf[len] = 0;

    char *end = strstr(buf, "\r\n\r\n");
    if (strncmp(buf, "HTTP/", 5) || !end) {
        snprintf(out->error, sizeof(out->error), len ? "Sunucunun yanıtı anlaşılamadı" : "Sunucu boş yanıt verdi");
        free(buf);
        return -PRIZMA_EIO;
    }
    *end = 0;
    const char *sp = strchr(buf, ' ');
    out->status = sp ? atoi(sp + 1) : 0;
    const char *loc = header(buf, "location");
    if (out->status >= 300 && out->status < 400 && loc && redirects < 8) {
        char next[1024], location[1024];
        copy_value(location, sizeof(location), loc);
        url_resolve(url, location, next, sizeof(next));
        free(buf);
        /* 303 (and 301/302 after a POST, like browsers do) turn into a GET */
        bool get = out->status == 303 || ((out->status == 301 || out->status == 302) && body);
        return request(get ? "GET" : method, next, ctype, get ? NULL : body, get ? 0 : blen, out, redirects + 1);
    }
    copy_value(out->content_type, sizeof(out->content_type), header(buf, "content-type"));
    const char *te = header(buf, "transfer-encoding");
    char *payload = end + 4;
    size_t plen = len - (size_t)(payload - buf);
    if (te && lower_prefix(te, "chunked")) plen = dechunk(payload, plen);
    const char *cl = header(buf, "content-length");
    if (cl && (size_t)atoi(cl) < plen) plen = (size_t)atoi(cl);
    memmove(buf, payload, plen);
    buf[plen] = 0;
    out->body = buf;
    out->length = plen;
    return 0;
}

int net_fetch(const char *url, struct fetch_result *out) {
    memset(out, 0, sizeof(*out));
    return request("GET", url, NULL, NULL, 0, out, 0);
}

int net_post(const char *url, const char *content_type, const void *body, size_t len, struct fetch_result *out) {
    memset(out, 0, sizeof(*out));
    return request("POST", url, content_type, body ? body : "", len, out, 0);
}

void fetch_free(struct fetch_result *r) {
    free(r->body);
    r->body = NULL;
}

void url_resolve(const char *base, const char *ref, char *out, size_t size) {
    if (!ref[0]) { snprintf(out, size, "%s", base); return; }
    /* Absolute: has a scheme or a volume ("Ev:/") */
    for (const char *p = ref; *p && *p != '/' && *p != '?' && *p != '#'; p++)
        if (*p == ':') { snprintf(out, size, "%s", ref); return; }
    const char *scheme_end = strstr(base, "://");
    if (ref[0] == '/' && ref[1] == '/' && scheme_end) {
        snprintf(out, size, "%.*s:%s", (int)(scheme_end - base), base, ref);
        return;
    }
    /* origin = scheme://host[:port] (or the volume for file paths) */
    const char *host = scheme_end ? scheme_end + 3 : base;
    const char *path = host;
    if (scheme_end) while (*path && *path != '/' && *path != '?' && *path != '#') path++;
    else { const char *colon = strchr(base, ':'); path = colon ? colon + 1 : base; }
    size_t origin = (size_t)(path - base);
    if (ref[0] == '#' || ref[0] == '?') {
        size_t keep = strlen(base);
        const char *cut = strchr(base, ref[0] == '#' ? '#' : '?');
        if (ref[0] == '?' && !cut) cut = strchr(base, '#');
        if (cut) keep = (size_t)(cut - base);
        snprintf(out, size, "%.*s%s", (int)keep, base, ref);
        return;
    }
    if (ref[0] == '/') { snprintf(out, size, "%.*s%s", (int)origin, base, ref); return; }
    /* relative: directory of the base path, then remove "." and ".." segments */
    size_t dir = strlen(base);
    const char *q = strpbrk(path, "?#");
    if (q) dir = (size_t)(q - base);
    while (dir > origin && base[dir - 1] != '/') dir--;
    char tmp[2048];
    snprintf(tmp, sizeof(tmp), "%.*s%s%s", (int)(dir - origin), base + origin, dir == origin ? "/" : "", ref);
    char norm[2048];
    size_t n = 0;
    for (char *s = tmp; *s;) {
        if (*s == '?' || *s == '#') { size_t rest = strlen(s); if (n + rest < sizeof(norm)) { memcpy(norm + n, s, rest); n += rest; } break; }
        while (*s == '/') s++;
        char *seg = s;
        while (*s && *s != '/' && *s != '?' && *s != '#') s++;
        size_t l = (size_t)(s - seg);
        bool trailing = *s == '/' || !*s;
        if (l == 1 && seg[0] == '.') { if (!*s && n) norm[n++] = '/'; continue; }
        if (l == 2 && seg[0] == '.' && seg[1] == '.') { while (n && norm[n - 1] != '/') n--; if (n) n--; continue; }
        if (n + l + 2 >= sizeof(norm)) break;
        norm[n++] = '/';
        memcpy(norm + n, seg, l);
        n += l;
        if (!l && trailing) n--;
    }
    if (!n || (tmp[strlen(tmp) - 1] == '/' && norm[n - 1] != '/')) norm[n++] = '/';
    norm[n] = 0;
    snprintf(out, size, "%.*s%s", (int)origin, base, norm);
}
