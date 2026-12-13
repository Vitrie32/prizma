#pragma once
/* Small helpers private to the browser engine. They are static so they cannot clash with the
 * C library layer that other programs link. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static inline int uf_lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static inline bool uf_alpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static inline bool uf_digit(int c) { return c >= '0' && c <= '9'; }
static inline bool uf_alnum(int c) { return uf_alpha(c) || uf_digit(c); }
static inline bool uf_space(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
static inline int uf_hex(int c) {
    if (uf_digit(c)) return c - '0';
    c = uf_lower(c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static inline int uf_strcasecmp(const char *a, const char *b) {
    while (*a && uf_lower((unsigned char)*a) == uf_lower((unsigned char)*b)) { a++; b++; }
    return uf_lower((unsigned char)*a) - uf_lower((unsigned char)*b);
}
static inline int uf_strncasecmp(const char *a, const char *b, size_t n) {
    for (; n; n--, a++, b++) {
        int d = uf_lower((unsigned char)*a) - uf_lower((unsigned char)*b);
        if (d || !*a) return d;
    }
    return 0;
}
static inline bool uf_prefix_i(const char *s, const char *prefix) {
    return !uf_strncasecmp(s, prefix, strlen(prefix));
}
static inline char *uf_strndup(const char *s, size_t n) {
    char *p = malloc(n + 1);
    if (!p) return NULL;
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}
static inline char *uf_strdup(const char *s) { return uf_strndup(s, strlen(s)); }
static inline const char *uf_memmem_i(const char *h, size_t hn, const char *needle, size_t nn) {
    if (!nn || hn < nn) return NULL;
    for (size_t i = 0; i + nn <= hn; i++)
        if (!uf_strncasecmp(h + i, needle, nn)) return h + i;
    return NULL;
}
static inline const char *uf_skip_space(const char *s) { while (uf_space(*s)) s++; return s; }

/* Appends UTF-8 for cp; returns bytes written (1..4). */
static inline int uf_put_utf8(char *out, uint32_t cp) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) { out[0] = (char)(0xc0 | cp >> 6); out[1] = (char)(0x80 | (cp & 63)); return 2; }
    if (cp < 0x10000) {
        out[0] = (char)(0xe0 | cp >> 12); out[1] = (char)(0x80 | ((cp >> 6) & 63));
        out[2] = (char)(0x80 | (cp & 63)); return 3;
    }
    out[0] = (char)(0xf0 | cp >> 18); out[1] = (char)(0x80 | ((cp >> 12) & 63));
    out[2] = (char)(0x80 | ((cp >> 6) & 63)); out[3] = (char)(0x80 | (cp & 63)); return 4;
}

/* Growable byte buffer. */
typedef struct Buf { char *data; size_t len, cap; } Buf;
static inline bool buf_reserve(Buf *b, size_t extra) {
    if (b->len + extra + 1 <= b->cap) return true;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < b->len + extra + 1) cap *= 2;
    char *p = realloc(b->data, cap);
    if (!p) return false;
    b->data = p;
    b->cap = cap;
    return true;
}
static inline void buf_add(Buf *b, const char *s, size_t n) {
    if (!buf_reserve(b, n) || !b->data) return;
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = 0;
}
static inline void buf_str(Buf *b, const char *s) { buf_add(b, s, strlen(s)); }
static inline void buf_ch(Buf *b, char c) { buf_add(b, &c, 1); }

/* Bump allocator: everything is released at once. */
typedef struct ArenaChunk { struct ArenaChunk *next; size_t used, cap; } ArenaChunk;
typedef struct { ArenaChunk *head; } Arena;
static inline void *arena_alloc(Arena *a, size_t n) {
    n = (n + 15) & ~(size_t)15;
    ArenaChunk *c = a->head;
    if (!c || c->used + n > c->cap) {
        size_t cap = n + sizeof(ArenaChunk) > 64 * 1024 ? n + sizeof(ArenaChunk) : 64 * 1024;
        ArenaChunk *nc = malloc(cap);
        if (!nc) return NULL;
        nc->next = a->head;
        nc->used = (sizeof(ArenaChunk) + 15) & ~(size_t)15;
        nc->cap = cap;
        a->head = c = nc;
    }
    void *p = (char *)c + c->used;
    c->used += n;
    memset(p, 0, n);
    return p;
}
static inline char *arena_strndup(Arena *a, const char *s, size_t n) {
    char *p = arena_alloc(a, n + 1);
    if (p) memcpy(p, s, n);
    return p;
}
static inline void arena_free(Arena *a) {
    while (a->head) { ArenaChunk *n = a->head->next; free(a->head); a->head = n; }
}
