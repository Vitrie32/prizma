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

/* ---- cookies: one jar for the whole process, shared by every request and by scripts ---- */

struct cookie {
    char name[128], value[1024], domain[128], path[256];
    bool secure, httponly, host_only;
    int64_t expires;                /* uptime in ms; 0 for a session cookie */
};
enum { MAX_COOKIES = 300 };
static struct cookie jar[MAX_COOKIES];
static int njar;

static int64_t days_from_civil(int64_t y, int m, int d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

/* "Sun, 13 Dec 2026 18:00:07 GMT" or "Sun, 13-Dec-2026 18:00:07 GMT" as seconds since 1970; -1 if unreadable. */
static int64_t parse_http_date(const char *s) {
    static const char *const months[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
    const char *c = strchr(s, ',');
    c = c ? c + 1 : s;
    while (*c == ' ') c++;
    int day = 0, year = 0, month = 0, h = 0, m = 0, sec = 0;
    while (*c >= '0' && *c <= '9') day = day * 10 + (*c++ - '0');
    while (*c == ' ' || *c == '-') c++;
    for (int i = 0; i < 12; i++) if (lower_prefix(c, months[i])) month = i + 1;
    if (!month) return -1;
    c += 3;
    while (*c && !(*c >= '0' && *c <= '9')) c++;
    while (*c >= '0' && *c <= '9') year = year * 10 + (*c++ - '0');
    if (year < 70) year += 2000; else if (year < 100) year += 1900;
    while (*c == ' ') c++;
    while (*c >= '0' && *c <= '9') h = h * 10 + (*c++ - '0');
    if (*c == ':') c++;
    while (*c >= '0' && *c <= '9') m = m * 10 + (*c++ - '0');
    if (*c == ':') c++;
    while (*c >= '0' && *c <= '9') sec = sec * 10 + (*c++ - '0');
    return days_from_civil(year, month, day) * 86400 + h * 3600 + m * 60 + sec;
}

static int64_t wall_epoch(void) {
    struct prizma_time t;
    if (wall_time(&t) < 0) return -1;
    return days_from_civil(t.year, t.month, t.day) * 86400 + t.hour * 3600 + t.minute * 60 + t.second;
}

static void cookie_drop(int i) { jar[i] = jar[--njar]; }

static bool host_matches(const char *host, const char *domain, bool host_only) {
    if (!strcmp(host, domain)) return true;
    if (host_only) return false;
    size_t h = strlen(host), d = strlen(domain);
    return h > d && host[h - d - 1] == '.' && !strcmp(host + h - d, domain);
}

static bool path_matches(const char *request, const char *cookie) {
    size_t n = strlen(cookie);
    if (strncmp(request, cookie, n)) return false;
    return request[n] == 0 || cookie[n - 1] == '/' || request[n] == '/' || request[n] == '?';
}

/* now_ref: the server's idea of "now" in epoch seconds (its Date header, or our clock), so an Expires
 * date is turned into a lifetime without trusting our own clock zone. */
static void cookie_store(const struct url *u, const char *line, bool script, int64_t now_ref) {
    struct cookie c;
    memset(&c, 0, sizeof(c));
    const char *semi = strchr(line, ';');
    size_t first = semi ? (size_t)(semi - line) : strlen(line);
    const char *eq = memchr(line, '=', first);
    if (!eq) return;
    while (line < eq && *line == ' ') line++;
    size_t nl = (size_t)(eq - line), vl = first - nl - 1;
    if (!nl || nl >= sizeof(c.name) || vl >= sizeof(c.value)) return;
    memcpy(c.name, line, nl);
    memcpy(c.value, eq + 1, vl);
    while (vl && c.value[vl - 1] == ' ') c.value[--vl] = 0;
    snprintf(c.domain, sizeof(c.domain), "%s", u->host);
    c.host_only = true;
    const char *last = strrchr(u->path, '/');
    size_t dir = last ? (size_t)(last - u->path) : 0;
    if (!dir) snprintf(c.path, sizeof(c.path), "/"); else snprintf(c.path, sizeof(c.path), "%.*s", (int)dir, u->path);
    int64_t max_age = -1, expires = -1;
    for (const char *a = semi; a && *a;) {
        a++;
        while (*a == ' ') a++;
        const char *end = strchr(a, ';');
        size_t al = end ? (size_t)(end - a) : strlen(a);
        char attr[300];
        snprintf(attr, sizeof(attr), "%.*s", (int)(al < sizeof(attr) - 1 ? al : sizeof(attr) - 1), a);
        char *v = (char *)strchr(attr, '=');
        if (v) *v++ = 0;
        if (lower_prefix(attr, "domain") && v && *v) {
            if (*v == '.') v++;
            if (!host_matches(u->host, v, false)) return; /* a page cannot set cookies for another site */
            snprintf(c.domain, sizeof(c.domain), "%s", v);
            for (char *q = c.domain; *q; q++) if (*q >= 'A' && *q <= 'Z') *q = (char)(*q + 32);
            c.host_only = false;
        } else if (lower_prefix(attr, "path") && v && *v == '/') snprintf(c.path, sizeof(c.path), "%s", v);
        else if (lower_prefix(attr, "max-age") && v) max_age = atoi(v);
        else if (lower_prefix(attr, "expires") && v) expires = parse_http_date(v);
        else if (lower_prefix(attr, "secure")) c.secure = true;
        else if (lower_prefix(attr, "httponly")) c.httponly = !script;
        a = end;
    }
    if (c.secure && !u->https && script) return;
    int64_t now = uptime();
    bool remove = false;
    if (max_age >= 0) { if (max_age == 0) remove = true; else c.expires = now + max_age * 1000; }
    else if (expires >= 0 && now_ref >= 0) { if (expires <= now_ref) remove = true; else c.expires = now + (expires - now_ref) * 1000; }
    for (int i = 0; i < njar; i++)
        if (!strcmp(jar[i].name, c.name) && !strcmp(jar[i].domain, c.domain) && !strcmp(jar[i].path, c.path)) {
            if (jar[i].httponly && script) return;
            cookie_drop(i);
            break;
        }
    if (remove) return;
    if (njar == MAX_COOKIES) cookie_drop(0);
    jar[njar++] = c;
}

void net_cookie_set(const char *url, const char *set_cookie, bool from_script) {
    struct url u;
    if (!parse_url(url, &u) || u.file) return;
    cookie_store(&u, set_cookie, from_script, wall_epoch());
}

static size_t cookie_header(const struct url *u, bool script, char *out, size_t size) {
    size_t n = 0;
    int64_t now = uptime();
    out[0] = 0;
    for (int pass = 0; pass < 2; pass++) /* longer paths first, as the standard asks */
        for (int i = 0; i < njar; i++) {
            struct cookie *c = &jar[i];
            if (c->expires && c->expires <= now) { cookie_drop(i--); continue; }
            if (!host_matches(u->host, c->domain, c->host_only) || !path_matches(u->path, c->path)) continue;
            if ((c->secure && !u->https) || (script && c->httponly)) continue;
            if ((strlen(c->path) > 1) != (pass == 0)) continue;
            size_t add = strlen(c->name) + strlen(c->value) + 3;
            if (n + add >= size) continue;
            n += (size_t)snprintf(out + n, size - n, "%s%s=%s", n ? "; " : "", c->name, c->value);
        }
    return n;
}

size_t net_cookie_header(const char *url, bool for_script, char *out, size_t size) {
    struct url u;
    out[0] = 0;
    if (!parse_url(url, &u) || u.file) return 0;
    return cookie_header(&u, for_script, out, size);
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

static const char *uf_skip(const char *s) {
    while (*s == ' ' || *s == '\t') s++;
    return s;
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
    char head[6144];
    int n = snprintf(head, sizeof(head),
                     "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: " USER_AGENT "\r\nAccept: text/html,*/*;q=0.8\r\n"
                     "Accept-Language: tr-TR,tr;q=0.9,en;q=0.7\r\nAccept-Encoding: identity\r\nConnection: close\r\n",
                     method, u.path, u.host);
    char cookies[4096];
    if (cookie_header(&u, false, cookies, sizeof(cookies))) n += snprintf(head + n, sizeof(head) - (size_t)n, "Cookie: %s\r\n", cookies);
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
    {   /* Set-Cookie may appear many times; header() would only find the first */
        const char *date = header(buf, "date");
        int64_t ref = date ? parse_http_date(date) : wall_epoch();
        for (const char *line = strchr(buf, '\n'); line; line = strchr(line + 1, '\n'))
            if (lower_prefix(line + 1, "set-cookie:")) {
                char one[1400];
                copy_value(one, sizeof(one), uf_skip(line + 12));
                cookie_store(&u, one, false, ref);
            }
    }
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
