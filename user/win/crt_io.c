/* C runtime: stdio (FILE streams, printf and scanf families, the UCRT common entry points),
 * low-level file descriptors, stat, directory search. Files are not translated: text and binary
 * mode are the same, and line ends stay "\n". */
#include "win.h"

#define F_READ 1
#define F_WRITE 2
#define F_EOF 4
#define F_ERR 8
#define F_LINE 16
#define F_UNBUF 32
#define F_OWNBUF 64
#define F_APPEND 128
#define F_STD 256
#define BUFSZ 4096

struct wfile g_iob[3] = {
    { .fd = 0, .flags = F_READ | F_STD, .unget = -1 },
    { .fd = 1, .flags = F_WRITE | F_LINE | F_STD, .unget = -1 },
    { .fd = 2, .flags = F_WRITE | F_UNBUF | F_STD, .unget = -1 },
};
#define MAX_FILES 128
static struct wfile *g_files[MAX_FILES];

static int g_errno;
int *errno_ptr(void) { return &g_errno; }
void set_errno_w(int e) { g_errno = e; }
static void set_errno_from(int64_t r) { g_errno = errno_from_prizma(r); }

/* ---- buffers ---- */
static int write_out(struct wfile *f) {
    int off = 0;
    while (off < f->len) {
        int64_t n = write(f->fd, f->buf + off, (size_t)(f->len - off));
        if (n <= 0) { f->flags |= F_ERR; f->len = 0; set_errno_from(n < 0 ? n : -PRIZMA_EIO); return -1; }
        off += (int)n;
    }
    f->len = 0;
    return 0;
}

static int ensure_buf(struct wfile *f) {
    if (f->buf) return 0;
    f->buf = malloc(BUFSZ);
    if (!f->buf) { f->flags |= F_ERR; return -1; }
    f->cap = BUFSZ;
    f->flags |= F_OWNBUF;
    return 0;
}

static int fill(struct wfile *f) {
    if (!(f->flags & F_READ)) { f->flags |= F_ERR; g_errno = W_EBADF; return -1; }
    if (f->fd == 0) { struct wfile *o = &g_iob[1]; if (o->len) write_out(o); }   /* a prompt appears before input is read */
    if (f->len > 0 && f->pos == 0 && (f->flags & F_WRITE)) write_out(f);   /* read/write stream: pending output first */
    if (ensure_buf(f)) return -1;
    int64_t n = read(f->fd, f->buf, (size_t)f->cap);
    if (n < 0) { f->flags |= F_ERR; set_errno_from(n); return -1; }
    f->pos = 0;
    f->len = (int)n;
    if (n == 0) { f->flags |= F_EOF; return -1; }
    return 0;
}

static int get_c(struct wfile *f) {
    if (f->unget >= 0) { int c = f->unget; f->unget = -1; return c; }
    if (f->pos >= f->len && fill(f)) return -1;
    return f->buf[f->pos++];
}

/* A stream used for reading after writing (or the reverse) drops what the other mode buffered. */
static void drop_read_buffer(struct wfile *f) {
    if (f->pos < f->len && (f->flags & F_READ) && f->fd >= 3) seek(f->fd, -(int64_t)(f->len - f->pos), PRIZMA_SEEK_CUR);
    f->pos = f->len = 0;
    f->unget = -1;
}

static int put_bytes(struct wfile *f, const void *data, size_t n) {
    if (!(f->flags & F_WRITE)) { f->flags |= F_ERR; g_errno = W_EBADF; return -1; }
    if ((f->flags & F_READ) && f->pos < f->len) drop_read_buffer(f);
    else if (f->flags & F_READ) f->pos = f->len = 0;
    if (f->flags & F_UNBUF) {
        const uint8_t *p = data;
        while (n) {
            int64_t w = write(f->fd, p, n);
            if (w <= 0) { f->flags |= F_ERR; set_errno_from(w < 0 ? w : -PRIZMA_EIO); return -1; }
            p += w;
            n -= (size_t)w;
        }
        return 0;
    }
    if (ensure_buf(f)) return -1;
    const uint8_t *p = data;
    while (n) {
        size_t room = (size_t)(f->cap - f->len);
        if (!room) { if (write_out(f)) return -1; continue; }
        size_t k = n < room ? n : room;
        memcpy(f->buf + f->len, p, k);
        f->len += (int)k;
        p += k;
        n -= k;
    }
    if ((f->flags & F_LINE) && memchr(data, '\n', (size_t)((const uint8_t *)p - (const uint8_t *)data)) ) return write_out(f);
    return 0;
}

void crt_flush_all(void) {
    for (int i = 1; i < 3; i++) if ((g_iob[i].flags & F_WRITE) && g_iob[i].len) write_out(&g_iob[i]);
    for (int i = 0; i < MAX_FILES; i++)
        if (g_files[i] && (g_files[i]->flags & F_WRITE) && g_files[i]->len) write_out(g_files[i]);
}

/* ---- opening and closing ---- */
static int parse_mode(const char *mode, int *flags, uint32_t *pf) {
    *flags = 0;
    *pf = 0;
    bool plus = strchr(mode, '+') != NULL;
    switch (mode[0]) {
    case 'r': *flags = F_READ | (plus ? F_WRITE : 0); *pf = PRIZMA_O_READ | (plus ? PRIZMA_O_WRITE : 0); break;
    case 'w': *flags = F_WRITE | (plus ? F_READ : 0); *pf = PRIZMA_O_WRITE | PRIZMA_O_CREATE | PRIZMA_O_TRUNC | (plus ? PRIZMA_O_READ : 0); break;
    case 'a': *flags = F_WRITE | F_APPEND | (plus ? F_READ : 0); *pf = PRIZMA_O_WRITE | PRIZMA_O_CREATE | PRIZMA_O_APPEND | (plus ? PRIZMA_O_READ : 0); break;
    default: g_errno = W_EINVAL; return -1;
    }
    return 0;
}

static struct wfile *file_attach(int fd, int flags) {
    /* MinGW's _lock_file() treats a FILE as the first half of a _FILEX: a CRITICAL_SECTION follows it. */
    struct wfile *f = calloc(1, sizeof(*f) + 48);
    int slot = -1;
    for (int i = 0; i < MAX_FILES && slot < 0; i++) if (!g_files[i]) slot = i;
    if (!f || slot < 0) { free(f); g_errno = W_EMFILE; return NULL; }
    f->fd = fd;
    f->flags = flags;
    f->unget = -1;
    g_files[slot] = f;
    return f;
}

static struct wfile *open_stream(const char *winpath, const char *mode) {
    int flags;
    uint32_t pf;
    if (parse_mode(mode, &flags, &pf)) return NULL;
    char path[PRIZMA_PATH_MAX];
    int r = path_win_to_prizma(winpath, path, sizeof(path));
    if (r < 0) { set_errno_from(r); return NULL; }
    int fd = open_flags(path, pf);
    if (fd < 0) { set_errno_from(fd); return NULL; }
    struct wfile *f = file_attach(fd, flags);
    if (!f) { close(fd); return NULL; }
    return f;
}

static int stream_flush(struct wfile *f) {
    if ((f->flags & F_WRITE) && f->len > 0 && !(f->flags & F_READ && f->pos < f->len)) return write_out(f);
    return 0;
}

static int stream_close(struct wfile *f) {
    int r = stream_flush(f);
    if (f >= g_iob && f < g_iob + 3) return r;
    if (f->fd >= 0 && close(f->fd) < 0) r = -1;
    if (f->tmpname) { unlink(f->tmpname); free(f->tmpname); }
    if (f->flags & F_OWNBUF) free(f->buf);
    for (int i = 0; i < MAX_FILES; i++) if (g_files[i] == f) g_files[i] = NULL;
    free(f);
    return r;
}

WIN(struct wfile *, fopen, (const char *path, const char *mode)) { return open_stream(path, mode); }
WIN(struct wfile *, _wfopen, (const WCHAR *path, const WCHAR *mode)) {
    char *p = w_to_u8_dup(path), *m = w_to_u8_dup(mode);
    struct wfile *f = open_stream(p, m);
    free(p);
    free(m);
    return f;
}
WIN(int, fopen_s, (struct wfile **out, const char *path, const char *mode)) {
    *out = open_stream(path, mode);
    return *out ? 0 : g_errno;
}
WIN(int, _wfopen_s, (struct wfile **out, const WCHAR *path, const WCHAR *mode)) {
    *out = w__wfopen(path, mode);
    return *out ? 0 : g_errno;
}
WIN(struct wfile *, freopen, (const char *path, const char *mode, struct wfile *f)) {
    stream_close(f);   /* standard streams keep their slot: reopening them is not supported */
    return open_stream(path, mode);
}
WIN(struct wfile *, _fdopen, (int fd, const char *mode)) {
    int flags;
    uint32_t pf;
    if (parse_mode(mode, &flags, &pf)) return NULL;
    return file_attach(fd, flags);
}
WIN_ALIAS("fdopen", _fdopen);
WIN(int, fclose, (struct wfile *f)) { return stream_close(f); }
WIN_ALIAS("_fclose_nolock", fclose);
WIN(int, fflush, (struct wfile *f)) {
    if (!f) { crt_flush_all(); return 0; }
    return stream_flush(f);
}
WIN_ALIAS("_fflush_nolock", fflush);
WIN(int, _flushall, (void)) { crt_flush_all(); return 0; }
WIN(int, _fcloseall, (void)) {
    int n = 0;
    for (int i = 0; i < MAX_FILES; i++) if (g_files[i]) { stream_close(g_files[i]); n++; }
    return n;
}

WIN(int, setvbuf, (struct wfile *f, char *buf, int mode, size_t size)) {
    (void)buf; (void)size;
    f->flags &= ~(F_LINE | F_UNBUF);
    if (mode == 4) f->flags |= F_UNBUF;          /* _IONBF */
    else if (mode == 0x40) f->flags |= F_LINE;   /* _IOLBF */
    if (f->len > 0 && (f->flags & F_WRITE)) write_out(f);
    return 0;
}
WIN(void, setbuf, (struct wfile *f, char *buf)) { w_setvbuf(f, buf, buf ? 0 : 4, BUFSZ); }

WIN(struct wfile *, __acrt_iob_func, (unsigned i)) { return i < 3 ? &g_iob[i] : NULL; }
WIN(struct wfile *, __iob_func, (void)) { return g_iob; }
WIN(int, _fileno, (struct wfile *f)) { return f->fd; }
WIN_ALIAS("fileno", _fileno);

/* ---- character and block I/O ---- */
WIN(int, fgetc, (struct wfile *f)) { return get_c(f); }
WIN_ALIAS("getc", fgetc);
WIN_ALIAS("_fgetc_nolock", fgetc);
WIN_ALIAS("_getc_nolock", fgetc);
WIN(int, getchar, (void)) { return get_c(&g_iob[0]); }
WIN(int, _fgetchar, (void)) { return get_c(&g_iob[0]); }
WIN(int, ungetc, (int c, struct wfile *f)) {
    if (c == -1 || f->unget >= 0) return -1;
    f->unget = c & 0xFF;
    f->flags &= ~F_EOF;
    return c & 0xFF;
}
WIN(int, fputc, (int c, struct wfile *f)) {
    uint8_t b = (uint8_t)c;
    return put_bytes(f, &b, 1) ? -1 : b;
}
WIN_ALIAS("putc", fputc);
WIN_ALIAS("_fputc_nolock", fputc);
WIN_ALIAS("_putc_nolock", fputc);
WIN(int, putchar, (int c)) { return w_fputc(c, &g_iob[1]); }
WIN(int, fputs, (const char *s, struct wfile *f)) { return put_bytes(f, s, strlen(s)) ? -1 : 0; }
WIN(int, puts, (const char *s)) {
    if (put_bytes(&g_iob[1], s, strlen(s))) return -1;
    return put_bytes(&g_iob[1], "\n", 1) ? -1 : 0;
}

WIN(size_t, fread, (void *buf, size_t size, size_t count, struct wfile *f)) {
    size_t total = size * count, done = 0;
    if (!size || !count) return 0;
    uint8_t *p = buf;
    while (done < total) {
        if (f->unget >= 0) { p[done++] = (uint8_t)f->unget; f->unget = -1; continue; }
        if (f->pos >= f->len) {
            if (total - done >= BUFSZ && f->fd >= 0 && !(f->flags & F_STD) && !((f->flags & F_WRITE) && f->len)) {
                /* big reads bypass the buffer */
                int64_t n = read(f->fd, p + done, total - done);
                if (n <= 0) { if (n < 0) { f->flags |= F_ERR; set_errno_from(n); } else f->flags |= F_EOF; break; }
                done += (size_t)n;
                continue;
            }
            if (fill(f)) break;
        }
        size_t k = (size_t)(f->len - f->pos);
        if (k > total - done) k = total - done;
        memcpy(p + done, f->buf + f->pos, k);
        f->pos += (int)k;
        done += k;
    }
    return done / size;
}
WIN_ALIAS("_fread_nolock", fread);

WIN(size_t, fwrite, (const void *buf, size_t size, size_t count, struct wfile *f)) {
    if (!size || !count) return 0;
    if (put_bytes(f, buf, size * count)) return 0;
    return count;
}
WIN_ALIAS("_fwrite_nolock", fwrite);

WIN(char *, fgets, (char *buf, int n, struct wfile *f)) {
    if (n <= 0) return NULL;
    int i = 0;
    while (i < n - 1) {
        int c = get_c(f);
        if (c < 0) break;
        buf[i++] = (char)c;
        if (c == '\n') break;
    }
    if (i == 0) return NULL;
    buf[i] = 0;
    return buf;
}

WIN(int, feof, (struct wfile *f)) { return (f->flags & F_EOF) != 0; }
WIN(int, ferror, (struct wfile *f)) { return (f->flags & F_ERR) != 0; }
WIN(void, clearerr, (struct wfile *f)) { f->flags &= ~(F_EOF | F_ERR); }

WIN(int, fseek, (struct wfile *f, long off, int whence)) {
    if (stream_flush(f)) return -1;
    if (whence == PRIZMA_SEEK_CUR) off -= (long)(f->len - f->pos) + (f->unget >= 0 ? 1 : 0);
    f->pos = f->len = 0;
    f->unget = -1;
    int64_t r = seek(f->fd, off, whence);
    if (r < 0) { set_errno_from(r); return -1; }
    f->flags &= ~F_EOF;
    return 0;
}
WIN(int, _fseeki64, (struct wfile *f, int64_t off, int whence)) {
    if (stream_flush(f)) return -1;
    if (whence == PRIZMA_SEEK_CUR) off -= (int64_t)(f->len - f->pos) + (f->unget >= 0 ? 1 : 0);
    f->pos = f->len = 0;
    f->unget = -1;
    int64_t r = seek(f->fd, off, whence);
    if (r < 0) { set_errno_from(r); return -1; }
    f->flags &= ~F_EOF;
    return 0;
}
WIN(int64_t, _ftelli64, (struct wfile *f)) {
    int64_t cur = seek(f->fd, 0, PRIZMA_SEEK_CUR);
    if (cur < 0) { set_errno_from(cur); return -1; }
    if (f->flags & F_READ) cur -= (f->len - f->pos) + (f->unget >= 0 ? 1 : 0);
    else cur += f->len;
    return cur;
}
WIN(long, ftell, (struct wfile *f)) { return (long)w__ftelli64(f); }
WIN(void, rewind, (struct wfile *f)) { w_fseek(f, 0, PRIZMA_SEEK_SET); f->flags &= ~F_ERR; }
WIN(int, fgetpos, (struct wfile *f, int64_t *pos)) { int64_t p = w__ftelli64(f); if (p < 0) return -1; *pos = p; return 0; }
WIN(int, fsetpos, (struct wfile *f, const int64_t *pos)) { return w__fseeki64(f, *pos, PRIZMA_SEEK_SET); }

/* ---- printf family ---- */
struct file_sink { struct wfile *f; };
static int sink_file(void *ctx, const char *s, size_t n) { return put_bytes(ctx, s, n); }

struct buf_sink { char *buf; size_t cap; size_t n; };
static int sink_buf(void *ctx, const char *s, size_t n) {
    struct buf_sink *b = ctx;
    if (b->n < b->cap) { size_t k = b->cap - b->n < n ? b->cap - b->n : n; memcpy(b->buf + b->n, s, k); }
    b->n += n;
    return 0;
}

struct grow_sink { char *buf; size_t n, cap; };
static int sink_grow(void *ctx, const char *s, size_t n) {
    struct grow_sink *g = ctx;
    if (g->n + n + 1 > g->cap) {
        size_t nc = (g->n + n + 1) * 2;
        char *nb = realloc(g->buf, nc);
        if (!nb) return -1;
        g->buf = nb;
        g->cap = nc;
    }
    memcpy(g->buf + g->n, s, n);
    g->n += n;
    g->buf[g->n] = 0;
    return 0;
}

static int do_fprintf(struct wfile *f, const char *fmt, bool wfmt, ms_va_list ap) {
    sink_t s = { sink_file, f, 0, false };
    return fmt_engine(&s, fmt, wfmt, ap);
}

/* C99 semantics (snprintf) or the old Windows ones (_snprintf: -1 when the text does not fit). */
static int do_snprintf(char *buf, size_t cap, const char *fmt, bool c99, ms_va_list ap) {
    struct buf_sink b = { buf, cap, 0 };
    sink_t s = { sink_buf, &b, 0, false };
    int total = fmt_engine(&s, fmt, false, ap);
    if (!buf || !cap) return c99 ? total : (total == 0 ? 0 : -1);
    if (c99) { buf[total < 0 ? 0 : (size_t)total < cap ? (size_t)total : cap - 1] = 0; return total; }
    if ((size_t)total < cap) { buf[total] = 0; return total; }
    if ((size_t)total == cap) return total;
    buf[cap - 1] = 0;
    return -1;
}

static int do_swprintf(WCHAR *buf, size_t cap, const WCHAR *wfmt, bool c99, ms_va_list ap) {
    char *fmt = w_to_u8_dup(wfmt);
    struct grow_sink g = { NULL, 0, 0 };
    sink_t s = { sink_grow, &g, 0, false };
    int total = fmt_engine(&s, fmt, true, ap);
    free(fmt);
    int units = g.buf ? (int)u8_to_u16(g.buf, (ptrdiff_t)g.n, NULL, 0) : 0;
    int ret = units;
    if (buf && cap) {
        size_t k = (size_t)units < cap ? (size_t)units : cap;
        if (g.buf) {
            WCHAR *tmp = malloc((size_t)units * 2 + 2);
            if (tmp) { u8_to_u16(g.buf, (ptrdiff_t)g.n, tmp, (size_t)units); memcpy(buf, tmp, k * 2); free(tmp); }
        }
        if ((size_t)units < cap) buf[units] = 0;
        else { buf[cap - 1] = 0; if (!c99 && (size_t)units > cap) ret = -1; }
    }
    free(g.buf);
    return total < 0 ? -1 : ret;
}

static int do_fwprintf(struct wfile *f, const WCHAR *wfmt, ms_va_list ap) {
    char *fmt = w_to_u8_dup(wfmt);
    int r = do_fprintf(f, fmt, true, ap);
    free(fmt);
    return r;
}

#define VA(last, expr) { ms_va_list ap; __builtin_ms_va_start(ap, last); int r_ = (expr); __builtin_ms_va_end(ap); return r_; }

WIN(int, printf, (const char *fmt, ...)) VA(fmt, do_fprintf(&g_iob[1], fmt, false, ap))
WIN(int, fprintf, (struct wfile *f, const char *fmt, ...)) VA(fmt, do_fprintf(f, fmt, false, ap))
WIN(int, vprintf, (const char *fmt, ms_va_list ap)) { return do_fprintf(&g_iob[1], fmt, false, ap); }
WIN(int, vfprintf, (struct wfile *f, const char *fmt, ms_va_list ap)) { return do_fprintf(f, fmt, false, ap); }
WIN(int, sprintf, (char *buf, const char *fmt, ...)) VA(fmt, do_snprintf(buf, (size_t)-1 >> 1, fmt, true, ap))
WIN(int, vsprintf, (char *buf, const char *fmt, ms_va_list ap)) { return do_snprintf(buf, (size_t)-1 >> 1, fmt, true, ap); }
WIN(int, _snprintf, (char *buf, size_t n, const char *fmt, ...)) VA(fmt, do_snprintf(buf, n, fmt, false, ap))
WIN(int, _vsnprintf, (char *buf, size_t n, const char *fmt, ms_va_list ap)) { return do_snprintf(buf, n, fmt, false, ap); }
WIN(int, snprintf, (char *buf, size_t n, const char *fmt, ...)) VA(fmt, do_snprintf(buf, n, fmt, true, ap))
WIN(int, vsnprintf, (char *buf, size_t n, const char *fmt, ms_va_list ap)) { return do_snprintf(buf, n, fmt, true, ap); }
WIN(int, sprintf_s, (char *buf, size_t n, const char *fmt, ...)) VA(fmt, do_snprintf(buf, n, fmt, true, ap))
WIN(int, vsprintf_s, (char *buf, size_t n, const char *fmt, ms_va_list ap)) { return do_snprintf(buf, n, fmt, true, ap); }
WIN(int, _snprintf_s, (char *buf, size_t n, size_t max, const char *fmt, ...)) { (void)max; ms_va_list ap; __builtin_ms_va_start(ap, fmt); int r = do_snprintf(buf, n, fmt, false, ap); __builtin_ms_va_end(ap); return r; }
WIN(int, _vscprintf, (const char *fmt, ms_va_list ap)) { return do_snprintf(NULL, 0, fmt, true, ap); }
WIN(int, _scprintf, (const char *fmt, ...)) VA(fmt, do_snprintf(NULL, 0, fmt, true, ap))
WIN(int, _vsprintf_l, (char *buf, const char *fmt, void *loc, ms_va_list ap)) { (void)loc; return do_snprintf(buf, (size_t)-1 >> 1, fmt, true, ap); }

/* user32's wsprintf: the same formatting, no floating point, no size limit check beyond 1024. */
WIN(int, wsprintfA, (char *buf, const char *fmt, ...)) VA(fmt, do_snprintf(buf, 1024, fmt, true, ap))
WIN(int, wvsprintfA, (char *buf, const char *fmt, ms_va_list ap)) { return do_snprintf(buf, 1024, fmt, true, ap); }
WIN(int, wsprintfW, (WCHAR *buf, const WCHAR *fmt, ...)) VA(fmt, do_swprintf(buf, 1024, fmt, true, ap))

WIN(int, wprintf, (const WCHAR *fmt, ...)) VA(fmt, do_fwprintf(&g_iob[1], fmt, ap))
WIN(int, fwprintf, (struct wfile *f, const WCHAR *fmt, ...)) VA(fmt, do_fwprintf(f, fmt, ap))
WIN(int, vwprintf, (const WCHAR *fmt, ms_va_list ap)) { return do_fwprintf(&g_iob[1], fmt, ap); }
WIN(int, vfwprintf, (struct wfile *f, const WCHAR *fmt, ms_va_list ap)) { return do_fwprintf(f, fmt, ap); }
WIN(int, swprintf, (WCHAR *buf, size_t n, const WCHAR *fmt, ...)) VA(fmt, do_swprintf(buf, n, fmt, true, ap))
WIN(int, vswprintf, (WCHAR *buf, size_t n, const WCHAR *fmt, ms_va_list ap)) { return do_swprintf(buf, n, fmt, true, ap); }
WIN(int, _snwprintf, (WCHAR *buf, size_t n, const WCHAR *fmt, ...)) VA(fmt, do_swprintf(buf, n, fmt, false, ap))
WIN(int, _vsnwprintf, (WCHAR *buf, size_t n, const WCHAR *fmt, ms_va_list ap)) { return do_swprintf(buf, n, fmt, false, ap); }
WIN(int, _vscwprintf, (const WCHAR *fmt, ms_va_list ap)) { return do_swprintf(NULL, 0, fmt, true, ap); }

/* The Universal CRT's inline wrappers in <stdio.h> end up here. Bit 1 of options: C99 snprintf. */
WIN(int, __stdio_common_vfprintf, (uint64_t opt, struct wfile *f, const char *fmt, void *loc, ms_va_list ap)) { (void)opt; (void)loc; return do_fprintf(f, fmt, false, ap); }
WIN(int, __stdio_common_vfprintf_s, (uint64_t opt, struct wfile *f, const char *fmt, void *loc, ms_va_list ap)) { (void)opt; (void)loc; return do_fprintf(f, fmt, false, ap); }
WIN(int, __stdio_common_vsprintf, (uint64_t opt, char *buf, size_t n, const char *fmt, void *loc, ms_va_list ap)) {
    (void)loc;
    return do_snprintf(buf, n, fmt, opt & 2, ap);
}
WIN(int, __stdio_common_vsprintf_s, (uint64_t opt, char *buf, size_t n, const char *fmt, void *loc, ms_va_list ap)) { (void)opt; (void)loc; return do_snprintf(buf, n, fmt, true, ap); }
WIN(int, __stdio_common_vsnprintf_s, (uint64_t opt, char *buf, size_t n, size_t max, const char *fmt, void *loc, ms_va_list ap)) { (void)opt; (void)max; (void)loc; return do_snprintf(buf, n, fmt, true, ap); }
WIN(int, __stdio_common_vfwprintf, (uint64_t opt, struct wfile *f, const WCHAR *fmt, void *loc, ms_va_list ap)) { (void)opt; (void)loc; return do_fwprintf(f, fmt, ap); }
WIN(int, __stdio_common_vswprintf, (uint64_t opt, WCHAR *buf, size_t n, const WCHAR *fmt, void *loc, ms_va_list ap)) { (void)loc; return do_swprintf(buf, n, fmt, opt & 2, ap); }
WIN(int, __stdio_common_vswprintf_s, (uint64_t opt, WCHAR *buf, size_t n, const WCHAR *fmt, void *loc, ms_va_list ap)) { (void)opt; (void)loc; return do_swprintf(buf, n, fmt, true, ap); }

/* ---- scanf family ---- */
static int file_get(void *c) { return get_c(c); }
static void file_unget(void *c, int ch) { w_ungetc(ch, c); }
struct str_src { const char *s; size_t i; };
static int str_get(void *c) { struct str_src *s = c; return s->s[s->i] ? (uint8_t)s->s[s->i++] : -1; }
static void str_unget(void *c, int ch) { struct str_src *s = c; (void)ch; if (s->i) s->i--; }

static int do_sscanf(const char *str, const char *fmt, ms_va_list ap) {
    struct str_src src = { str, 0 };
    return scan_engine(str_get, str_unget, &src, fmt, ap);
}
WIN(int, sscanf, (const char *s, const char *fmt, ...)) VA(fmt, do_sscanf(s, fmt, ap))
WIN(int, vsscanf, (const char *s, const char *fmt, ms_va_list ap)) { return do_sscanf(s, fmt, ap); }
WIN(int, fscanf, (struct wfile *f, const char *fmt, ...)) VA(fmt, scan_engine(file_get, file_unget, f, fmt, ap))
WIN(int, vfscanf, (struct wfile *f, const char *fmt, ms_va_list ap)) { return scan_engine(file_get, file_unget, f, fmt, ap); }
WIN(int, scanf, (const char *fmt, ...)) VA(fmt, scan_engine(file_get, file_unget, &g_iob[0], fmt, ap))
WIN(int, vscanf, (const char *fmt, ms_va_list ap)) { return scan_engine(file_get, file_unget, &g_iob[0], fmt, ap); }
WIN_ALIAS("sscanf_s", sscanf);
WIN_ALIAS("fscanf_s", fscanf);
WIN_ALIAS("scanf_s", scanf);
WIN(int, __stdio_common_vsscanf, (uint64_t opt, const char *buf, size_t len, const char *fmt, void *loc, ms_va_list ap)) { (void)opt; (void)len; (void)loc; return do_sscanf(buf, fmt, ap); }
WIN(int, __stdio_common_vfscanf, (uint64_t opt, struct wfile *f, const char *fmt, void *loc, ms_va_list ap)) { (void)opt; (void)loc; return scan_engine(file_get, file_unget, f, fmt, ap); }

/* ---- wide characters on streams: written and read as UTF-8 ---- */
WIN(unsigned, fputwc, (WCHAR c, struct wfile *f)) {
    char buf[4];
    size_t n = u16_to_u8(&c, 1, buf, 4);
    return put_bytes(f, buf, n) ? 0xFFFF : c;
}
WIN_ALIAS("putwc", fputwc);
WIN(unsigned, ungetwc, (unsigned c, struct wfile *f)) { return c < 0x80 ? (unsigned)w_ungetc((int)c, f) : 0xFFFF; }
WIN(unsigned, putwchar, (WCHAR c)) { return w_fputwc(c, &g_iob[1]); }
WIN(int, fputws, (const WCHAR *w, struct wfile *f)) {
    char *u = w_to_u8_dup(w);
    int r = put_bytes(f, u, strlen(u));
    free(u);
    return r ? -1 : 0;
}
WIN(int, _putws, (const WCHAR *w)) { if (w_fputws(w, &g_iob[1])) return -1; return put_bytes(&g_iob[1], "\n", 1) ? -1 : 0; }
WIN(unsigned, fgetwc, (struct wfile *f)) {
    int c = get_c(f);
    if (c < 0) return 0xFFFF;
    if (c < 0x80) return (unsigned)c;
    char buf[4] = { (char)c };
    int need = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
    for (int i = 1; i <= need; i++) { int d = get_c(f); if (d < 0) break; buf[i] = (char)d; }
    WCHAR w[2];
    u8_to_u16(buf, need + 1, w, 2);
    return w[0];
}
WIN_ALIAS("getwc", fgetwc);
WIN(unsigned, getwchar, (void)) { return w_fgetwc(&g_iob[0]); }
WIN(WCHAR *, fgetws, (WCHAR *buf, int n, struct wfile *f)) {
    int i = 0;
    while (i < n - 1) {
        unsigned c = w_fgetwc(f);
        if (c == 0xFFFF) break;
        buf[i++] = (WCHAR)c;
        if (c == '\n') break;
    }
    if (!i) return NULL;
    buf[i] = 0;
    return buf;
}
WIN(int, _setmode, (int fd, int mode)) { (void)fd; (void)mode; return 0x8000; }   /* always "binary" */

/* Streams are not shared between threads here, so locking has nothing to do. */
WIN(void, _lock_file, (struct wfile *f)) { (void)f; }
WIN(void, _unlock_file, (struct wfile *f)) { (void)f; }
/* There is no command interpreter to start. */
WIN(struct wfile *, _popen, (const char *cmd, const char *mode)) { (void)cmd; (void)mode; g_errno = W_ENOENT; return NULL; }
WIN(struct wfile *, _wpopen, (const WCHAR *cmd, const WCHAR *mode)) { (void)cmd; (void)mode; g_errno = W_ENOENT; return NULL; }
WIN(int, _pclose, (struct wfile *f)) { (void)f; g_errno = W_EBADF; return -1; }

/* ---- temporary files ---- */
static int g_tmp_counter;
WIN(char *, tmpnam, (char *buf)) {
    static char shared[32];
    if (!buf) buf = shared;
    snprintf(buf, 32, "\\s%x.%x", (unsigned)uptime() & 0xFFFF, ++g_tmp_counter);
    return buf;
}
WIN(char *, _tempnam, (const char *dir, const char *prefix)) {
    char *p = malloc(96);
    if (p) snprintf(p, 96, "%s\\%s%x.%x", dir ? dir : "T:", prefix ? prefix : "t", (unsigned)uptime() & 0xFFFF, ++g_tmp_counter);
    return p;
}
WIN(struct wfile *, tmpfile, (void)) {
    char win[48], path[PRIZMA_PATH_MAX];
    snprintf(win, sizeof(win), "T:\\wtmp%x.%x", (unsigned)uptime() & 0xFFFF, ++g_tmp_counter);
    struct wfile *f = open_stream(win, "w+");
    if (!f) return NULL;
    path_win_to_prizma(win, path, sizeof(path));
    f->tmpname = strdup_n(path);
    return f;
}

/* ---- remove, rename, perror ---- */
WIN(int, remove, (const char *path)) {
    char p[PRIZMA_PATH_MAX];
    int r = path_win_to_prizma(path, p, sizeof(p));
    struct prizma_stat st;
    if (r == 0) r = stat(p, &st);
    if (r == 0 && st.type == PRIZMA_TYPE_DIR) r = -PRIZMA_EPERM;
    if (r == 0) r = unlink(p);
    if (r < 0) { set_errno_from(r); return -1; }
    return 0;
}
WIN_ALIAS("_unlink", remove);
WIN(int, _wremove, (const WCHAR *w)) { char *a = w_to_u8_dup(w); int r = w_remove(a); free(a); return r; }
WIN_ALIAS("_wunlink", _wremove);
WIN(int, rename, (const char *from, const char *to)) {
    char a[PRIZMA_PATH_MAX], b[PRIZMA_PATH_MAX];
    int r = path_win_to_prizma(from, a, sizeof(a));
    if (r == 0) r = path_win_to_prizma(to, b, sizeof(b));
    struct prizma_stat st;
    if (r == 0 && stat(b, &st) == 0) r = -PRIZMA_EEXIST;
    if (r == 0) r = rename(a, b);
    if (r < 0) { set_errno_from(r); return -1; }
    return 0;
}
WIN(int, _wrename, (const WCHAR *a, const WCHAR *b)) { char *x = w_to_u8_dup(a), *y = w_to_u8_dup(b); int r = w_rename(x, y); free(x); free(y); return r; }

/* ---- directories and the working directory ---- */
WIN(int, _mkdir, (const char *path)) {
    char p[PRIZMA_PATH_MAX];
    int r = path_win_to_prizma(path, p, sizeof(p));
    if (r == 0) r = mkdir(p);
    if (r < 0) { set_errno_from(r); return -1; }
    return 0;
}
WIN(int, _wmkdir, (const WCHAR *w)) { char *a = w_to_u8_dup(w); int r = w__mkdir(a); free(a); return r; }
WIN(int, _rmdir, (const char *path)) {
    char p[PRIZMA_PATH_MAX];
    int r = path_win_to_prizma(path, p, sizeof(p));
    struct prizma_stat st;
    if (r == 0) r = stat(p, &st);
    if (r == 0 && st.type != PRIZMA_TYPE_DIR) r = -PRIZMA_ENOTDIR;
    if (r == 0) r = unlink(p);
    if (r < 0) { set_errno_from(r); return -1; }
    return 0;
}
WIN(int, _wrmdir, (const WCHAR *w)) { char *a = w_to_u8_dup(w); int r = w__rmdir(a); free(a); return r; }
WIN(int, _chdir, (const char *path)) {
    char p[PRIZMA_PATH_MAX];
    int r = path_win_to_prizma(path, p, sizeof(p));
    if (r == 0) r = chdir(p);
    if (r < 0) { set_errno_from(r); return -1; }
    return 0;
}
WIN(int, _wchdir, (const WCHAR *w)) { char *a = w_to_u8_dup(w); int r = w__chdir(a); free(a); return r; }
WIN(char *, _getcwd, (char *buf, int n)) {
    char cwd[PRIZMA_PATH_MAX];
    int len = win_getcwd(cwd, sizeof(cwd));
    if (!buf) { buf = malloc((size_t)(n > len + 1 ? n : len + 1)); n = len + 1; }
    if (!buf) return NULL;
    if (len + 1 > n) { g_errno = W_ERANGE; return NULL; }
    memcpy(buf, cwd, (size_t)len + 1);
    return buf;
}
WIN(WCHAR *, _wgetcwd, (WCHAR *buf, int n)) {
    char cwd[PRIZMA_PATH_MAX];
    win_getcwd(cwd, sizeof(cwd));
    size_t need = u8_to_u16(cwd, -1, NULL, 0);
    if (!buf) { buf = malloc((n > (int)need ? (size_t)n : need) * 2); n = (int)need; }
    if (!buf) return NULL;
    if ((int)need > n) { g_errno = W_ERANGE; return NULL; }
    u8_to_u16(cwd, -1, buf, need);
    return buf;
}
WIN(int, _access, (const char *path, int mode)) {
    char p[PRIZMA_PATH_MAX];
    struct prizma_stat st;
    int r = path_win_to_prizma(path, p, sizeof(p));
    if (r == 0) r = stat(p, &st);
    if (r < 0) { set_errno_from(r); return -1; }
    if ((mode & 2) && !strncmp(p, "Sistem:", 7)) { g_errno = W_EACCES; return -1; }
    return 0;
}
WIN(int, _waccess, (const WCHAR *w, int mode)) { char *a = w_to_u8_dup(w); int r = w__access(a, mode); free(a); return r; }
WIN_ALIAS("access", _access);
WIN(int, _chmod, (const char *path, int mode)) { (void)mode; return w__access(path, 0); }
WIN(int, _umask, (int m)) { return m; }
WIN(int, _getpid, (void)) { return getpid(); }
WIN_ALIAS("getpid", _getpid);

WIN(char *, _fullpath, (char *buf, const char *path, size_t n)) {
    extern DWORD MS w_GetFullPathNameA(const char *, DWORD, char *, char **);
    char tmp[PRIZMA_PATH_MAX * 2];
    DWORD len = w_GetFullPathNameA(path, sizeof(tmp), tmp, NULL);
    if (!buf) { buf = malloc(len + 1); n = len + 1; }
    if (!buf || len + 1 > n) { g_errno = W_ERANGE; return NULL; }
    memcpy(buf, tmp, len + 1);
    return buf;
}

/* ---- file descriptors ---- */
#define O_WRONLY 1
#define O_RDWR 2
#define O_APPEND 8
#define O_CREAT 0x100
#define O_TRUNC 0x200
#define O_EXCL 0x400

static int open_fd(const char *winpath, int oflag) {
    char p[PRIZMA_PATH_MAX];
    int r = path_win_to_prizma(winpath, p, sizeof(p));
    if (r < 0) { set_errno_from(r); return -1; }
    int acc = oflag & 3;
    uint32_t pf = acc == 0 ? PRIZMA_O_READ : acc == O_WRONLY ? PRIZMA_O_WRITE : PRIZMA_O_READ | PRIZMA_O_WRITE;
    if (oflag & O_APPEND) pf |= PRIZMA_O_APPEND | PRIZMA_O_WRITE;
    struct prizma_stat st;
    bool exists = stat(p, &st) == 0;
    if ((oflag & O_CREAT)) {
        if (exists && (oflag & O_EXCL)) { g_errno = W_EEXIST; return -1; }
        pf |= PRIZMA_O_CREATE;
    }
    if ((oflag & O_TRUNC)) pf |= PRIZMA_O_TRUNC | PRIZMA_O_WRITE;
    int fd = open_flags(p, pf);
    if (fd < 0) { set_errno_from(fd); return -1; }
    return fd;
}
WIN(int, _open, (const char *path, int oflag, ...)) { return open_fd(path, oflag); }
WIN_ALIAS("open", _open);
WIN(int, _sopen, (const char *path, int oflag, int shflag, ...)) { (void)shflag; return open_fd(path, oflag); }
WIN(int, _sopen_s, (int *fd, const char *path, int oflag, int shflag, int pmode)) { (void)shflag; (void)pmode; *fd = open_fd(path, oflag); return *fd < 0 ? g_errno : 0; }
WIN(int, _wopen, (const WCHAR *w, int oflag, ...)) { char *a = w_to_u8_dup(w); int r = open_fd(a, oflag); free(a); return r; }
WIN(int, _creat, (const char *path, int mode)) { (void)mode; return open_fd(path, O_WRONLY | O_CREAT | O_TRUNC); }
WIN(int, _close, (int fd)) {
    int r = close(fd);
    if (r < 0) { set_errno_from(r); return -1; }
    return 0;
}
WIN_ALIAS("close", _close);
WIN(int, _read, (int fd, void *buf, unsigned n)) {
    int64_t r = read(fd, buf, n);
    if (r < 0) { set_errno_from(r); return -1; }
    return (int)r;
}
WIN_ALIAS("read", _read);
WIN(int, _write, (int fd, const void *buf, unsigned n)) {
    if (fd == 1 || fd == 2) { struct wfile *f = &g_iob[fd]; if (f->len) write_out(f); }   /* keep order with stdio output */
    const uint8_t *p = buf;
    unsigned done = 0;
    while (done < n) {
        int64_t w = write(fd, p + done, n - done);
        if (w <= 0) { set_errno_from(w < 0 ? w : -PRIZMA_ENOSPC); return done ? (int)done : -1; }
        done += (unsigned)w;
    }
    return (int)done;
}
WIN_ALIAS("write", _write);
WIN(int64_t, _lseeki64, (int fd, int64_t off, int whence)) {
    int64_t r = seek(fd, off, whence);
    if (r < 0) { set_errno_from(r); return -1; }
    return r;
}
WIN(long, _lseek, (int fd, long off, int whence)) { return (long)w__lseeki64(fd, off, whence); }
WIN_ALIAS("lseek", _lseek);
WIN(int64_t, _telli64, (int fd)) { return w__lseeki64(fd, 0, PRIZMA_SEEK_CUR); }
WIN(long, _tell, (int fd)) { return (long)w__lseeki64(fd, 0, PRIZMA_SEEK_CUR); }
WIN(int, _eof, (int fd)) {
    int64_t cur = seek(fd, 0, PRIZMA_SEEK_CUR), end = seek(fd, 0, PRIZMA_SEEK_END);
    if (cur < 0 || end < 0) return -1;
    seek(fd, cur, PRIZMA_SEEK_SET);
    return cur >= end;
}
WIN(int, _isatty, (int fd)) { return fd >= 0 && fd < 3; }
WIN_ALIAS("isatty", _isatty);
WIN(int, _commit, (int fd)) { (void)fd; return 0; }
WIN(intptr_t, _get_osfhandle, (int fd)) { return fd < 0 ? -1 : (intptr_t)h_for_fd(fd); }
WIN(int, _open_osfhandle, (intptr_t h, int flags)) { (void)flags; int fd = h_fd((HANDLE)h); if (fd < 0) g_errno = W_EBADF; return fd; }
WIN(int, _getch, (void)) { return get_c(&g_iob[0]); }
WIN_ALIAS("_getche", _getch);
WIN(int, _kbhit, (void)) { struct prizma_pollfd p = { 0, PRIZMA_POLL_IN, 0 }; return poll(&p, 1, 0) > 0; }

/* ---- stat ---- */
static int stat_path(const char *winpath, int layout, void *out) {
    char p[PRIZMA_PATH_MAX];
    struct prizma_stat st;
    int r = path_win_to_prizma(winpath, p, sizeof(p));
    if (r == 0) r = stat(p, &st);
    if (r < 0) { set_errno_from(r); return -1; }
    bool ro = !strncmp(p, "Sistem:", 7);
    uint16_t mode = st.type == PRIZMA_TYPE_DIR ? 0x4000 | 0x1C0 : 0x8000 | (ro ? 0x124 : 0x1B6);
    uint64_t now = (uint64_t)(filetime_now() / 10000000ULL) - 11644473600ULL;
    memset(out, 0, layout == 0 ? 56 : layout == 1 ? 48 : 40);
    uint8_t *o = out;
    *(uint16_t *)(o + 6) = mode;
    *(int16_t *)(o + 8) = 1;
    if (layout == 0) {          /* struct _stat64: 64-bit size and times */
        *(uint64_t *)(o + 24) = st.size;
        *(uint64_t *)(o + 32) = *(uint64_t *)(o + 40) = *(uint64_t *)(o + 48) = now;
    } else if (layout == 1) {   /* struct _stat64i32: 32-bit size, 64-bit times */
        *(uint32_t *)(o + 20) = (uint32_t)st.size;
        *(uint64_t *)(o + 24) = *(uint64_t *)(o + 32) = *(uint64_t *)(o + 40) = now;
    } else {                    /* struct _stat32: 32-bit size and times */
        *(uint32_t *)(o + 20) = (uint32_t)st.size;
        *(uint32_t *)(o + 24) = *(uint32_t *)(o + 28) = *(uint32_t *)(o + 32) = (uint32_t)now;
    }
    return 0;
}
WIN(int, _stat64, (const char *p, void *o)) { return stat_path(p, 0, o); }
WIN(int, _stat64i32, (const char *p, void *o)) { return stat_path(p, 1, o); }
WIN(int, _stat32, (const char *p, void *o)) { return stat_path(p, 2, o); }
WIN_ALIAS("_stat", _stat32);
WIN_ALIAS("stat", _stat32);
WIN(int, _wstat64, (const WCHAR *w, void *o)) { char *a = w_to_u8_dup(w); int r = stat_path(a, 0, o); free(a); return r; }
WIN(int, _wstat64i32, (const WCHAR *w, void *o)) { char *a = w_to_u8_dup(w); int r = stat_path(a, 1, o); free(a); return r; }
WIN(int, _wstat32, (const WCHAR *w, void *o)) { char *a = w_to_u8_dup(w); int r = stat_path(a, 2, o); free(a); return r; }

static int fstat_fd(int fd, int layout, void *out) {
    int64_t cur = seek(fd, 0, PRIZMA_SEEK_CUR);
    if (cur < 0 && fd >= 3) { set_errno_from(cur); return -1; }
    uint8_t *o = out;
    memset(o, 0, layout == 0 ? 56 : layout == 1 ? 48 : 40);
    uint64_t size = 0;
    if (cur >= 0) { size = (uint64_t)seek(fd, 0, PRIZMA_SEEK_END); seek(fd, cur, PRIZMA_SEEK_SET); }
    *(uint16_t *)(o + 6) = fd < 3 ? 0x2000 : 0x8000 | 0x1B6;
    *(int16_t *)(o + 8) = 1;
    if (layout == 0) *(uint64_t *)(o + 24) = size; else *(uint32_t *)(o + 20) = (uint32_t)size;
    return 0;
}
WIN(int, _fstat64, (int fd, void *o)) { return fstat_fd(fd, 0, o); }
WIN(int, _fstat64i32, (int fd, void *o)) { return fstat_fd(fd, 1, o); }
WIN(int, _fstat32, (int fd, void *o)) { return fstat_fd(fd, 2, o); }
WIN_ALIAS("_fstat", _fstat32);
WIN_ALIAS("fstat", _fstat32);

/* ---- _findfirst / _findnext ---- */
extern HANDLE MS w_FindFirstFileA(const char *, void *);
extern BOOL MS w_FindNextFileA(HANDLE, void *);
extern BOOL MS w_FindClose(HANDLE);

static void fill_finddata(const uint8_t *w32, uint8_t *out, bool size64) {
    DWORD attr = *(const DWORD *)w32;
    uint64_t ft = *(const uint64_t *)(w32 + 20);
    uint64_t t = ft / 10000000ULL - 11644473600ULL;
    uint64_t size = ((uint64_t)*(const DWORD *)(w32 + 28) << 32) | *(const DWORD *)(w32 + 32);
    *(DWORD *)out = attr == 0x80 ? 0 : attr;
    *(uint64_t *)(out + 8) = *(uint64_t *)(out + 16) = *(uint64_t *)(out + 24) = t;
    if (size64) { *(uint64_t *)(out + 32) = size; strncpy((char *)out + 40, (const char *)w32 + 44, 259); out[299] = 0; }
    else { *(uint32_t *)(out + 32) = (uint32_t)size; strncpy((char *)out + 36, (const char *)w32 + 44, 259); out[295] = 0; }
}
static intptr_t find_first(const char *pat, uint8_t *out, bool size64) {
    uint8_t w32[320];
    HANDLE h = w_FindFirstFileA(pat, w32);
    if (h == INVALID_HANDLE_VALUE) { g_errno = W_ENOENT; return -1; }
    fill_finddata(w32, out, size64);
    return (intptr_t)h;
}
static int find_next(intptr_t h, uint8_t *out, bool size64) {
    uint8_t w32[320];
    if (!w_FindNextFileA((HANDLE)h, w32)) { g_errno = W_ENOENT; return -1; }
    fill_finddata(w32, out, size64);
    return 0;
}
WIN(intptr_t, _findfirst64i32, (const char *p, void *o)) { return find_first(p, o, false); }
WIN(intptr_t, _findfirst64, (const char *p, void *o)) { return find_first(p, o, true); }
WIN(int, _findnext64i32, (intptr_t h, void *o)) { return find_next(h, o, false); }
WIN(int, _findnext64, (intptr_t h, void *o)) { return find_next(h, o, true); }
WIN(int, _findclose, (intptr_t h)) { return w_FindClose((HANDLE)h) ? 0 : -1; }
