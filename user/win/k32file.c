/* kernel32: handles, files, directories, paths, console, pipes and child processes. */
#include "win.h"

#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define GENERIC_ALL 0x10000000u
#define FILE_APPEND_DATA 4
#define CREATE_NEW 1
#define CREATE_ALWAYS 2
#define OPEN_EXISTING 3
#define OPEN_ALWAYS 4
#define TRUNCATE_EXISTING 5
#define FILE_ATTRIBUTE_READONLY 1
#define FILE_ATTRIBUTE_DIRECTORY 0x10
#define FILE_ATTRIBUTE_NORMAL 0x80
#define INVALID_FILE_ATTRIBUTES 0xFFFFFFFFu
#define MOVEFILE_REPLACE_EXISTING 1
#define STD_INPUT_HANDLE ((DWORD)-10)
#define STD_OUTPUT_HANDLE ((DWORD)-11)
#define STD_ERROR_HANDLE ((DWORD)-12)
#define FD_NULL (-2)      /* the NUL device */
#define FD_DIR (-3)       /* a directory opened for attribute queries */

/* ---- error translation ---- */
DWORD err_from_prizma(int64_t r) {
    switch (r < 0 ? -r : r) {
    case PRIZMA_ENOENT: return ERROR_FILE_NOT_FOUND;
    case PRIZMA_ENOTDIR: return ERROR_PATH_NOT_FOUND;
    case PRIZMA_EEXIST: return ERROR_ALREADY_EXISTS;
    case PRIZMA_ENOTEMPTY: return ERROR_DIR_NOT_EMPTY;
    case PRIZMA_ENOSPC: return ERROR_DISK_FULL;
    case PRIZMA_EBADF: return ERROR_INVALID_HANDLE;
    case PRIZMA_ENOMEM: return ERROR_NOT_ENOUGH_MEMORY;
    case PRIZMA_EINVAL: return ERROR_INVALID_NAME;
    case PRIZMA_ENAMETOOLONG: return 206;   /* ERROR_FILENAME_EXCED_RANGE */
    case PRIZMA_EPIPE: return ERROR_BROKEN_PIPE;
    case PRIZMA_EMFILE: return 4;           /* ERROR_TOO_MANY_OPEN_FILES */
    case PRIZMA_ECHILD: return ERROR_INVALID_HANDLE;
    default: return ERROR_ACCESS_DENIED;    /* EROFS, EPERM, EISDIR, ... */
    }
}

int errno_from_prizma(int64_t r) {
    switch (r < 0 ? -r : r) {
    case PRIZMA_ENOENT: return W_ENOENT;
    case PRIZMA_ENOTDIR: return W_ENOTDIR;
    case PRIZMA_EEXIST: return W_EEXIST;
    case PRIZMA_ENOTEMPTY: return W_ENOTEMPTY;
    case PRIZMA_ENOSPC: return W_ENOSPC;
    case PRIZMA_EBADF: return W_EBADF;
    case PRIZMA_ENOMEM: return W_ENOMEM;
    case PRIZMA_EINVAL: return W_EINVAL;
    case PRIZMA_EMFILE: return W_EMFILE;
    case PRIZMA_EPIPE: return W_EPIPE;
    default: return W_EACCES;
    }
}

static BOOL fail(int64_t r) { set_last_error(err_from_prizma(r)); return FALSE; }

/* ---- handles ---- */
#define MAX_HANDLES 1024
static struct hobj g_handles[MAX_HANDLES];

static HANDLE slot_handle(int i) { return (HANDLE)(uintptr_t)((i + 1) * 4); }

HANDLE h_alloc(int kind) {
    for (int i = 0; i < MAX_HANDLES; i++) {
        if (g_handles[i].kind == H_FREE) {
            memset(&g_handles[i], 0, sizeof(g_handles[i]));
            g_handles[i].kind = kind;
            g_handles[i].fd = -1;
            return slot_handle(i);
        }
    }
    return NULL;
}

struct hobj *h_get(HANDLE h) {
    uintptr_t v = (uintptr_t)h;
    if (!v || v % 4 || v / 4 > MAX_HANDLES) return NULL;
    struct hobj *o = &g_handles[v / 4 - 1];
    return o->kind == H_FREE ? NULL : o;
}

void h_free(HANDLE h) {
    struct hobj *o = h_get(h);
    if (!o) return;
    free(o->dir);
    free(o->pattern);
    free(o->path);
    o->kind = H_FREE;
}

HANDLE h_for_fd(int fd) {
    for (int i = 0; i < MAX_HANDLES; i++)
        if (g_handles[i].kind == H_FILE && g_handles[i].fd == fd && g_handles[i].is_std == (fd < 3)) return slot_handle(i);
    HANDLE h = h_alloc(H_FILE);
    struct hobj *o = h_get(h);
    if (!o) return INVALID_HANDLE_VALUE;
    o->fd = fd;
    o->is_std = fd < 3;
    o->oflags = fd == 0 ? PRIZMA_O_READ : fd < 3 ? PRIZMA_O_WRITE : PRIZMA_O_READ | PRIZMA_O_WRITE;
    return h;
}

int h_fd(HANDLE h) {
    struct hobj *o = h_get(h);
    return o && o->kind == H_FILE ? o->fd : -1;
}

/* ---- paths ---- */
static const struct { char letter; const char *volume; } g_drives[] = {
    { 'C', "Ev:" }, { 'S', "Sistem:" }, { 'T', "Geçici:" },
};

static bool is_sep(char c) { return c == '/' || c == '\\'; }
static bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

int path_win_to_prizma(const char *in, char *out, size_t cap) {
    if (is_sep(in[0]) && is_sep(in[1]) && (in[2] == '?' || in[2] == '.') && is_sep(in[3])) in += 4;   /* \\?\ and \\.\ */
    else if (!strncmp(in, "\\??\\", 4)) in += 4;
    char vol[16] = "";
    const char *rest = in;
    if (is_alpha(in[0]) && in[1] == ':') {
        size_t i = 0;
        while (i < sizeof(g_drives) / sizeof(g_drives[0]) && (g_drives[i].letter | 0x20) != (in[0] | 0x20)) i++;
        if (i == sizeof(g_drives) / sizeof(g_drives[0])) return -PRIZMA_ENOENT;
        strncpy(vol, g_drives[i].volume, sizeof(vol) - 1);
        rest = in + 2;
        if (!is_sep(*rest)) {
            /* "C:name" is relative to that drive's working directory: ours if we are on it. */
            char cwd[PRIZMA_PATH_MAX];
            if (getcwd(cwd, sizeof(cwd)) > 0 && !strncmp(cwd, vol, strlen(vol))) vol[0] = 0;
        }
    } else {
        /* A native Prizma volume ("Ev:/x"): a ':' after at least two characters, before any separator. */
        const char *p = in;
        while (*p && !is_sep(*p) && *p != ':') p++;
        if (*p == ':' && p - in >= 2) {
            size_t n = (size_t)(p - in + 1);
            if (n >= sizeof(vol)) return -PRIZMA_ENAMETOOLONG;
            memcpy(vol, in, n);
            vol[n] = 0;
            rest = p + 1;
        }
    }
    size_t o = 0;
    for (const char *v = vol; *v; v++) {
        if (o + 1 >= cap) return -PRIZMA_ENAMETOOLONG;
        out[o++] = *v;
    }
    bool last_sep = false;
    if (vol[0] && !is_sep(*rest)) { if (o + 1 >= cap) return -PRIZMA_ENAMETOOLONG; out[o++] = '/'; last_sep = true; }
    for (; *rest; rest++) {
        char c = *rest == '\\' ? '/' : *rest;
        if (c == '/' && last_sep) continue;     /* collapse "//" */
        last_sep = c == '/';
        if (o + 1 >= cap) return -PRIZMA_ENAMETOOLONG;
        out[o++] = c;
    }
    if (o > 1 && out[o - 1] == '/' && out[o - 2] != ':') o--;   /* no trailing slash except a volume root */
    out[o] = 0;
    return 0;
}

void path_prizma_to_win(const char *in, char *out, size_t cap) {
    size_t o = 0;
    const char *rest = in;
    const char *colon = strchr(in, ':');
    if (colon && colon - in >= 2) {
        size_t vlen = (size_t)(colon - in + 1);
        char letter = 0;
        for (size_t i = 0; i < sizeof(g_drives) / sizeof(g_drives[0]); i++)
            if (strlen(g_drives[i].volume) == vlen && !memcmp(g_drives[i].volume, in, vlen)) letter = g_drives[i].letter;
        if (letter) { if (o + 2 < cap) { out[o++] = letter; out[o++] = ':'; } }
        else for (size_t i = 0; i < vlen && o + 1 < cap; i++) out[o++] = in[i];
        rest = colon + 1;
    }
    for (; *rest && o + 1 < cap; rest++) out[o++] = *rest == '/' ? '\\' : *rest;
    if (o && out[o - 1] == ':' && o + 1 < cap) out[o++] = '\\';
    out[o] = 0;
}

int win_getcwd(char *out, size_t cap) {
    char cwd[PRIZMA_PATH_MAX];
    if (getcwd(cwd, sizeof(cwd)) <= 0) strcpy_n(cwd, "Ev:/");
    path_prizma_to_win(cwd, out, cap);
    return (int)strlen(out);
}

/* Windows path (UTF-8) -> Prizma path; special device names are handled by callers. */
static int conv(const char *win, char *out) {
    if (!win || !win[0]) return -PRIZMA_ENOENT;
    return path_win_to_prizma(win, out, PRIZMA_PATH_MAX);
}

#define WIDE_PATH(name, w) \
    char name[PRIZMA_PATH_MAX * 3]; \
    if (!(w)) name[0] = 0; else { u16_to_u8((w), -1, name, sizeof(name)); name[sizeof(name) - 1] = 0; }

static bool is_dir(const char *p) {
    struct prizma_stat st;
    return stat(p, &st) == 0 && st.type == PRIZMA_TYPE_DIR;
}

/* Fixed timestamp source: Prizma does not store file times, so files report the current time. */
static void put_filetime(uint32_t *ft) {
    uint64_t t = filetime_now();
    ft[0] = (uint32_t)t;
    ft[1] = (uint32_t)(t >> 32);
}

/* ---- CreateFile and friends ---- */
static bool ieq_n(const char *a, const char *b) {
    for (;; a++, b++) {
        char x = *a | (is_alpha(*a) ? 0x20 : 0), y = *b | (is_alpha(*b) ? 0x20 : 0);
        if (x != y) return false;
        if (!*a) return true;
    }
}

static HANDLE open_file(const char *winpath, DWORD access, DWORD disp, DWORD flags) {
    if (ieq_n(winpath, "CONOUT$")) return h_for_fd(1);
    if (ieq_n(winpath, "CONIN$")) return h_for_fd(0);
    if (ieq_n(winpath, "NUL") || ieq_n(winpath, "\\\\.\\NUL")) {
        HANDLE h = h_alloc(H_FILE);
        struct hobj *o = h_get(h);
        if (!o) { set_last_error(ERROR_NOT_ENOUGH_MEMORY); return INVALID_HANDLE_VALUE; }
        o->fd = FD_NULL;
        return h;
    }
    char path[PRIZMA_PATH_MAX];
    int r = conv(winpath, path);
    if (r < 0) { set_last_error(err_from_prizma(r)); return INVALID_HANDLE_VALUE; }
    struct prizma_stat st;
    bool exists = stat(path, &st) == 0;
    if (exists && st.type == PRIZMA_TYPE_DIR) {
        HANDLE h = (flags & 0x02000000) ? h_alloc(H_FILE) : NULL;   /* FILE_FLAG_BACKUP_SEMANTICS */
        struct hobj *o = h_get(h);
        if (!o) { set_last_error(ERROR_ACCESS_DENIED); return INVALID_HANDLE_VALUE; }
        o->fd = FD_DIR;
        return h;
    }
    bool want_read = access & (GENERIC_READ | GENERIC_ALL | 1);
    bool want_write = access & (GENERIC_WRITE | GENERIC_ALL | 2);
    bool want_append = (access & FILE_APPEND_DATA) && !(access & (GENERIC_WRITE | 2));
    if (!want_read && !want_write && !want_append) want_read = true;
    uint32_t pf = 0;
    if (want_read) pf |= PRIZMA_O_READ;
    if (want_write) pf |= PRIZMA_O_WRITE;
    if (want_append) pf |= PRIZMA_O_APPEND;
    switch (disp) {
    case CREATE_NEW:
        if (exists) { set_last_error(ERROR_FILE_EXISTS); return INVALID_HANDLE_VALUE; }
        pf |= PRIZMA_O_CREATE | PRIZMA_O_WRITE;
        break;
    case CREATE_ALWAYS: pf |= PRIZMA_O_CREATE | PRIZMA_O_TRUNC | PRIZMA_O_WRITE; break;
    case OPEN_EXISTING: break;
    case OPEN_ALWAYS: pf |= PRIZMA_O_CREATE; break;
    case TRUNCATE_EXISTING: pf |= PRIZMA_O_TRUNC | PRIZMA_O_WRITE; break;
    default: set_last_error(ERROR_INVALID_PARAMETER); return INVALID_HANDLE_VALUE;
    }
    if (!exists && disp != CREATE_NEW && disp != CREATE_ALWAYS && disp != OPEN_ALWAYS) {
        set_last_error(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    int fd = open_flags(path, pf);
    if (fd < 0) { set_last_error(err_from_prizma(fd)); return INVALID_HANDLE_VALUE; }
    HANDLE h = h_alloc(H_FILE);
    struct hobj *o = h_get(h);
    if (!o) { close(fd); set_last_error(ERROR_NOT_ENOUGH_MEMORY); return INVALID_HANDLE_VALUE; }
    o->fd = fd;
    o->oflags = pf;
    o->path = strdup_n(path);
    /* Windows reports whether CREATE_ALWAYS / OPEN_ALWAYS found an existing file. */
    set_last_error(exists && (disp == CREATE_ALWAYS || disp == OPEN_ALWAYS) ? ERROR_ALREADY_EXISTS : 0);
    return h;
}

WIN(HANDLE, CreateFileA, (const char *name, DWORD access, DWORD share, void *sa, DWORD disp, DWORD flags, HANDLE tmpl)) {
    (void)share; (void)sa; (void)tmpl;
    return open_file(name, access, disp, flags);
}

WIN(HANDLE, CreateFileW, (const WCHAR *name, DWORD access, DWORD share, void *sa, DWORD disp, DWORD flags, HANDLE tmpl)) {
    (void)share; (void)sa; (void)tmpl;
    WIDE_PATH(p, name);
    return open_file(p, access, disp, flags);
}

/* Windows has one close for every kind of handle. */
WIN(BOOL, CloseHandle, (HANDLE h)) {
    struct hobj *o = h_get(h);
    if (!o) { set_last_error(ERROR_INVALID_HANDLE); return FALSE; }
    if (o->kind == H_FILE && !o->is_std && o->fd >= 0) {
        bool shared = false;
        for (int i = 0; i < MAX_HANDLES; i++)
            if (&g_handles[i] != o && g_handles[i].kind == H_FILE && g_handles[i].fd == o->fd) shared = true;
        if (!shared) close(o->fd);
    }
    if (o->is_std) return TRUE;
    h_free(h);
    return TRUE;
}

WIN(BOOL, DuplicateHandle, (HANDLE sp, HANDLE h, HANDLE tp, HANDLE *out, DWORD access, BOOL inherit, DWORD opts)) {
    (void)sp; (void)tp; (void)access; (void)inherit; (void)opts;
    struct hobj *o = h_get(h);
    if (!o) {
        if ((intptr_t)h < 0) { *out = h; return TRUE; }   /* pseudo handles stay pseudo */
        set_last_error(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    HANDLE n = h_alloc(o->kind);
    struct hobj *d = h_get(n);
    if (!d) { set_last_error(ERROR_NOT_ENOUGH_MEMORY); return FALSE; }
    *d = *o;
    d->is_std = false;
    d->path = o->path ? strdup_n(o->path) : NULL;
    d->dir = o->dir ? strdup_n(o->dir) : NULL;
    d->pattern = o->pattern ? strdup_n(o->pattern) : NULL;
    *out = n;
    return TRUE;
}

WIN(BOOL, SetHandleInformation, (HANDLE h, DWORD mask, DWORD flags)) { (void)h; (void)mask; (void)flags; return TRUE; }
WIN(BOOL, GetHandleInformation, (HANDLE h, DWORD *flags)) { (void)h; *flags = 0; return TRUE; }

WIN(HANDLE, GetStdHandle, (DWORD which)) {
    int fd = which == STD_INPUT_HANDLE ? 0 : which == STD_OUTPUT_HANDLE ? 1 : which == STD_ERROR_HANDLE ? 2 : -1;
    if (fd < 0) { set_last_error(ERROR_INVALID_HANDLE); return INVALID_HANDLE_VALUE; }
    return h_for_fd(fd);
}
WIN(BOOL, SetStdHandle, (DWORD which, HANDLE h)) { (void)which; (void)h; return TRUE; }

WIN(DWORD, GetFileType, (HANDLE h)) {
    struct hobj *o = h_get(h);
    if (!o || o->kind != H_FILE) { set_last_error(ERROR_INVALID_HANDLE); return 0; }
    if (o->fd < 3 && o->fd >= 0 && o->is_std) return 2;     /* FILE_TYPE_CHAR: console or redirected, programs cannot tell the difference here */
    if (o->fd == FD_NULL) return 2;
    return o->pipe ? 3 : 1;
}

/* ---- reading and writing ---- */
static bool write_fd(int fd, const void *buf, size_t len, DWORD *written) {
    const uint8_t *p = buf;
    size_t done = 0;
    while (done < len) {
        int64_t n = write(fd, p + done, len - done);
        if (n <= 0) { *written = (DWORD)done; set_last_error(n < 0 ? err_from_prizma(n) : ERROR_BROKEN_PIPE); return false; }
        done += (size_t)n;
    }
    *written = (DWORD)done;
    return true;
}

WIN(BOOL, WriteFile, (HANDLE h, const void *buf, DWORD n, DWORD *written, void *ov)) {
    (void)ov;
    DWORD dummy;
    if (!written) written = &dummy;
    struct hobj *o = h_get(h);
    if (!o || o->kind != H_FILE || o->fd == FD_DIR) { *written = 0; set_last_error(ERROR_INVALID_HANDLE); return FALSE; }
    if (o->fd == FD_NULL) { *written = n; return TRUE; }
    return write_fd(o->fd, buf, n, written);
}

static BOOL read_h(HANDLE h, void *buf, DWORD n, DWORD *got) {
    DWORD dummy;
    if (!got) got = &dummy;
    *got = 0;
    struct hobj *o = h_get(h);
    if (!o || o->kind != H_FILE || o->fd == FD_DIR) { set_last_error(ERROR_INVALID_HANDLE); return FALSE; }
    if (o->fd == FD_NULL || n == 0) return TRUE;
    /* Console and pipes return what is there; files are filled until the end. */
    bool stream = (o->is_std && o->fd < 3) || o->pipe;
    uint8_t *p = buf;
    size_t done = 0;
    while (done < n) {
        int64_t r = read(o->fd, p + done, n - done);
        if (r < 0) { set_last_error(r == -PRIZMA_EPIPE ? ERROR_BROKEN_PIPE : err_from_prizma(r)); *got = (DWORD)done; return done ? TRUE : FALSE; }
        if (r == 0) break;
        done += (size_t)r;
        if (stream) break;
    }
    *got = (DWORD)done;
    return TRUE;
}

WIN(BOOL, ReadFile, (HANDLE h, void *buf, DWORD n, DWORD *got, void *ov)) { (void)ov; return read_h(h, buf, n, got); }

WIN(BOOL, WriteConsoleA, (HANDLE h, const void *buf, DWORD n, DWORD *written, void *res)) { (void)res; return w_WriteFile(h, buf, n, written, NULL); }

WIN(BOOL, WriteConsoleW, (HANDLE h, const WCHAR *w, DWORD n, DWORD *written, void *res)) {
    (void)res;
    size_t need = u16_to_u8(w, n, NULL, 0);
    char *buf = malloc(need + 1);
    if (!buf) { set_last_error(ERROR_NOT_ENOUGH_MEMORY); return FALSE; }
    u16_to_u8(w, n, buf, need);
    DWORD bytes;
    BOOL ok = w_WriteFile(h, buf, (DWORD)need, &bytes, NULL);
    free(buf);
    if (written) *written = ok ? n : 0;
    return ok;
}

/* A console line ends in "\r\n" for Windows programs; the kernel's console says "\n". */
static void console_crlf(char *buf, DWORD *got, DWORD cap) {
    if (*got && *got < cap && buf[*got - 1] == '\n' && (*got < 2 || buf[*got - 2] != '\r')) {
        buf[*got] = '\n';
        buf[*got - 1] = '\r';
        (*got)++;
    }
}

WIN(BOOL, ReadConsoleA, (HANDLE h, void *buf, DWORD n, DWORD *got, void *ctl)) {
    (void)ctl;
    DWORD dummy;
    if (!got) got = &dummy;
    if (!n) { *got = 0; return TRUE; }
    BOOL ok = read_h(h, buf, n - 1 ? n - 1 : 1, got);       /* one byte of room for the carriage return */
    if (ok && n > 1) console_crlf(buf, got, n);
    return ok;
}

WIN(BOOL, ReadConsoleW, (HANDLE h, WCHAR *w, DWORD n, DWORD *got, void *ctl)) {
    (void)ctl;
    /* Read at most n-1 bytes: they never expand to more than n-1 UTF-16 units, which leaves room for the
     * carriage return. A character cut in half at the end is rare for line input and is replaced. */
    DWORD dummy;
    if (!got) got = &dummy;
    if (n < 2) { *got = 0; return TRUE; }
    char *tmp = malloc(n + 2);
    if (!tmp) { set_last_error(ERROR_NOT_ENOUGH_MEMORY); return FALSE; }
    DWORD bytes;
    BOOL ok = read_h(h, tmp, n - 1, &bytes);
    if (ok) {
        console_crlf(tmp, &bytes, n + 2);
        *got = (DWORD)u8_to_u16(tmp, bytes, w, n);
    } else *got = 0;
    free(tmp);
    return ok;
}

WIN(BOOL, FlushFileBuffers, (HANDLE h)) { return h_get(h) != NULL; }

WIN(DWORD, SetFilePointer, (HANDLE h, LONG lo, LONG *hi, DWORD how)) {
    struct hobj *o = h_get(h);
    if (!o || o->kind != H_FILE || o->fd < 0) { set_last_error(ERROR_INVALID_HANDLE); return 0xFFFFFFFFu; }
    int64_t off = hi ? ((int64_t)*hi << 32) | (uint32_t)lo : lo;
    int64_t r = seek(o->fd, off, (int)how);
    if (r < 0) { set_last_error(err_from_prizma(r)); return 0xFFFFFFFFu; }
    if (hi) *hi = (LONG)(r >> 32);
    return (DWORD)r;
}

WIN(BOOL, SetFilePointerEx, (HANDLE h, LONGLONG off, LONGLONG *newpos, DWORD how)) {
    struct hobj *o = h_get(h);
    if (!o || o->kind != H_FILE || o->fd < 0) { set_last_error(ERROR_INVALID_HANDLE); return FALSE; }
    int64_t r = seek(o->fd, off, (int)how);
    if (r < 0) return fail(r);
    if (newpos) *newpos = r;
    return TRUE;
}

static int64_t size_of_fd(int fd) {
    int64_t cur = seek(fd, 0, PRIZMA_SEEK_CUR);
    if (cur < 0) return cur;
    int64_t end = seek(fd, 0, PRIZMA_SEEK_END);
    seek(fd, cur, PRIZMA_SEEK_SET);
    return end;
}

WIN(BOOL, GetFileSizeEx, (HANDLE h, LONGLONG *size)) {
    struct hobj *o = h_get(h);
    if (!o || o->kind != H_FILE || o->fd < 0) { set_last_error(ERROR_INVALID_HANDLE); return FALSE; }
    int64_t n = size_of_fd(o->fd);
    if (n < 0) return fail(n);
    *size = n;
    return TRUE;
}

WIN(DWORD, GetFileSize, (HANDLE h, DWORD *hi)) {
    LONGLONG n;
    if (!w_GetFileSizeEx(h, &n)) return 0xFFFFFFFFu;
    if (hi) *hi = (DWORD)(n >> 32);
    return (DWORD)n;
}

/* Truncation has no system call: only "empty the file" works, by reopening it with O_TRUNC. */
WIN(BOOL, SetEndOfFile, (HANDLE h)) {
    struct hobj *o = h_get(h);
    if (!o || o->kind != H_FILE || o->fd < 0 || !o->path) { set_last_error(ERROR_INVALID_HANDLE); return FALSE; }
    int64_t pos = seek(o->fd, 0, PRIZMA_SEEK_CUR), size = size_of_fd(o->fd);
    if (pos == size) return TRUE;
    if (pos != 0) { set_last_error(ERROR_NOT_SUPPORTED); return FALSE; }
    int nfd = open_flags(o->path, (o->oflags & ~(uint32_t)PRIZMA_O_CREATE) | PRIZMA_O_TRUNC | PRIZMA_O_WRITE);
    if (nfd < 0) return fail(nfd);
    close(o->fd);
    o->fd = nfd;
    return TRUE;
}

WIN(BOOL, GetFileInformationByHandle, (HANDLE h, uint32_t *info)) {
    struct hobj *o = h_get(h);
    if (!o || o->kind != H_FILE) { set_last_error(ERROR_INVALID_HANDLE); return FALSE; }
    memset(info, 0, 52);
    int64_t n = o->fd >= 0 ? size_of_fd(o->fd) : 0;
    info[0] = o->fd == FD_DIR ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    put_filetime(info + 1);
    put_filetime(info + 3);
    put_filetime(info + 5);
    info[7] = 0x50525A4D;                 /* volume serial */
    info[8] = (uint32_t)((uint64_t)n >> 32);
    info[9] = (uint32_t)n;
    info[10] = 1;                         /* links */
    return TRUE;
}

WIN(BOOL, GetFileTime, (HANDLE h, uint32_t *c, uint32_t *a, uint32_t *w)) {
    if (!h_get(h)) { set_last_error(ERROR_INVALID_HANDLE); return FALSE; }
    if (c) put_filetime(c);
    if (a) put_filetime(a);
    if (w) put_filetime(w);
    return TRUE;
}
WIN(BOOL, SetFileTime, (HANDLE h, const void *c, const void *a, const void *w)) { (void)c; (void)a; (void)w; return h_get(h) != NULL; }

/* ---- attributes, directories, deletion ---- */
static DWORD attrs_of(const char *winpath, uint64_t *size) {
    char path[PRIZMA_PATH_MAX];
    int r = conv(winpath, path);
    if (r < 0) { set_last_error(err_from_prizma(r)); return INVALID_FILE_ATTRIBUTES; }
    struct prizma_stat st;
    r = stat(path, &st);
    if (r < 0) { set_last_error(err_from_prizma(r)); return INVALID_FILE_ATTRIBUTES; }
    if (size) *size = st.size;
    DWORD a = st.type == PRIZMA_TYPE_DIR ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    if (!strncmp(path, "Sistem:", 7)) a |= FILE_ATTRIBUTE_READONLY;
    return a;
}

WIN(DWORD, GetFileAttributesA, (const char *p)) { return attrs_of(p, NULL); }
WIN(DWORD, GetFileAttributesW, (const WCHAR *w)) { WIDE_PATH(p, w); return attrs_of(p, NULL); }

static BOOL attr_ex(const char *p, int level, uint32_t *d) {
    (void)level;
    uint64_t size = 0;
    DWORD a = attrs_of(p, &size);
    if (a == INVALID_FILE_ATTRIBUTES) return FALSE;
    d[0] = a;
    put_filetime(d + 1);
    put_filetime(d + 3);
    put_filetime(d + 5);
    d[7] = (uint32_t)(size >> 32);
    d[8] = (uint32_t)size;
    return TRUE;
}
WIN(BOOL, GetFileAttributesExA, (const char *p, int level, uint32_t *d)) { return attr_ex(p, level, d); }
WIN(BOOL, GetFileAttributesExW, (const WCHAR *w, int level, uint32_t *d)) { WIDE_PATH(p, w); return attr_ex(p, level, d); }

WIN(BOOL, SetFileAttributesA, (const char *p, DWORD a)) { (void)a; return attrs_of(p, NULL) != INVALID_FILE_ATTRIBUTES; }
WIN(BOOL, SetFileAttributesW, (const WCHAR *w, DWORD a)) { (void)a; WIDE_PATH(p, w); return attrs_of(p, NULL) != INVALID_FILE_ATTRIBUTES; }

static BOOL make_dir(const char *winpath) {
    char path[PRIZMA_PATH_MAX];
    int r = conv(winpath, path);
    if (r == 0) r = mkdir(path);
    return r < 0 ? fail(r) : TRUE;
}
WIN(BOOL, CreateDirectoryA, (const char *p, void *sa)) { (void)sa; return make_dir(p); }
WIN(BOOL, CreateDirectoryW, (const WCHAR *w, void *sa)) { (void)sa; WIDE_PATH(p, w); return make_dir(p); }

static BOOL remove_entry(const char *winpath, bool want_dir) {
    char path[PRIZMA_PATH_MAX];
    int r = conv(winpath, path);
    if (r < 0) return fail(r);
    struct prizma_stat st;
    r = stat(path, &st);
    if (r < 0) return fail(r);
    if ((st.type == PRIZMA_TYPE_DIR) != want_dir) { set_last_error(want_dir ? 267 /* ERROR_DIRECTORY */ : ERROR_ACCESS_DENIED); return FALSE; }
    r = unlink(path);
    return r < 0 ? fail(r) : TRUE;
}
WIN(BOOL, DeleteFileA, (const char *p)) { return remove_entry(p, false); }
WIN(BOOL, DeleteFileW, (const WCHAR *w)) { WIDE_PATH(p, w); return remove_entry(p, false); }
WIN(BOOL, RemoveDirectoryA, (const char *p)) { return remove_entry(p, true); }
WIN(BOOL, RemoveDirectoryW, (const WCHAR *w)) { WIDE_PATH(p, w); return remove_entry(p, true); }

static BOOL copy_data(const char *from, const char *to, bool fail_if_exists) {
    struct prizma_stat st;
    if (fail_if_exists && stat(to, &st) == 0) { set_last_error(ERROR_FILE_EXISTS); return FALSE; }
    int in = open(from);
    if (in < 0) return fail(in);
    int out = open_flags(to, PRIZMA_O_WRITE | PRIZMA_O_CREATE | PRIZMA_O_TRUNC);
    if (out < 0) { close(in); return fail(out); }
    char buf[512];
    BOOL ok = TRUE;
    for (int64_t n; (n = read(in, buf, sizeof(buf))) > 0;) {
        DWORD wrote;
        if (!write_fd(out, buf, (size_t)n, &wrote)) { set_last_error(ERROR_DISK_FULL); ok = FALSE; break; }
    }
    close(in);
    close(out);
    return ok;
}

static BOOL copy_file(const char *a, const char *b, BOOL fail_if_exists) {
    char from[PRIZMA_PATH_MAX], to[PRIZMA_PATH_MAX];
    int r = conv(a, from);
    if (r == 0) r = conv(b, to);
    if (r < 0) return fail(r);
    return copy_data(from, to, fail_if_exists);
}
WIN(BOOL, CopyFileA, (const char *a, const char *b, BOOL fie)) { return copy_file(a, b, fie); }
WIN(BOOL, CopyFileW, (const WCHAR *a, const WCHAR *b, BOOL fie)) { WIDE_PATH(x, a); WIDE_PATH(y, b); return copy_file(x, y, fie); }

static BOOL move_file(const char *a, const char *b, DWORD flags) {
    char from[PRIZMA_PATH_MAX], to[PRIZMA_PATH_MAX];
    int r = conv(a, from);
    if (r == 0) r = conv(b, to);
    if (r < 0) return fail(r);
    struct prizma_stat st;
    if (stat(to, &st) == 0) {
        if (!(flags & MOVEFILE_REPLACE_EXISTING) || st.type == PRIZMA_TYPE_DIR) { set_last_error(ERROR_ALREADY_EXISTS); return FALSE; }
        r = unlink(to);
        if (r < 0) return fail(r);
    }
    r = rename(from, to);
    if (r == -PRIZMA_EXDEV && !is_dir(from)) {      /* another volume: copy, then delete */
        if (!copy_data(from, to, false)) return FALSE;
        r = unlink(from);
    }
    return r < 0 ? fail(r) : TRUE;
}
WIN(BOOL, MoveFileA, (const char *a, const char *b)) { return move_file(a, b, 0); }
WIN(BOOL, MoveFileW, (const WCHAR *a, const WCHAR *b)) { WIDE_PATH(x, a); WIDE_PATH(y, b); return move_file(x, y, 0); }
WIN(BOOL, MoveFileExA, (const char *a, const char *b, DWORD f)) { return move_file(a, b, f); }
WIN(BOOL, MoveFileExW, (const WCHAR *a, const WCHAR *b, DWORD f)) { WIDE_PATH(x, a); WIDE_PATH(y, b); return move_file(x, y, f); }

/* ---- working directory and full paths ---- */
WIN(DWORD, GetCurrentDirectoryA, (DWORD n, char *buf)) {
    char cwd[PRIZMA_PATH_MAX];
    int len = win_getcwd(cwd, sizeof(cwd));
    if ((DWORD)len + 1 > n) return (DWORD)len + 1;
    memcpy(buf, cwd, (size_t)len + 1);
    return (DWORD)len;
}

WIN(DWORD, GetCurrentDirectoryW, (DWORD n, WCHAR *buf)) {
    char cwd[PRIZMA_PATH_MAX];
    win_getcwd(cwd, sizeof(cwd));
    size_t need = u8_to_u16(cwd, -1, NULL, 0);
    if (need > n) return (DWORD)need;
    u8_to_u16(cwd, -1, buf, n);
    return (DWORD)need - 1;
}

static BOOL set_cwd(const char *winpath) {
    char path[PRIZMA_PATH_MAX];
    int r = conv(winpath, path);
    if (r == 0) r = chdir(path);
    return r < 0 ? fail(r) : TRUE;
}
WIN(BOOL, SetCurrentDirectoryA, (const char *p)) { return set_cwd(p); }
WIN(BOOL, SetCurrentDirectoryW, (const WCHAR *w)) { WIDE_PATH(p, w); return set_cwd(p); }

/* Absolute, normalized Windows path (no "." or ".." components). Returns the length. */
static size_t full_path(const char *in, char *out, size_t cap, size_t *file_part) {
    char tmp[PRIZMA_PATH_MAX * 2];
    if (is_alpha(in[0]) && in[1] == ':' && is_sep(in[2])) {
        snprintf(tmp, sizeof(tmp), "%s", in);
    } else {
        char cwd[PRIZMA_PATH_MAX];
        win_getcwd(cwd, sizeof(cwd));
        if (is_sep(in[0])) snprintf(tmp, sizeof(tmp), "%c:%s", cwd[0], in);
        else if (is_alpha(in[0]) && in[1] == ':') snprintf(tmp, sizeof(tmp), "%c:\\%s", in[0], in + 2);
        else snprintf(tmp, sizeof(tmp), "%s\\%s", cwd, in);
    }
    /* tmp is "X:\..." (or a native "Vol:\...") here: normalize the part after the first separator. */
    char *root_end = (char *)strchr(tmp, ':');
    char *rest = root_end ? root_end + 1 : tmp;
    size_t o = 0;
    char *comps[64];
    int nc = 0;
    for (char *p = rest; *p;) {
        while (is_sep(*p)) p++;
        char *start = p;
        while (*p && !is_sep(*p)) p++;
        size_t l = (size_t)(p - start);
        if (!l) continue;
        if (l == 1 && start[0] == '.') continue;
        if (l == 2 && start[0] == '.' && start[1] == '.') { if (nc) nc--; continue; }
        if (nc < 64) { comps[nc++] = start; start[l] = 0; if (*p) p++; continue; }
    }
    size_t root = (size_t)(rest - tmp);
    for (size_t i = 0; i < root && o + 1 < cap; i++) out[o++] = tmp[i];
    if (!nc && o + 1 < cap) out[o++] = '\\';
    *file_part = 0;
    for (int i = 0; i < nc; i++) {
        if (o + 1 < cap) out[o++] = '\\';
        *file_part = o;
        for (const char *c = comps[i]; *c && o + 1 < cap; c++) out[o++] = *c;
    }
    out[o < cap ? o : cap - 1] = 0;
    return o;
}

WIN(DWORD, GetFullPathNameA, (const char *name, DWORD n, char *buf, char **part)) {
    char full[PRIZMA_PATH_MAX * 2];
    size_t fp;
    size_t len = full_path(name, full, sizeof(full), &fp);
    if (len + 1 > n) return (DWORD)len + 1;
    memcpy(buf, full, len + 1);
    if (part) *part = fp ? buf + fp + 1 : NULL;
    return (DWORD)len;
}

WIN(DWORD, GetFullPathNameW, (const WCHAR *name, DWORD n, WCHAR *buf, WCHAR **part)) {
    WIDE_PATH(in, name);
    char full[PRIZMA_PATH_MAX * 2];
    size_t fp;
    size_t len = full_path(in, full, sizeof(full), &fp);
    size_t need = u8_to_u16(full, -1, NULL, 0);
    if (need > n) return (DWORD)need;
    u8_to_u16(full, -1, buf, n);
    if (part) {
        *part = NULL;
        if (fp) *part = buf + u8_to_u16(full, (ptrdiff_t)fp + 1, NULL, 0);
    }
    (void)len;
    return (DWORD)need - 1;
}

WIN(DWORD, GetLongPathNameA, (const char *p, char *buf, DWORD n)) {
    size_t l = strlen(p);
    if (l + 1 > n) return (DWORD)l + 1;
    memcpy(buf, p, l + 1);
    return (DWORD)l;
}
WIN_ALIAS("GetShortPathNameA", GetLongPathNameA);
WIN(DWORD, GetLongPathNameW, (const WCHAR *p, WCHAR *buf, DWORD n)) {
    size_t l = wlen(p);
    if (l + 1 > n) return (DWORD)l + 1;
    memcpy(buf, p, (l + 1) * 2);
    return (DWORD)l;
}
WIN_ALIAS("GetShortPathNameW", GetLongPathNameW);

WIN(DWORD, GetModuleFileNameA, (void *mod, char *buf, DWORD n)) {
    (void)mod;
    size_t l = strlen(g_image_path_win);
    if (!n) return 0;
    size_t c = l < n - 1 ? l : n - 1;
    memcpy(buf, g_image_path_win, c);
    buf[c] = 0;
    if (c < l) set_last_error(ERROR_INSUFFICIENT_BUFFER);
    return (DWORD)c;
}

WIN(DWORD, GetModuleFileNameW, (void *mod, WCHAR *buf, DWORD n)) {
    (void)mod;
    WCHAR *w = u8_to_w_dup(g_image_path_win);
    size_t l = wlen(w);
    if (!n) { free(w); return 0; }
    size_t c = l < n - 1 ? l : n - 1;
    memcpy(buf, w, c * 2);
    buf[c] = 0;
    free(w);
    if (c < l) set_last_error(ERROR_INSUFFICIENT_BUFFER);
    return (DWORD)c;
}

WIN(DWORD, GetTempPathA, (DWORD n, char *buf)) {
    if (n < 4) return 4;
    strcpy_n(buf, "T:\\");
    return 3;
}
WIN(DWORD, GetTempPathW, (DWORD n, WCHAR *buf)) {
    if (n < 4) return 4;
    buf[0] = 'T'; buf[1] = ':'; buf[2] = '\\'; buf[3] = 0;
    return 3;
}

static UINT temp_name(const char *dir, const char *prefix, UINT unique, char *out, size_t cap) {
    static UINT counter;
    UINT id = unique ? unique : (UINT)(uptime() & 0xFFFF) + ++counter;
    char sep = dir[0] && is_sep(dir[strlen(dir) - 1]) ? 0 : '\\';
    snprintf(out, cap, "%s%s%.3s%X.tmp", dir, sep ? "\\" : "", prefix, id & 0xFFFF);
    if (!unique) {
        HANDLE h = open_file(out, GENERIC_WRITE, CREATE_NEW, 0);
        if (h == INVALID_HANDLE_VALUE) return 0;
        w_CloseHandle(h);
    }
    return id & 0xFFFF;
}
WIN(UINT, GetTempFileNameA, (const char *dir, const char *prefix, UINT unique, char *out)) { return temp_name(dir, prefix, unique, out, 260); }
WIN(UINT, GetTempFileNameW, (const WCHAR *dir, const WCHAR *prefix, UINT unique, WCHAR *out)) {
    WIDE_PATH(d, dir);
    WIDE_PATH(p, prefix);
    char buf[PRIZMA_PATH_MAX * 3];
    UINT r = temp_name(d, p, unique, buf, sizeof(buf));
    u8_to_u16(buf, -1, out, 260);
    return r;
}

WIN(UINT, GetDriveTypeA, (const char *root)) { (void)root; return 3; }
WIN(UINT, GetDriveTypeW, (const WCHAR *root)) { (void)root; return 3; }
WIN(DWORD, GetLogicalDrives, (void)) { return (1u << 2) | (1u << 18) | (1u << 19); }
WIN(BOOL, GetDiskFreeSpaceExA, (const char *dir, uint64_t *avail, uint64_t *total, uint64_t *free_)) {
    (void)dir;
    struct prizma_sysinfo si;
    sysinfo(&si);
    if (avail) *avail = 1ULL << 30;
    if (total) *total = 64ULL << 20;
    if (free_) *free_ = 1ULL << 30;
    return TRUE;
}
WIN(BOOL, GetDiskFreeSpaceExW, (const WCHAR *dir, uint64_t *avail, uint64_t *total, uint64_t *free_)) { (void)dir; return w_GetDiskFreeSpaceExA(NULL, avail, total, free_); }

/* ---- directory listing ---- */
static bool wild_match(const char *pat, const char *name) {
    for (; *pat; pat++, name++) {
        if (*pat == '*') {
            while (pat[1] == '*') pat++;
            if (!pat[1]) return true;
            for (const char *n = name;; n++) { if (wild_match(pat + 1, n)) return true; if (!*n) return false; }
        }
        if (!*name) return false;
        if (*pat != '?' && ((*pat | (is_alpha(*pat) ? 0x20 : 0)) != (*name | (is_alpha(*name) ? 0x20 : 0)))) return false;
    }
    return !*name;
}

/* Fills a WIN32_FIND_DATA with the next match; false at the end. wide selects the W layout. */
static bool find_next(struct hobj *o, void *data, bool wide) {
    for (;;) {
        struct prizma_dirent de;
        const char *name;
        uint32_t type, size_lo = 0, size_hi = 0;
        if (o->index == 0) { name = "."; type = PRIZMA_TYPE_DIR; }
        else if (o->index == 1) { name = ".."; type = PRIZMA_TYPE_DIR; }
        else {
            if (readdir(o->dir, o->index - 2, &de) < 0) return false;
            name = de.name;
            type = de.type;
            size_lo = (uint32_t)de.size;
            size_hi = (uint32_t)(de.size >> 32);
        }
        o->index++;
        if (!wild_match(o->pattern, name)) continue;
        uint32_t *d = data;
        memset(data, 0, wide ? 592 : 320);
        d[0] = type == PRIZMA_TYPE_DIR ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
        put_filetime(d + 1);
        put_filetime(d + 3);
        put_filetime(d + 5);
        d[7] = size_hi;
        d[8] = size_lo;
        if (wide) u8_to_u16(name, -1, (WCHAR *)((char *)data + 44), 260);
        else { strncpy((char *)data + 44, name, 259); }
        return true;
    }
}

static HANDLE find_first(const char *winpattern, void *data, bool wide) {
    size_t len = strlen(winpattern);
    size_t cut = len;
    while (cut && !is_sep(winpattern[cut - 1]) && winpattern[cut - 1] != ':') cut--;
    char dirpart[PRIZMA_PATH_MAX * 2];
    snprintf(dirpart, sizeof(dirpart), "%.*s", (int)cut, winpattern);
    const char *pat = winpattern + cut;
    char dir[PRIZMA_PATH_MAX];
    int r = conv(cut ? dirpart : ".", dir);
    if (r < 0) { set_last_error(ERROR_PATH_NOT_FOUND); return INVALID_HANDLE_VALUE; }
    if (!*pat) { set_last_error(ERROR_FILE_NOT_FOUND); return INVALID_HANDLE_VALUE; }
    if (!is_dir(dir)) { set_last_error(ERROR_PATH_NOT_FOUND); return INVALID_HANDLE_VALUE; }
    HANDLE h = h_alloc(H_FIND);
    struct hobj *o = h_get(h);
    if (!o) { set_last_error(ERROR_NOT_ENOUGH_MEMORY); return INVALID_HANDLE_VALUE; }
    o->dir = strdup_n(dir);
    o->pattern = strdup_n(!strcmp(pat, "*.*") ? "*" : pat);
    if (!find_next(o, data, wide)) {
        h_free(h);
        set_last_error(ERROR_FILE_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    return h;
}

WIN(HANDLE, FindFirstFileA, (const char *p, void *d)) { return find_first(p, d, false); }
WIN(HANDLE, FindFirstFileW, (const WCHAR *w, void *d)) { WIDE_PATH(p, w); return find_first(p, d, true); }
WIN(HANDLE, FindFirstFileExA, (const char *p, int lvl, void *d, int op, void *f, DWORD fl)) { (void)lvl; (void)op; (void)f; (void)fl; return find_first(p, d, false); }
WIN(HANDLE, FindFirstFileExW, (const WCHAR *w, int lvl, void *d, int op, void *f, DWORD fl)) { (void)lvl; (void)op; (void)f; (void)fl; WIDE_PATH(p, w); return find_first(p, d, true); }

static BOOL find_next_h(HANDLE h, void *d, bool wide) {
    struct hobj *o = h_get(h);
    if (!o || o->kind != H_FIND) { set_last_error(ERROR_INVALID_HANDLE); return FALSE; }
    if (!find_next(o, d, wide)) { set_last_error(ERROR_NO_MORE_FILES); return FALSE; }
    return TRUE;
}
WIN(BOOL, FindNextFileA, (HANDLE h, void *d)) { return find_next_h(h, d, false); }
WIN(BOOL, FindNextFileW, (HANDLE h, void *d)) { return find_next_h(h, d, true); }
WIN(BOOL, FindClose, (HANDLE h)) {
    struct hobj *o = h_get(h);
    if (!o || o->kind != H_FIND) { set_last_error(ERROR_INVALID_HANDLE); return FALSE; }
    h_free(h);
    return TRUE;
}

/* ---- pipes ---- */
WIN(BOOL, CreatePipe, (HANDLE *r, HANDLE *w, void *sa, DWORD size)) {
    (void)sa; (void)size;
    int fds[2];
    int rc = pipe(fds);
    if (rc < 0) return fail(rc);
    HANDLE hr = h_alloc(H_FILE), hw = h_alloc(H_FILE);
    struct hobj *or = h_get(hr), *ow = h_get(hw);
    if (!or || !ow) { close(fds[0]); close(fds[1]); h_free(hr); h_free(hw); set_last_error(ERROR_NOT_ENOUGH_MEMORY); return FALSE; }
    or->fd = fds[0]; or->pipe = true; or->oflags = PRIZMA_O_READ;
    ow->fd = fds[1]; ow->pipe = true; ow->oflags = PRIZMA_O_WRITE;
    *r = hr;
    *w = hw;
    return TRUE;
}

WIN(BOOL, PeekNamedPipe, (HANDLE h, void *buf, DWORD n, DWORD *got, DWORD *avail, DWORD *left)) {
    (void)buf; (void)n;
    struct hobj *o = h_get(h);
    if (!o || o->kind != H_FILE) { set_last_error(ERROR_INVALID_HANDLE); return FALSE; }
    struct prizma_pollfd p = { o->fd, PRIZMA_POLL_IN, 0 };
    int r = poll(&p, 1, 0);
    if (got) *got = 0;
    if (avail) *avail = r > 0 ? 1 : 0;   /* the kernel can tell whether data is there, not how much */
    if (left) *left = 0;
    return TRUE;
}

/* ---- console ---- */
static bool is_console_h(HANDLE h) { struct hobj *o = h_get(h); return o && o->kind == H_FILE && o->is_std; }

WIN(BOOL, GetConsoleMode, (HANDLE h, DWORD *mode)) {
    if (!is_console_h(h)) { set_last_error(ERROR_INVALID_HANDLE); return FALSE; }
    *mode = h_fd(h) == 0 ? 0x1F : 0x3;
    return TRUE;
}
WIN(BOOL, SetConsoleMode, (HANDLE h, DWORD mode)) { (void)mode; return is_console_h(h); }
WIN(UINT, GetConsoleCP, (void)) { return 65001; }
WIN(UINT, GetConsoleOutputCP, (void)) { return 65001; }
WIN(BOOL, SetConsoleCP, (UINT cp)) { (void)cp; return TRUE; }
WIN(BOOL, SetConsoleOutputCP, (UINT cp)) { (void)cp; return TRUE; }
WIN(void *, GetConsoleWindow, (void)) { return NULL; }
WIN(BOOL, SetConsoleTitleA, (const char *t)) { (void)t; return TRUE; }
WIN(BOOL, SetConsoleTitleW, (const WCHAR *t)) { (void)t; return TRUE; }
WIN(BOOL, SetConsoleCtrlHandler, (void *fn, BOOL add)) { (void)fn; (void)add; return TRUE; }
WIN(BOOL, FlushConsoleInputBuffer, (HANDLE h)) { (void)h; return TRUE; }
WIN(BOOL, GetNumberOfConsoleInputEvents, (HANDLE h, DWORD *n)) { (void)h; *n = 0; return TRUE; }

static WORD g_attr = 7;

WIN(BOOL, GetConsoleScreenBufferInfo, (HANDLE h, uint16_t *info)) {
    if (!is_console_h(h)) { set_last_error(ERROR_INVALID_HANDLE); return FALSE; }
    memset(info, 0, 22);
    info[0] = 80; info[1] = 25;      /* dwSize */
    info[4] = g_attr;
    info[7] = 79; info[8] = 24;      /* srWindow right, bottom */
    info[9] = 80; info[10] = 25;     /* dwMaximumWindowSize */
    return TRUE;
}

/* Windows colour bits are BGR, ANSI's are RGB. */
WIN(BOOL, SetConsoleTextAttribute, (HANDLE h, WORD attr)) {
    if (!is_console_h(h)) { set_last_error(ERROR_INVALID_HANDLE); return FALSE; }
    g_attr = attr;
    static const int map[8] = { 0, 4, 2, 6, 1, 5, 3, 7 };
    int fg = map[attr & 7], bg = map[(attr >> 4) & 7];
    char seq[40];
    int n = snprintf(seq, sizeof(seq), "\x1b[0;%d;%dm", (attr & 8 ? 90 : 30) + fg, (attr & 0x80 ? 100 : 40) + bg);
    DWORD w;
    write_fd(h_fd(h), seq, (size_t)n, &w);
    return TRUE;
}

WIN(BOOL, SetConsoleCursorPosition, (HANDLE h, uint32_t pos)) {
    if (!is_console_h(h)) return FALSE;
    char seq[24];
    int n = snprintf(seq, sizeof(seq), "\x1b[%d;%dH", (int)(pos >> 16) + 1, (int)(pos & 0xFFFF) + 1);
    DWORD w;
    write_fd(h_fd(h), seq, (size_t)n, &w);
    return TRUE;
}

/* ---- child processes ---- */
/* The Windows command line rules: backslashes only count before a quote. Returns argc; *out is
 * one malloc'd block of pointers followed by the strings. */
int parse_cmdline(const char *cmd, char ***out) {
    size_t len = strlen(cmd);
    char **argv = malloc((len / 2 + 2) * sizeof(char *) + len + 2);
    char *buf = (char *)(argv + len / 2 + 2);
    int argc = 0;
    const char *p = cmd;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        argv[argc++] = buf;
        bool inq = false;
        while (*p && (inq || (*p != ' ' && *p != '\t'))) {
            size_t bs = 0;
            while (*p == '\\') { bs++; p++; }
            if (*p == '"') {
                for (size_t i = 0; i < bs / 2; i++) *buf++ = '\\';
                if (bs % 2) *buf++ = '"';
                else if (inq && p[1] == '"') { *buf++ = '"'; p++; }
                else inq = !inq;
                p++;
            } else {
                for (size_t i = 0; i < bs; i++) *buf++ = '\\';
                if (*p) *buf++ = *p++;
            }
        }
        *buf++ = 0;
    }
    argv[argc] = NULL;
    *out = argv;
    return argc;
}

/* shell32's CommandLineToArgvW: one block, the pointers first, as LocalAlloc'd memory. */
WIN(WCHAR **, CommandLineToArgvW, (const WCHAR *w, int *argc)) {
    char *cmd = w_to_u8_dup(*w ? w : g_cmdlinew);
    char **av;
    int n = parse_cmdline(cmd, &av);
    size_t bytes = ((size_t)n + 1) * sizeof(WCHAR *);
    for (int i = 0; i < n; i++) bytes += u8_to_u16(av[i], -1, NULL, 0) * 2;
    WCHAR **out = malloc(bytes);
    if (out) {
        WCHAR *p = (WCHAR *)(out + n + 1);
        for (int i = 0; i < n; i++) { out[i] = p; p += u8_to_u16(av[i], -1, p, 0x7FFFFFFF); }
        out[n] = NULL;
        if (argc) *argc = n;
    } else set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    free(av);
    free(cmd);
    return out;
}

/* Finds the program to start: as given, with ".exe", then in the system programs folder. */
static bool find_program(const char *name, char *out) {
    char try[PRIZMA_PATH_MAX];
    struct prizma_stat st;
    const char *base = strrchr(name, '\\');
    const char *slash = strrchr(name, '/');
    if (slash > base) base = slash;
    base = base ? base + 1 : name;
    bool has_dir = base != name;
    bool has_ext = strchr(base, '.') != NULL;
    for (int pass = 0; pass < 4; pass++) {
        const char *suffix = (pass & 1) ? ".exe" : "";
        if (pass & 1 && has_ext) continue;
        if (pass >= 2 && has_dir) break;
        char cand[PRIZMA_PATH_MAX];
        if (pass < 2) snprintf(cand, sizeof(cand), "%s%s", name, suffix);
        else snprintf(cand, sizeof(cand), "S:\\Programlar\\%s%s", name, suffix);
        if (conv(cand, try) < 0) continue;
        if (stat(try, &st) == 0 && st.type == PRIZMA_TYPE_FILE) { strcpy_n(out, try); return true; }
    }
    return false;
}

static BOOL create_process(const char *app, const char *cmdline, uint8_t *startup, uint8_t *pi) {
    char **av;
    int ac = parse_cmdline(cmdline && *cmdline ? cmdline : app ? app : "", &av);
    const char *prog = app ? app : (ac ? av[0] : NULL);
    char path[PRIZMA_PATH_MAX];
    if (!prog || !find_program(prog, path)) { free(av); set_last_error(ERROR_FILE_NOT_FOUND); return FALSE; }
    /* Arguments longer than the kernel accepts would be cut silently: refuse instead. */
    for (int i = 0; i < ac; i++) if (strlen(av[i]) > 127) { free(av); set_last_error(206); return FALSE; }
    int fds[3] = { 0, 1, 2 };     /* children share our standard streams unless told otherwise */
    if (startup && (*(DWORD *)(startup + 60) & 0x100)) {      /* STARTF_USESTDHANDLES */
        for (int i = 0; i < 3; i++) {
            int fd = h_fd(*(HANDLE *)(startup + 80 + i * 8));
            if (fd >= 0) fds[i] = fd;
        }
    }
    int pid = spawn_fds(path, (const char *const *)av, fds);
    free(av);
    if (pid < 0) return fail(pid);
    HANDLE hp = h_alloc(H_PROC), ht = h_alloc(H_THREAD);
    struct hobj *o = h_get(hp);
    if (!o) { set_last_error(ERROR_NOT_ENOUGH_MEMORY); return FALSE; }
    o->pid = pid;
    if (pi) {
        *(HANDLE *)pi = hp;
        *(HANDLE *)(pi + 8) = ht;
        *(DWORD *)(pi + 16) = (DWORD)pid;
        *(DWORD *)(pi + 20) = (DWORD)pid;
    }
    return TRUE;
}

WIN(BOOL, CreateProcessA, (const char *app, char *cmd, void *pa, void *ta, BOOL inh, DWORD fl, void *env, const char *cwd, void *si, void *pi)) {
    (void)pa; (void)ta; (void)inh; (void)fl; (void)env; (void)cwd;
    return create_process(app, cmd, si, pi);
}

WIN(BOOL, CreateProcessW, (const WCHAR *app, WCHAR *cmd, void *pa, void *ta, BOOL inh, DWORD fl, void *env, const WCHAR *cwd, void *si, void *pi)) {
    (void)pa; (void)ta; (void)inh; (void)fl; (void)env; (void)cwd;
    char *a = app ? w_to_u8_dup(app) : NULL, *c = cmd ? w_to_u8_dup(cmd) : NULL;
    BOOL r = create_process(a, c, si, pi);
    free(a);
    free(c);
    return r;
}

static void reap(struct hobj *o) {
    if (o->done) return;
    int status = 0;
    int r = waitpid(o->pid, &status);
    o->exit_code = r < 0 ? 1 : (DWORD)status;
    o->done = true;
}

static bool proc_exited(int pid) {
    struct prizma_procinfo list[64];
    int64_t n = proclist(list, 64);
    for (int64_t i = 0; i < n; i++)
        if ((int)list[i].pid == pid) return list[i].state == PRIZMA_PROC_ZOMBIE;
    return true;
}

#define WAIT_OBJECT_0 0
#define WAIT_TIMEOUT 0x102
#define WAIT_FAILED 0xFFFFFFFFu
#define STILL_ACTIVE 259

WIN(DWORD, WaitForSingleObject, (HANDLE h, DWORD ms)) {
    struct hobj *o = h_get(h);
    if (!o) { set_last_error(ERROR_INVALID_HANDLE); return WAIT_FAILED; }
    if (o->kind == H_PROC) {
        if (ms != 0xFFFFFFFFu && !o->done) {
            int64_t until = uptime() + ms;
            while (!proc_exited(o->pid)) {
                if (uptime() >= until) return WAIT_TIMEOUT;
                sleep(5);
            }
        }
        reap(o);
        return WAIT_OBJECT_0;
    }
    if (o->kind == H_EVENT && !o->done) {
        if (ms) sleep(ms == 0xFFFFFFFFu ? 0 : ms);
        return WAIT_TIMEOUT;
    }
    return WAIT_OBJECT_0;
}

WIN(DWORD, WaitForMultipleObjects, (DWORD n, HANDLE *hs, BOOL all, DWORD ms)) {
    (void)all;
    if (!n) return WAIT_FAILED;
    DWORD r = w_WaitForSingleObject(hs[0], ms);
    return r;
}

WIN(BOOL, GetExitCodeProcess, (HANDLE h, DWORD *code)) {
    struct hobj *o = h_get(h);
    if (!o || o->kind != H_PROC) {
        if ((intptr_t)h == -1) { *code = STILL_ACTIVE; return TRUE; }
        set_last_error(ERROR_INVALID_HANDLE);
        return FALSE;
    }
    if (!o->done && proc_exited(o->pid)) reap(o);
    *code = o->done ? o->exit_code : STILL_ACTIVE;
    return TRUE;
}

WIN(BOOL, TerminateProcess, (HANDLE h, UINT code)) {
    if ((intptr_t)h == -1) win_exit((int)code);
    struct hobj *o = h_get(h);
    if (!o || o->kind != H_PROC) { set_last_error(ERROR_INVALID_HANDLE); return FALSE; }
    kill(o->pid);
    reap(o);
    return TRUE;
}

WIN(HANDLE, CreateEventA, (void *sa, BOOL manual, BOOL initial, const char *name)) {
    (void)sa; (void)name;
    HANDLE h = h_alloc(H_EVENT);
    struct hobj *o = h_get(h);
    if (!o) { set_last_error(ERROR_NOT_ENOUGH_MEMORY); return NULL; }
    o->manual = manual;
    o->done = initial;
    return h;
}
WIN(HANDLE, CreateEventW, (void *sa, BOOL manual, BOOL initial, const WCHAR *name)) { (void)name; return w_CreateEventA(sa, manual, initial, NULL); }
WIN(BOOL, SetEvent, (HANDLE h)) { struct hobj *o = h_get(h); if (!o) return FALSE; o->done = true; return TRUE; }
WIN(BOOL, ResetEvent, (HANDLE h)) { struct hobj *o = h_get(h); if (!o) return FALSE; o->done = false; return TRUE; }
WIN(HANDLE, CreateMutexA, (void *sa, BOOL owner, const char *name)) { (void)owner; HANDLE h = w_CreateEventA(sa, TRUE, TRUE, name); return h; }
WIN(HANDLE, CreateMutexW, (void *sa, BOOL owner, const WCHAR *name)) { (void)owner; (void)name; return w_CreateEventA(sa, TRUE, TRUE, NULL); }
WIN(BOOL, ReleaseMutex, (HANDLE h)) { return h_get(h) != NULL; }

WIN(HANDLE, CreateSemaphoreA, (void *sa, LONG initial, LONG max, const char *name)) { (void)max; (void)name; return w_CreateEventA(sa, TRUE, initial > 0, NULL); }
WIN(HANDLE, CreateSemaphoreW, (void *sa, LONG initial, LONG max, const WCHAR *name)) { (void)max; (void)name; return w_CreateEventA(sa, TRUE, initial > 0, NULL); }
WIN(BOOL, ReleaseSemaphore, (HANDLE h, LONG n, LONG *prev)) { (void)n; if (prev) *prev = 0; return w_SetEvent(h); }
WIN(DWORD, WaitForSingleObjectEx, (HANDLE h, DWORD ms, BOOL alertable)) { (void)alertable; return w_WaitForSingleObject(h, ms); }
