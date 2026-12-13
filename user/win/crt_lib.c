/* C runtime: process startup and exit, memory, strings, wide strings, ctype, conversions,
 * math, time, locale stubs. msvcrt.dll and the Universal CRT names are served from the same code. */
#include "win.h"
#include <math.h>
#include <time.h>

/* ---- startup ---- */
static int g_fmode, g_commode, g_mb_cur_max = 4;
static WCHAR **g_wargv, **g_wenviron;
static char *g_pgmptr;
static WCHAR *g_wpgmptr;

WIN_DATA("_fmode", g_fmode);
WIN_DATA("_commode", g_commode);
WIN_DATA("_environ", g_environ);
WIN_DATA("__initenv", g_environ);
WIN_DATA("_acmdln", g_cmdline);
WIN_DATA("_wcmdln", g_cmdlinew);
WIN_DATA("_pgmptr", g_pgmptr);
WIN_DATA("__argc", g_argc);
WIN_DATA("__argv", g_argv);
WIN_DATA("__mb_cur_max", g_mb_cur_max);

WIN(void, __set_app_type, (int t)) { (void)t; }
WIN(void, _set_app_type, (int t)) { (void)t; }
WIN(int *, __p__fmode, (void)) { return &g_fmode; }
WIN(int *, __p__commode, (void)) { return &g_commode; }
WIN(int, _set_fmode, (int m)) { g_fmode = m; return 0; }
WIN(int, _get_fmode, (int *m)) { *m = g_fmode; return 0; }
WIN(int, _set_commode, (int m)) { g_commode = m; return 0; }
WIN(int *, __p___argc, (void)) { return &g_argc; }
WIN(char ***, __p___argv, (void)) { return &g_argv; }
WIN(char ***, __p__environ, (void)) { return &g_environ; }
WIN(char **, __p__acmdln, (void)) { return &g_cmdline; }
WIN(WCHAR **, __p__wcmdln, (void)) { return &g_cmdlinew; }
WIN(char **, __p__pgmptr, (void)) { g_pgmptr = g_image_path_win; return &g_pgmptr; }
WIN(int, _get_pgmptr, (char **p)) { *p = g_image_path_win; return 0; }
WIN(int *, __p___mb_cur_max, (void)) { return &g_mb_cur_max; }
WIN(int, ___mb_cur_max_func, (void)) { return g_mb_cur_max; }
WIN(UINT, ___lc_codepage_func, (void)) { return 65001; }
WIN(char **, _get_initial_narrow_environment, (void)) { return g_environ; }

static void build_wide(void) {
    if (g_wargv) return;
    g_wargv = calloc((size_t)g_argc + 1, sizeof(WCHAR *));
    for (int i = 0; i < g_argc; i++) g_wargv[i] = u8_to_w_dup(g_argv[i]);
    size_t n = 0;
    while (g_environ[n]) n++;
    g_wenviron = calloc(n + 1, sizeof(WCHAR *));
    for (size_t i = 0; i < n; i++) g_wenviron[i] = u8_to_w_dup(g_environ[i]);
    g_wpgmptr = u8_to_w_dup(g_image_path_win);
}

WIN(int, __getmainargs, (int *argc, char ***argv, char ***env, int wild, void *si)) {
    (void)wild; (void)si;
    *argc = g_argc;
    *argv = g_argv;
    *env = g_environ;
    return 0;
}
WIN(int, __wgetmainargs, (int *argc, WCHAR ***argv, WCHAR ***env, int wild, void *si)) {
    (void)wild; (void)si;
    build_wide();
    *argc = g_argc;
    *argv = g_wargv;
    *env = g_wenviron;
    return 0;
}
WIN(WCHAR ***, __p___wargv, (void)) { build_wide(); return &g_wargv; }
WIN(WCHAR ***, __p__wenviron, (void)) { build_wide(); return &g_wenviron; }
WIN(WCHAR **, __p__wpgmptr, (void)) { build_wide(); return &g_wpgmptr; }
WIN(int, _configure_narrow_argv, (int mode)) { (void)mode; return 0; }
WIN(int, _configure_wide_argv, (int mode)) { (void)mode; build_wide(); return 0; }
WIN(int, _initialize_narrow_environment, (void)) { return 0; }
WIN(int, _initialize_wide_environment, (void)) { return 0; }

WIN(void, _initterm, (void (MS **start)(void), void (MS **end)(void))) {
    for (; start < end; start++) if (*start) (*start)();
}
WIN(int, _initterm_e, (int (MS **start)(void), int (MS **end)(void))) {
    for (; start < end; start++) if (*start) { int r = (*start)(); if (r) return r; }
    return 0;
}

/* ---- exit ---- */
#define MAX_ATEXIT 64
static void (MS *g_atexit[MAX_ATEXIT])(void);
static int g_atexit_n;

static void run_atexit(void) {
    while (g_atexit_n > 0) g_atexit[--g_atexit_n]();
}

_Noreturn void win_exit(int code) {
    crt_flush_all();
    exit(code);
}

WIN(int, atexit, (void (MS *fn)(void))) {
    if (g_atexit_n >= MAX_ATEXIT) return -1;
    g_atexit[g_atexit_n++] = fn;
    return 0;
}
WIN(int, _crt_atexit, (void (MS *fn)(void))) { return w_atexit(fn); }
WIN_ALIAS("_crt_at_quick_exit", _crt_atexit);
WIN(void *, _onexit, (void *fn)) { return w_atexit(fn) ? NULL : fn; }
WIN(int, _initialize_onexit_table, (void *t)) { memset(t, 0, 24); return 0; }
WIN(int, _register_onexit_function, (void *t, void (MS *fn)(void))) { (void)t; return w_atexit(fn); }
WIN(int, _execute_onexit_table, (void *t)) { (void)t; run_atexit(); return 0; }
WIN(void, exit, (int code)) { run_atexit(); win_exit(code); }
WIN(void, _exit, (int code)) { win_exit(code); }
WIN_ALIAS("_Exit", _exit);
WIN_ALIAS("quick_exit", _exit);
WIN_ALIAS("_o_exit", exit);
WIN_ALIAS("_o__exit", _exit);
WIN(void, _cexit, (void)) { run_atexit(); crt_flush_all(); }
WIN(void, _c_exit, (void)) { crt_flush_all(); }

#define SIG_COUNT 23
static uintptr_t g_signals[SIG_COUNT];

WIN(void, abort, (void)) {
    if (g_signals[22] > 1) { uintptr_t h = g_signals[22]; g_signals[22] = 0; ((void (MS *)(int))h)(22); }
    crt_flush_all();
    static const char msg[] = "Uygulama çalışma zamanından olağandışı bir sonlandırma istedi.\n";
    write(2, msg, sizeof(msg) - 1);
    win_exit(3);
}

WIN(uintptr_t, signal, (int sig, uintptr_t handler)) {
    if (sig < 1 || sig >= SIG_COUNT) { set_errno_w(W_EINVAL); return (uintptr_t)-1; }
    uintptr_t old = g_signals[sig];
    g_signals[sig] = handler;
    return old;
}
WIN(int, raise, (int sig)) {
    if (sig < 1 || sig >= SIG_COUNT) { set_errno_w(W_EINVAL); return -1; }
    uintptr_t h = g_signals[sig];
    if (h == 1) return 0;
    if (h > 1) { g_signals[sig] = 0; ((void (MS *)(int))h)(sig); return 0; }
    crt_flush_all();
    win_exit(3);
}

WIN(void, _amsg_exit, (int n)) {
    char msg[40];
    int l = snprintf(msg, sizeof(msg), "winexe: çalışma zamanı hatası R%04d\n", n);
    crt_flush_all();
    write(2, msg, (size_t)l);
    exit(255);
}
WIN(void, _invalid_parameter_noinfo, (void)) { set_errno_w(W_EINVAL); }
WIN(void, _invalid_parameter_noinfo_noreturn, (void)) { win_fatal("geçersiz parametre"); }
WIN(void, _invalid_parameter, (const WCHAR *a, const WCHAR *b, const WCHAR *c, unsigned d, uintptr_t e)) { (void)a; (void)b; (void)c; (void)d; (void)e; win_fatal("geçersiz parametre"); }
WIN(void *, _set_invalid_parameter_handler, (void *h)) { (void)h; return NULL; }
WIN(UINT, _set_abort_behavior, (UINT a, UINT b)) { (void)a; (void)b; return 0; }
WIN(int, _set_new_mode, (int m)) { (void)m; return 0; }
WIN(int, _set_error_mode, (int m)) { (void)m; return 0; }
WIN(int, _configthreadlocale, (int m)) { (void)m; return 0; }
WIN(void, __setusermatherr, (void *f)) { (void)f; }
WIN(void, _lock, (int n)) { (void)n; }
WIN(void, _unlock, (int n)) { (void)n; }
WIN(void, _fpreset, (void)) {}
WIN(UINT, _clearfp, (void)) { return 0; }
WIN(UINT, _statusfp, (void)) { return 0; }
WIN(int, _controlfp_s, (UINT *cur, UINT nw, UINT mask)) { (void)nw; (void)mask; if (cur) *cur = 0x9001F; return 0; }
WIN(UINT, _controlfp, (UINT nw, UINT mask)) { (void)nw; (void)mask; return 0x9001F; }
WIN(void, _assert, (const char *msg, const char *file, unsigned line)) {
    char buf[256];
    int n = snprintf(buf, sizeof(buf), "Assertion failed: %s, file %s, line %u\n", msg, file, line);
    crt_flush_all();
    write(2, buf, (size_t)n);
    win_exit(3);
}
WIN(void, _wassert, (const WCHAR *msg, const WCHAR *file, unsigned line)) {
    char *m = w_to_u8_dup(msg), *f = w_to_u8_dup(file);
    w__assert(m, f, line);
}
WIN(uintptr_t, _beginthreadex, (void *sec, unsigned stack, void *fn, void *arg, unsigned flags, unsigned *id)) {
    (void)sec; (void)stack; (void)fn; (void)arg; (void)flags;
    if (id) *id = 0;
    set_errno_w(11);      /* EAGAIN: no second thread */
    return 0;
}
WIN(uintptr_t, _beginthread, (void *fn, unsigned stack, void *arg)) { (void)fn; (void)stack; (void)arg; set_errno_w(11); return (uintptr_t)-1; }
WIN(void, _endthreadex, (unsigned code)) { win_exit((int)code); }
WIN(void, _endthread, (void)) { win_exit(0); }

/* ---- errno ---- */
WIN(int *, _errno, (void)) { return errno_ptr(); }
static int g_doserrno_v;
WIN(int *, __doserrno, (void)) { g_doserrno_v = (int)get_last_error(); return &g_doserrno_v; }
WIN(int, _get_errno, (int *e)) { *e = *errno_ptr(); return 0; }
WIN(int, _set_errno, (int e)) { *errno_ptr() = e; return 0; }

static const char *error_text(int e) {
    switch (e) {
    case 0: return "No error";
    case 1: return "Operation not permitted";
    case 2: return "No such file or directory";
    case 3: return "No such process";
    case 4: return "Interrupted function call";
    case 5: return "Input/output error";
    case 9: return "Bad file descriptor";
    case 10: return "No child processes";
    case 11: return "Resource temporarily unavailable";
    case 12: return "Not enough space";
    case 13: return "Permission denied";
    case 17: return "File exists";
    case 20: return "Not a directory";
    case 21: return "Is a directory";
    case 22: return "Invalid argument";
    case 24: return "Too many open files";
    case 28: return "No space left on device";
    case 32: return "Broken pipe";
    case 33: return "Domain error";
    case 34: return "Result too large";
    case 41: return "Directory not empty";
    case 42: return "Illegal byte sequence";
    default: return "Unknown error";
    }
}
WIN(char *, strerror, (int e)) { return (char *)error_text(e); }
WIN(char *, _strerror, (const char *s)) {
    static char buf[160];
    snprintf(buf, sizeof(buf), "%s%s%s\n", s ? s : "", s && *s ? ": " : "", error_text(*errno_ptr()));
    return buf;
}
WIN(int, strerror_s, (char *buf, size_t n, int e)) { snprintf(buf, n, "%s", error_text(e)); return 0; }
WIN(void, perror, (const char *s)) {
    crt_flush_all();
    char buf[200];
    int n = snprintf(buf, sizeof(buf), "%s%s%s\n", s ? s : "", s && *s ? ": " : "", error_text(*errno_ptr()));
    write(2, buf, (size_t)n);
}

/* ---- memory ---- */
WIN(void *, malloc, (size_t n)) { void *p = malloc(n ? n : 1); if (!p) set_errno_w(W_ENOMEM); return p; }
WIN(void *, calloc, (size_t a, size_t b)) { void *p = calloc(a ? a : 1, b ? b : 1); if (!p) set_errno_w(W_ENOMEM); return p; }
WIN(void *, realloc, (void *p, size_t n)) {
    if (!n && p) { free(p); return NULL; }
    void *q = realloc(p, n ? n : 1);
    if (!q) set_errno_w(W_ENOMEM);
    return q;
}
WIN(void, free, (void *p)) { free(p); }
WIN(size_t, _msize, (void *p)) { return malloc_usable_size(p); }
WIN(void *, _aligned_malloc, (size_t size, size_t align)) {
    if (align < sizeof(void *)) align = sizeof(void *);
    if (align & (align - 1)) { set_errno_w(W_EINVAL); return NULL; }
    void *raw = malloc(size + align + sizeof(void *));
    if (!raw) { set_errno_w(W_ENOMEM); return NULL; }
    uintptr_t a = ((uintptr_t)raw + sizeof(void *) + align - 1) & ~(uintptr_t)(align - 1);
    ((void **)a)[-1] = raw;
    return (void *)a;
}
WIN(void, _aligned_free, (void *p)) { if (p) free(((void **)p)[-1]); }
WIN(void *, _aligned_realloc, (void *p, size_t size, size_t align)) {
    void *q = w__aligned_malloc(size, align);
    if (q && p) {
        size_t old = malloc_usable_size(((void **)p)[-1]) - ((uintptr_t)p - (uintptr_t)((void **)p)[-1]);
        memcpy(q, p, old < size ? old : size);
        w__aligned_free(p);
    }
    return q;
}

/* ---- memory and string functions ---- */
WIN(void *, memcpy, (void *d, const void *s, size_t n)) { return memcpy(d, s, n); }
WIN(void *, memmove, (void *d, const void *s, size_t n)) { return memmove(d, s, n); }
WIN(void *, memset, (void *d, int c, size_t n)) { return memset(d, c, n); }
WIN(int, memcmp, (const void *a, const void *b, size_t n)) { return memcmp(a, b, n); }
WIN(void *, memchr, (const void *s, int c, size_t n)) { return memchr(s, c, n); }
WIN(int, memcpy_s, (void *d, size_t dn, const void *s, size_t n)) { if (n > dn) { if (dn) memset(d, 0, dn); return 34; } memcpy(d, s, n); return 0; }
WIN(int, memmove_s, (void *d, size_t dn, const void *s, size_t n)) { if (n > dn) return 34; memmove(d, s, n); return 0; }
WIN(size_t, strlen, (const char *s)) { return strlen(s); }
WIN(size_t, strnlen, (const char *s, size_t n)) { size_t i = 0; while (i < n && s[i]) i++; return i; }
WIN(int, strcmp, (const char *a, const char *b)) { return strcmp(a, b); }
WIN(int, strncmp, (const char *a, const char *b, size_t n)) { return strncmp(a, b, n); }
WIN(char *, strcpy, (char *d, const char *s)) { strcpy_n(d, s); return d; }
WIN(char *, strncpy, (char *d, const char *s, size_t n)) { size_t i = 0; for (; i < n && s[i]; i++) d[i] = s[i]; for (; i < n; i++) d[i] = 0; return d; }
WIN(char *, strcat, (char *d, const char *s)) { strcpy_n(d + strlen(d), s); return d; }
WIN(char *, strncat, (char *d, const char *s, size_t n)) { char *e = d + strlen(d); size_t i = 0; for (; i < n && s[i]; i++) e[i] = s[i]; e[i] = 0; return d; }
WIN(int, strcpy_s, (char *d, size_t n, const char *s)) { if (!d || !n) return 22; size_t l = strlen(s); if (l >= n) { d[0] = 0; return 34; } memcpy(d, s, l + 1); return 0; }
WIN(int, strcat_s, (char *d, size_t n, const char *s)) { size_t dl = strlen(d), l = strlen(s); if (dl + l >= n) { d[0] = 0; return 34; } memcpy(d + dl, s, l + 1); return 0; }
WIN(int, strncpy_s, (char *d, size_t n, const char *s, size_t cnt)) { size_t l = 0; while (l < cnt && s[l]) l++; if (l >= n) { d[0] = 0; return 34; } memcpy(d, s, l); d[l] = 0; return 0; }
WIN(char *, strchr, (const char *s, int c)) { return (char *)strchr(s, c); }
WIN(char *, strrchr, (const char *s, int c)) { return strrchr(s, c); }
WIN(char *, strstr, (const char *h, const char *n)) { return strstr(h, n); }
WIN(char *, strpbrk, (const char *s, const char *a)) { return strpbrk(s, a); }
WIN(size_t, strspn, (const char *s, const char *a)) { size_t i = 0; while (s[i] && strchr(a, s[i])) i++; return i; }
WIN(size_t, strcspn, (const char *s, const char *r)) { size_t i = 0; while (s[i] && !strchr(r, s[i])) i++; return i; }
WIN(size_t, strxfrm, (char *d, const char *s, size_t n)) { size_t l = strlen(s); if (d && n) { size_t k = l < n - 1 ? l : n - 1; memcpy(d, s, k); d[k] = 0; } return l; }
WIN(int, strcoll, (const char *a, const char *b)) { return strcmp(a, b); }
WIN(char *, _strdup, (const char *s)) { return strdup_n(s); }
WIN_ALIAS("strdup", _strdup);

static int lower_ascii(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
WIN(int, _stricmp, (const char *a, const char *b)) {
    for (;; a++, b++) {
        int x = lower_ascii((uint8_t)*a), y = lower_ascii((uint8_t)*b);
        if (x != y) return x < y ? -1 : 1;
        if (!x) return 0;
    }
}
WIN_ALIAS("stricmp", _stricmp);
WIN_ALIAS("strcasecmp", _stricmp);
WIN(int, _strnicmp, (const char *a, const char *b, size_t n)) {
    for (; n; a++, b++, n--) {
        int x = lower_ascii((uint8_t)*a), y = lower_ascii((uint8_t)*b);
        if (x != y) return x < y ? -1 : 1;
        if (!x) return 0;
    }
    return 0;
}
WIN_ALIAS("strnicmp", _strnicmp);
WIN_ALIAS("strncasecmp", _strnicmp);
WIN(char *, _strlwr, (char *s)) { for (char *p = s; *p; p++) *p = (char)lower_ascii((uint8_t)*p); return s; }
WIN(char *, _strupr, (char *s)) { for (char *p = s; *p; p++) if (*p >= 'a' && *p <= 'z') *p -= 32; return s; }
WIN(char *, _strrev, (char *s)) { size_t n = strlen(s); for (size_t i = 0; i < n / 2; i++) { char t = s[i]; s[i] = s[n - 1 - i]; s[n - 1 - i] = t; } return s; }

static char *g_strtok_state;
static char *tok(char *s, const char *delim, char **state) {
    if (!s) s = *state;
    if (!s) return NULL;
    s += w_strspn(s, delim);
    if (!*s) { *state = NULL; return NULL; }
    char *end = s + w_strcspn(s, delim);
    if (*end) { *end = 0; *state = end + 1; } else *state = NULL;
    return s;
}
WIN(char *, strtok, (char *s, const char *d)) { return tok(s, d, &g_strtok_state); }
WIN(char *, strtok_s, (char *s, const char *d, char **st)) { return tok(s, d, st); }

/* ---- wide strings ---- */
WIN(size_t, wcslen, (const WCHAR *s)) { return wlen(s); }
WIN(size_t, wcsnlen, (const WCHAR *s, size_t n)) { size_t i = 0; while (i < n && s[i]) i++; return i; }
WIN(int, wcscmp, (const WCHAR *a, const WCHAR *b)) { for (; *a && *a == *b; a++, b++) {} return (int)*a - (int)*b; }
WIN(int, wcsncmp, (const WCHAR *a, const WCHAR *b, size_t n)) { for (; n && *a && *a == *b; a++, b++, n--) {} return n ? (int)*a - (int)*b : 0; }
WIN(int, _wcsicmp, (const WCHAR *a, const WCHAR *b)) { for (; *a && w_lower(*a) == w_lower(*b); a++, b++) {} return (int)w_lower(*a) - (int)w_lower(*b); }
WIN(int, _wcsnicmp, (const WCHAR *a, const WCHAR *b, size_t n)) { for (; n && *a && w_lower(*a) == w_lower(*b); a++, b++, n--) {} return n ? (int)w_lower(*a) - (int)w_lower(*b) : 0; }
WIN(int, wcscoll, (const WCHAR *a, const WCHAR *b)) { return w_wcscmp(a, b); }
WIN(size_t, wcsxfrm, (WCHAR *d, const WCHAR *s, size_t n)) { size_t l = wlen(s); if (d && n) { size_t k = l < n - 1 ? l : n - 1; memcpy(d, s, k * 2); d[k] = 0; } return l; }
WIN(WCHAR *, wcscpy, (WCHAR *d, const WCHAR *s)) { memcpy(d, s, (wlen(s) + 1) * 2); return d; }
WIN(WCHAR *, wcsncpy, (WCHAR *d, const WCHAR *s, size_t n)) { size_t i = 0; for (; i < n && s[i]; i++) d[i] = s[i]; for (; i < n; i++) d[i] = 0; return d; }
WIN(WCHAR *, wcscat, (WCHAR *d, const WCHAR *s)) { memcpy(d + wlen(d), s, (wlen(s) + 1) * 2); return d; }
WIN(WCHAR *, wcsncat, (WCHAR *d, const WCHAR *s, size_t n)) { WCHAR *e = d + wlen(d); size_t i = 0; for (; i < n && s[i]; i++) e[i] = s[i]; e[i] = 0; return d; }
WIN(int, wcscpy_s, (WCHAR *d, size_t n, const WCHAR *s)) { size_t l = wlen(s); if (!n || l >= n) { if (n) d[0] = 0; return 34; } memcpy(d, s, (l + 1) * 2); return 0; }
WIN(int, wcscat_s, (WCHAR *d, size_t n, const WCHAR *s)) { size_t dl = wlen(d), l = wlen(s); if (dl + l >= n) { d[0] = 0; return 34; } memcpy(d + dl, s, (l + 1) * 2); return 0; }
WIN(WCHAR *, wcschr, (const WCHAR *s, WCHAR c)) { for (;; s++) { if (*s == c) return (WCHAR *)s; if (!*s) return NULL; } }
WIN(WCHAR *, wcsrchr, (const WCHAR *s, WCHAR c)) { const WCHAR *r = NULL; for (;; s++) { if (*s == c) r = s; if (!*s) return (WCHAR *)r; } }
WIN(WCHAR *, wcsstr, (const WCHAR *h, const WCHAR *n)) {
    size_t nl = wlen(n);
    if (!nl) return (WCHAR *)h;
    for (; *h; h++) if (!memcmp(h, n, nl * 2)) return (WCHAR *)h;
    return NULL;
}
WIN(size_t, wcsspn, (const WCHAR *s, const WCHAR *a)) { size_t i = 0; while (s[i] && w_wcschr(a, s[i])) i++; return i; }
WIN(size_t, wcscspn, (const WCHAR *s, const WCHAR *r)) { size_t i = 0; while (s[i] && !w_wcschr(r, s[i])) i++; return i; }
WIN(WCHAR *, wcspbrk, (const WCHAR *s, const WCHAR *a)) { for (; *s; s++) if (w_wcschr(a, *s)) return (WCHAR *)s; return NULL; }
WIN(WCHAR *, _wcsdup, (const WCHAR *s)) { size_t n = (wlen(s) + 1) * 2; WCHAR *p = malloc(n); if (p) memcpy(p, s, n); return p; }
WIN(WCHAR *, _wcslwr, (WCHAR *s)) { for (WCHAR *p = s; *p; p++) *p = (WCHAR)w_lower(*p); return s; }
WIN(WCHAR *, _wcsupr, (WCHAR *s)) { for (WCHAR *p = s; *p; p++) *p = (WCHAR)w_upper(*p); return s; }
static WCHAR *g_wtok_state;
static WCHAR *wtok(WCHAR *s, const WCHAR *delim, WCHAR **state) {
    if (!s) s = *state;
    if (!s) return NULL;
    s += w_wcsspn(s, delim);
    if (!*s) { *state = NULL; return NULL; }
    WCHAR *end = s + w_wcscspn(s, delim);
    if (*end) { *end = 0; *state = end + 1; } else *state = NULL;
    return s;
}
WIN(WCHAR *, wcstok, (WCHAR *s, const WCHAR *d, WCHAR **st)) { return wtok(s, d, st ? st : &g_wtok_state); }
WIN(WCHAR *, wmemcpy, (WCHAR *d, const WCHAR *s, size_t n)) { memcpy(d, s, n * 2); return d; }
WIN(WCHAR *, wmemmove, (WCHAR *d, const WCHAR *s, size_t n)) { memmove(d, s, n * 2); return d; }
WIN(WCHAR *, wmemset, (WCHAR *d, WCHAR c, size_t n)) { for (size_t i = 0; i < n; i++) d[i] = c; return d; }
WIN(int, wmemcmp, (const WCHAR *a, const WCHAR *b, size_t n)) { for (size_t i = 0; i < n; i++) if (a[i] != b[i]) return (int)a[i] - (int)b[i]; return 0; }
WIN(WCHAR *, wmemchr, (const WCHAR *s, WCHAR c, size_t n)) { for (size_t i = 0; i < n; i++) if (s[i] == c) return (WCHAR *)(s + i); return NULL; }

/* ---- multibyte <-> wide (always UTF-8) ---- */
WIN(size_t, mbstowcs, (WCHAR *d, const char *s, size_t n)) {
    size_t need = u8_to_u16(s, (ptrdiff_t)strlen(s), NULL, 0);
    if (!d) return need;
    size_t k = need < n ? need : n;
    WCHAR *tmp = malloc(need * 2 + 2);
    if (!tmp) return (size_t)-1;
    u8_to_u16(s, (ptrdiff_t)strlen(s), tmp, need);
    memcpy(d, tmp, k * 2);
    free(tmp);
    if (k < n) d[k] = 0;
    return k;
}
WIN(size_t, wcstombs, (char *d, const WCHAR *s, size_t n)) {
    size_t need = u16_to_u8(s, (ptrdiff_t)wlen(s), NULL, 0);
    if (!d) return need;
    char *tmp = malloc(need + 1);
    if (!tmp) return (size_t)-1;
    u16_to_u8(s, (ptrdiff_t)wlen(s), tmp, need);
    size_t k = need < n ? need : n;
    memcpy(d, tmp, k);
    free(tmp);
    if (k < n) d[k] = 0;
    return k;
}
WIN(int, mbtowc, (WCHAR *w, const char *s, size_t n)) {
    if (!s) return 0;
    if (!n) return -1;
    if (!*s) { if (w) *w = 0; return 0; }
    uint8_t c = (uint8_t)*s;
    size_t len = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
    if (len > n) return -1;
    WCHAR tmp[2];
    u8_to_u16(s, (ptrdiff_t)len, tmp, 2);
    if (w) *w = tmp[0];
    return (int)len;
}
WIN(int, wctomb, (char *s, WCHAR w)) {
    if (!s) return 0;
    char buf[4];
    size_t n = u16_to_u8(&w, 1, buf, 4);
    memcpy(s, buf, n);
    return (int)n;
}
WIN(size_t, mbrtowc, (WCHAR *w, const char *s, size_t n, void *st)) { (void)st; int r = w_mbtowc(w, s, n); return r < 0 ? (size_t)-1 : (size_t)r; }
WIN(size_t, wcrtomb, (char *s, WCHAR w, void *st)) { (void)st; if (!s) return 1; return (size_t)w_wctomb(s, w); }
WIN(size_t, mbrlen, (const char *s, size_t n, void *st)) { (void)st; int r = w_mbtowc(NULL, s, n); return r < 0 ? (size_t)-1 : (size_t)r; }
WIN(size_t, _mbstrlen, (const char *s)) { return w_mbstowcs(NULL, s, 0); }
WIN(unsigned, btowc, (int c)) { return c >= 0 && c < 0x80 ? (unsigned)c : 0xFFFF; }
WIN(int, wctob, (unsigned c)) { return c < 0x80 ? (int)c : -1; }
WIN(size_t, mbsrtowcs, (WCHAR *d, const char **s, size_t n, void *st)) {
    (void)st;
    size_t r = w_mbstowcs(d, *s, n);
    if (d && r != (size_t)-1 && r < n) *s = NULL;     /* the whole string fit */
    return r;
}
WIN(size_t, wcsrtombs, (char *d, const WCHAR **s, size_t n, void *st)) {
    (void)st;
    size_t r = w_wcstombs(d, *s, n);
    if (d && r != (size_t)-1 && r < n) *s = NULL;
    return r;
}
WIN(int, mbsinit, (const void *st)) { (void)st; return 1; }

/* ---- ctype ---- */
#define C_UPPER 1
#define C_LOWER 2
#define C_DIGIT 4
#define C_SPACE 8
#define C_PUNCT 0x10
#define C_CNTRL 0x20
#define C_BLANK 0x40
#define C_HEX 0x80
#define C_ALPHA 0x100

static unsigned short g_ctype_storage[257 + 1];
static const unsigned short *g_pctype;
static bool g_ctype_ready;

static void ctype_init(void) {
    if (g_ctype_ready) return;
    g_ctype_ready = true;
    unsigned short *t = g_ctype_storage + 1;        /* index -1 .. 255 */
    for (int c = 0; c < 128; c++) {
        unsigned short m = 0;
        if (c >= 'A' && c <= 'Z') m |= C_UPPER | C_ALPHA;
        if (c >= 'a' && c <= 'z') m |= C_LOWER | C_ALPHA;
        if (c >= '0' && c <= '9') m |= C_DIGIT;
        if (c == ' ' || (c >= 9 && c <= 13)) m |= C_SPACE;
        if (c == ' ' || c == '\t') m |= C_BLANK;
        if (c < 32 || c == 127) m |= C_CNTRL;
        if ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || (c >= '0' && c <= '9')) m |= C_HEX;
        if (c > 32 && c < 127 && !(m & (C_ALPHA | C_DIGIT))) m |= C_PUNCT;
        t[c] = m;
    }
    g_pctype = t;
}
static unsigned short ctype_of(int c) { ctype_init(); return c >= 0 && c < 256 ? g_pctype[c] : 0; }

WIN(const unsigned short *, __pctype_func, (void)) { ctype_init(); return g_pctype; }
WIN(const unsigned short *, __pwctype_func, (void)) { ctype_init(); return g_pctype; }
WIN_DATA("_pctype", g_pctype);
WIN_DATA("_pwctype", g_pctype);
WIN(int, _isctype, (int c, int mask)) { return (ctype_of(c) & mask) != 0; }
WIN(int, isalpha, (int c)) { return (ctype_of(c) & C_ALPHA) != 0; }
WIN(int, isupper, (int c)) { return (ctype_of(c) & C_UPPER) != 0; }
WIN(int, islower, (int c)) { return (ctype_of(c) & C_LOWER) != 0; }
WIN(int, isdigit, (int c)) { return (ctype_of(c) & C_DIGIT) != 0; }
WIN(int, isxdigit, (int c)) { return (ctype_of(c) & C_HEX) != 0; }
WIN(int, isspace, (int c)) { return (ctype_of(c) & C_SPACE) != 0; }
WIN(int, ispunct, (int c)) { return (ctype_of(c) & C_PUNCT) != 0; }
WIN(int, iscntrl, (int c)) { return (ctype_of(c) & C_CNTRL) != 0; }
WIN(int, isalnum, (int c)) { return (ctype_of(c) & (C_ALPHA | C_DIGIT)) != 0; }
WIN(int, isprint, (int c)) { return c >= 32 && c < 127; }
WIN(int, isgraph, (int c)) { return c > 32 && c < 127; }
WIN(int, isblank, (int c)) { return c == ' ' || c == '\t'; }
WIN(int, isascii, (int c)) { return (unsigned)c < 128; }
WIN_ALIAS("__isascii", isascii);
WIN(int, __toascii, (int c)) { return c & 0x7F; }
WIN(int, tolower, (int c)) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
WIN(int, toupper, (int c)) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
WIN_ALIAS("_tolower", tolower);
WIN_ALIAS("_toupper", toupper);
WIN(int, isleadbyte, (int c)) { (void)c; return 0; }
WIN(unsigned, towlower, (unsigned c)) { return c < 0x10000 ? w_lower(c) : c; }
WIN(unsigned, towupper, (unsigned c)) { return c < 0x10000 ? w_upper(c) : c; }
WIN(int, iswalpha, (unsigned c)) { return c < 128 ? (ctype_of((int)c) & C_ALPHA) != 0 : (w_upper(c) != c || w_lower(c) != c || (c >= 0xDF && c < 0x250) || (c >= 0x370 && c < 0x590) || (c >= 0x4E00 && c < 0xA000)); }
WIN(int, iswupper, (unsigned c)) { return w_lower(c) != c; }
WIN(int, iswlower, (unsigned c)) { return w_upper(c) != c || c == 0xDF; }
WIN(int, iswdigit, (unsigned c)) { return c >= '0' && c <= '9'; }
WIN(int, iswxdigit, (unsigned c)) { return c < 128 && (ctype_of((int)c) & C_HEX); }
WIN(int, iswspace, (unsigned c)) { return c == ' ' || (c >= 9 && c <= 13) || c == 0xA0 || c == 0x2028; }
WIN(int, iswpunct, (unsigned c)) { return c < 128 ? (ctype_of((int)c) & C_PUNCT) != 0 : (c >= 0xA1 && c < 0xC0); }
WIN(int, iswcntrl, (unsigned c)) { return c < 32 || (c >= 127 && c < 160); }
WIN(int, iswalnum, (unsigned c)) { return w_iswalpha(c) || w_iswdigit(c); }
WIN(int, iswprint, (unsigned c)) { return c >= 32 && !(c >= 127 && c < 160); }
WIN(int, iswgraph, (unsigned c)) { return c > 32 && !(c >= 127 && c <= 160); }
WIN(int, iswblank, (unsigned c)) { return c == ' ' || c == '\t'; }
WIN(int, iswascii, (unsigned c)) { return c < 128; }
WIN(unsigned, wctype, (const char *name)) {
    static const struct { const char *n; unsigned m; } t[] = { { "alpha", C_ALPHA }, { "upper", C_UPPER }, { "lower", C_LOWER }, { "digit", C_DIGIT },
        { "space", C_SPACE }, { "punct", C_PUNCT }, { "cntrl", C_CNTRL }, { "xdigit", C_HEX }, { "alnum", C_ALPHA | C_DIGIT }, { "blank", C_BLANK } };
    for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); i++) if (!strcmp(name, t[i].n)) return t[i].m;
    return 0;
}
WIN(int, iswctype, (unsigned c, unsigned mask)) {
    return ((mask & C_UPPER) && w_iswupper(c)) || ((mask & C_LOWER) && w_iswlower(c)) || ((mask & C_DIGIT) && w_iswdigit(c)) ||
           ((mask & C_SPACE) && w_iswspace(c)) || ((mask & C_PUNCT) && w_iswpunct(c)) || ((mask & C_CNTRL) && w_iswcntrl(c)) ||
           ((mask & C_HEX) && w_iswxdigit(c)) || ((mask & C_ALPHA) && w_iswalpha(c));
}

/* ---- number conversion ---- */
/* Correct for what programs print: exact (Clinger) up to 15 digits and a small exponent, a few
 * units in the last place for the rest. */
double crt_strtod(const char *s, char **end) {
    const char *p = s;
    while (*p == ' ' || (*p >= 9 && *p <= 13)) p++;
    bool neg = false;
    if (*p == '-' || *p == '+') { neg = *p == '-'; p++; }
    if (!strncmp(p, "inf", 3) || !strncmp(p, "INF", 3) || !strncmp(p, "Inf", 3)) {
        p += 3;
        if (!strncmp(p, "inity", 5) || !strncmp(p, "INITY", 5)) p += 5;
        if (end) *end = (char *)p;
        return neg ? -HUGE_VAL : HUGE_VAL;
    }
    if (!strncmp(p, "nan", 3) || !strncmp(p, "NAN", 3) || !strncmp(p, "NaN", 3)) {
        if (end) *end = (char *)p + 3;
        return neg ? -NAN : NAN;
    }
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {        /* hexadecimal floating point */
        const char *q = p + 2;
        double v = 0;
        int exp = 0;
        bool digits = false, dot = false;
        for (;; q++) {
            int d = *q >= '0' && *q <= '9' ? *q - '0' : *q >= 'a' && *q <= 'f' ? *q - 'a' + 10 : *q >= 'A' && *q <= 'F' ? *q - 'A' + 10 : -1;
            if (d >= 0) { v = v * 16 + d; digits = true; if (dot) exp -= 4; }
            else if (*q == '.' && !dot) dot = true;
            else break;
        }
        if (!digits) { if (end) *end = (char *)s; return 0; }
        if (*q == 'p' || *q == 'P') {
            const char *r = q + 1;
            bool eneg = false;
            if (*r == '-' || *r == '+') { eneg = *r == '-'; r++; }
            if (*r >= '0' && *r <= '9') { int e = 0; while (*r >= '0' && *r <= '9') { if (e < 100000) e = e * 10 + (*r - '0'); r++; } exp += eneg ? -e : e; q = r; }
        }
        if (end) *end = (char *)q;
        v = ldexp(v, exp);
        return neg ? -v : v;
    }
    uint64_t mant = 0;
    int exp10 = 0, ndig = 0;
    bool any = false, dot = false;
    for (; ; p++) {
        if (*p >= '0' && *p <= '9') {
            any = true;
            if (ndig < 19) { mant = mant * 10 + (uint64_t)(*p - '0'); if (mant) ndig++; if (dot) exp10--; }
            else if (!dot) exp10++;
        } else if (*p == '.' && !dot) dot = true;
        else break;
    }
    if (!any) { if (end) *end = (char *)s; return 0; }
    if (*p == 'e' || *p == 'E') {
        const char *q = p + 1;
        bool eneg = false;
        if (*q == '-' || *q == '+') { eneg = *q == '-'; q++; }
        if (*q >= '0' && *q <= '9') {
            int e = 0;
            while (*q >= '0' && *q <= '9') { if (e < 100000) e = e * 10 + (*q - '0'); q++; }
            exp10 += eneg ? -e : e;
            p = q;
        }
    }
    if (end) *end = (char *)p;
    static const double pow10[] = { 1e0, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11, 1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22 };
    double v = (double)mant;
    if (mant == 0) v = 0;
    else if (exp10 >= 0 && exp10 <= 22 && mant < (1ULL << 53)) v *= pow10[exp10];
    else if (exp10 < 0 && exp10 >= -22 && mant < (1ULL << 53)) v /= pow10[-exp10];
    else if (exp10 > 308 + 19) v = HUGE_VAL;
    else if (exp10 < -324 - 19) v = 0;
    else {
        double scale = 1;
        int e = exp10 < 0 ? -exp10 : exp10;
        double base = 10;
        while (e) { if (e & 1) scale *= base; base *= base; e >>= 1; }
        v = exp10 < 0 ? v / scale : v * scale;
        if (isinf(scale) && exp10 < 0) {      /* 1e-320 and below: scale in two steps */
            v = (double)mant;
            for (int i = 0; i < -exp10; i += 100) v /= (-exp10 - i >= 100 ? 1e100 : pow(10, -exp10 - i));
        }
    }
    return neg ? -v : v;
}

WIN(double, strtod, (const char *s, char **e)) { return crt_strtod(s, e); }
WIN(float, strtof, (const char *s, char **e)) { return (float)crt_strtod(s, e); }
WIN(double, atof, (const char *s)) { return crt_strtod(s, NULL); }
WIN(double, _atof_l, (const char *s, void *l)) { (void)l; return crt_strtod(s, NULL); }

static uint64_t parse_int(const char *s, char **end, int base, bool *neg, bool *overflow, bool *ok) {
    const char *p = s;
    while (*p == ' ' || (*p >= 9 && *p <= 13)) p++;
    *neg = false;
    *overflow = false;
    *ok = false;
    if (*p == '-' || *p == '+') { *neg = *p == '-'; p++; }
    if ((base == 0 || base == 16) && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') &&
        ((p[2] >= '0' && p[2] <= '9') || ((p[2] | 32) >= 'a' && (p[2] | 32) <= 'f'))) { p += 2; base = 16; }
    else if (base == 0) base = p[0] == '0' ? 8 : 10;
    uint64_t v = 0;
    for (;; p++) {
        int d = *p >= '0' && *p <= '9' ? *p - '0' : (*p | 32) >= 'a' && (*p | 32) <= 'z' ? (*p | 32) - 'a' + 10 : 99;
        if (d >= base) break;
        *ok = true;
        if (v > (UINT64_MAX - (uint64_t)d) / (uint64_t)base) *overflow = true;
        else v = v * (uint64_t)base + (uint64_t)d;
    }
    if (end) *end = (char *)(*ok ? p : s);
    return v;
}

static int64_t to_signed(const char *s, char **end, int base, int64_t lo, int64_t hi) {
    bool neg, ov, ok;
    uint64_t v = parse_int(s, end, base, &neg, &ov, &ok);
    uint64_t lim = neg ? (uint64_t)0 - (uint64_t)lo : (uint64_t)hi;
    if (ov || v > lim) { set_errno_w(W_ERANGE); return neg ? lo : hi; }
    return neg ? (int64_t)(0 - v) : (int64_t)v;
}
static uint64_t to_unsigned(const char *s, char **end, int base, uint64_t hi) {
    bool neg, ov, ok;
    uint64_t v = parse_int(s, end, base, &neg, &ov, &ok);
    if (ov || v > hi) { set_errno_w(W_ERANGE); return hi; }
    return neg ? 0 - v : v;
}
WIN(long, strtol, (const char *s, char **e, int b)) { return (long)to_signed(s, e, b, INT32_MIN, INT32_MAX); }
WIN(unsigned long, strtoul, (const char *s, char **e, int b)) { return (unsigned long)to_unsigned(s, e, b, UINT32_MAX); }
WIN(long long, strtoll, (const char *s, char **e, int b)) { return to_signed(s, e, b, INT64_MIN, INT64_MAX); }
WIN(unsigned long long, strtoull, (const char *s, char **e, int b)) { return to_unsigned(s, e, b, UINT64_MAX); }
WIN_ALIAS("_strtoi64", strtoll);
WIN_ALIAS("_strtoui64", strtoull);
WIN(int, atoi, (const char *s)) { return (int)to_signed(s, NULL, 10, INT32_MIN, INT32_MAX); }
WIN(long, atol, (const char *s)) { return (long)to_signed(s, NULL, 10, INT32_MIN, INT32_MAX); }
WIN(long long, atoll, (const char *s)) { return to_signed(s, NULL, 10, INT64_MIN, INT64_MAX); }
WIN_ALIAS("_atoi64", atoll);

/* Wide versions go through an ASCII copy; characters above 127 stop the number. */
static char *wide_ascii(const WCHAR *w) {
    size_t n = wlen(w);
    char *a = malloc(n + 1);
    for (size_t i = 0; i <= n; i++) a[i] = w[i] < 128 ? (char)w[i] : '\x01';
    return a;
}
#define WIDE_CONV(name, ret, call) \
    WIN(ret, name, (const WCHAR *w, WCHAR **e, int b)) { \
        char *a = wide_ascii(w), *end; \
        ret r = call; \
        if (e) *e = (WCHAR *)w + (end - a); \
        free(a); \
        return r; \
    }
WIDE_CONV(wcstol, long, (long)to_signed(a, &end, b, INT32_MIN, INT32_MAX))
WIDE_CONV(wcstoul, unsigned long, (unsigned long)to_unsigned(a, &end, b, UINT32_MAX))
WIDE_CONV(wcstoll, long long, to_signed(a, &end, b, INT64_MIN, INT64_MAX))
WIDE_CONV(wcstoull, unsigned long long, to_unsigned(a, &end, b, UINT64_MAX))
WIN_ALIAS("_wcstoi64", wcstoll);
WIN_ALIAS("_wcstoui64", wcstoull);
WIN(double, wcstod, (const WCHAR *w, WCHAR **e)) {
    char *a = wide_ascii(w), *end;
    double r = crt_strtod(a, &end);
    if (e) *e = (WCHAR *)w + (end - a);
    free(a);
    return r;
}
WIN(int, _wtoi, (const WCHAR *w)) { return (int)w_wcstol(w, NULL, 10); }
WIN(long, _wtol, (const WCHAR *w)) { return w_wcstol(w, NULL, 10); }
WIN(long long, _wtoi64, (const WCHAR *w)) { return w_wcstoll(w, NULL, 10); }
WIN(double, _wtof, (const WCHAR *w)) { return w_wcstod(w, NULL); }

static char *utoa_into(uint64_t v, bool neg, char *buf, int radix) {
    char tmp[70];
    int n = 0;
    if (radix < 2 || radix > 36) radix = 10;
    do { int d = (int)(v % (unsigned)radix); tmp[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v /= (unsigned)radix; } while (v);
    char *o = buf;
    if (neg) *o++ = '-';
    while (n) *o++ = tmp[--n];
    *o = 0;
    return buf;
}
WIN(char *, _itoa, (int v, char *b, int r)) { return utoa_into(v < 0 && r == 10 ? 0 - (uint64_t)(int64_t)v : (uint32_t)v, v < 0 && r == 10, b, r); }
WIN(char *, _ltoa, (long v, char *b, int r)) { return utoa_into(v < 0 && r == 10 ? 0 - (uint64_t)(int64_t)v : (uint32_t)v, v < 0 && r == 10, b, r); }
WIN(char *, _ultoa, (unsigned long v, char *b, int r)) { return utoa_into(v, false, b, r); }
WIN(char *, _i64toa, (int64_t v, char *b, int r)) { return utoa_into(v < 0 && r == 10 ? 0 - (uint64_t)v : (uint64_t)v, v < 0 && r == 10, b, r); }
WIN(char *, _ui64toa, (uint64_t v, char *b, int r)) { return utoa_into(v, false, b, r); }
WIN(int, _itoa_s, (int v, char *b, size_t n, int r)) { char tmp[70]; w__itoa(v, tmp, r); if (strlen(tmp) >= n) return 34; strcpy_n(b, tmp); return 0; }
WIN(int, _i64toa_s, (int64_t v, char *b, size_t n, int r)) { char tmp[70]; w__i64toa(v, tmp, r); if (strlen(tmp) >= n) return 34; strcpy_n(b, tmp); return 0; }
WIN(int, _ui64toa_s, (uint64_t v, char *b, size_t n, int r)) { char tmp[70]; w__ui64toa(v, tmp, r); if (strlen(tmp) >= n) return 34; strcpy_n(b, tmp); return 0; }
WIN(WCHAR *, _itow, (int v, WCHAR *b, int r)) { char tmp[70]; w__itoa(v, tmp, r); u8_to_u16(tmp, -1, b, 70); return b; }

WIN(int, abs, (int v)) { return v < 0 ? -v : v; }
WIN(long, labs, (long v)) { return v < 0 ? -v : v; }
WIN(long long, llabs, (long long v)) { return v < 0 ? -v : v; }
WIN_ALIAS("_abs64", llabs);
WIN(uint64_t, div, (int n, int d)) { int q = n / d, r = n % d; return (uint32_t)q | (uint64_t)(uint32_t)r << 32; }
WIN(uint64_t, ldiv, (long n, long d)) { long q = n / d, r = n % d; return (uint32_t)q | (uint64_t)(uint32_t)r << 32; }

static unsigned g_rand = 1;
WIN(void, srand, (unsigned s)) { g_rand = s; }
WIN(int, rand, (void)) { g_rand = g_rand * 214013u + 2531011u; return (int)((g_rand >> 16) & 0x7FFF); }
WIN(int, rand_s, (unsigned *out)) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    static uint64_t state;
    state = state * 6364136223846793005ULL + 1442695040888963407ULL + lo + ((uint64_t)hi << 32);
    *out = (unsigned)(state >> 32);
    return 0;
}

/* qsort and bsearch call back into the program, which uses the Microsoft convention. */
typedef int (MS *cmp_fn)(const void *, const void *);
typedef int (MS *cmp_s_fn)(void *, const void *, const void *);
static void swap_bytes(char *a, char *b, size_t n) { while (n--) { char t = *a; *a++ = *b; *b++ = t; } }
typedef int (*sort_cmp)(void *, const void *, const void *);
static void sort_range(char *base, size_t n, size_t size, sort_cmp cmp, void *ctx, int depth) {
    while (n > 1) {
        if (n < 12 || depth == 0) {      /* insertion sort: short ranges, and the fallback for bad pivots */
            for (size_t i = 1; i < n; i++)
                for (size_t j = i; j > 0 && cmp(ctx, base + (j - 1) * size, base + j * size) > 0; j--) swap_bytes(base + (j - 1) * size, base + j * size, size);
            return;
        }
        swap_bytes(base + (n / 2) * size, base + (n - 1) * size, size);     /* pivot to the end */
        char *pivot = base + (n - 1) * size;
        size_t store = 0;
        for (size_t i = 0; i < n - 1; i++)
            if (cmp(ctx, base + i * size, pivot) < 0) { swap_bytes(base + i * size, base + store * size, size); store++; }
        swap_bytes(base + store * size, pivot, size);
        /* recurse into the smaller part, loop on the larger one */
        if (store < n - store - 1) { sort_range(base, store, size, cmp, ctx, depth - 1); base += (store + 1) * size; n -= store + 1; }
        else { sort_range(base + (store + 1) * size, n - store - 1, size, cmp, ctx, depth - 1); n = store; }
        depth--;
    }
}
struct cmp_wrap { cmp_fn fn; };
static int call_plain(void *ctx, const void *a, const void *b) { return ((struct cmp_wrap *)ctx)->fn(a, b); }
WIN(void, qsort, (void *base, size_t n, size_t size, cmp_fn cmp)) { struct cmp_wrap w = { cmp }; sort_range(base, n, size, call_plain, &w, 64); }
static int call_ctx(void *ctx, const void *a, const void *b) { void **c = ctx; return ((cmp_s_fn)c[0])(c[1], a, b); }
WIN(void, qsort_s, (void *base, size_t n, size_t size, cmp_s_fn cmp, void *ctx)) { void *c[2] = { (void *)cmp, ctx }; sort_range(base, n, size, call_ctx, c, 64); }
WIN(void *, bsearch, (const void *key, const void *base, size_t n, size_t size, cmp_fn cmp)) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int r = cmp(key, (const char *)base + mid * size);
        if (!r) return (char *)base + mid * size;
        if (r < 0) hi = mid; else lo = mid + 1;
    }
    return NULL;
}
WIN(void *, bsearch_s, (const void *key, const void *base, size_t n, size_t size, cmp_s_fn cmp, void *ctx)) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int r = cmp(ctx, key, (const char *)base + mid * size);
        if (!r) return (char *)base + mid * size;
        if (r < 0) hi = mid; else lo = mid + 1;
    }
    return NULL;
}

/* ---- environment and process ---- */
WIN(char *, getenv, (const char *name)) { return (char *)env_get(name); }
WIN(int, getenv_s, (size_t *len, char *buf, size_t n, const char *name)) {
    const char *v = env_get(name);
    if (!v) { if (len) *len = 0; if (n) buf[0] = 0; return 0; }
    if (len) *len = strlen(v) + 1;
    if (strlen(v) + 1 > n) return 34;
    strcpy_n(buf, v);
    return 0;
}
WIN(WCHAR *, _wgetenv, (const WCHAR *w)) {
    char *n = w_to_u8_dup(w);
    const char *v = env_get(n);
    free(n);
    return v ? u8_to_w_dup(v) : NULL;      /* leaks a little: the caller gets a stable copy */
}
WIN(int, _putenv, (const char *s)) {
    const char *eq = strchr(s, '=');
    if (!eq) return -1;
    char name[128];
    size_t l = (size_t)(eq - s);
    if (l >= sizeof(name)) return -1;
    memcpy(name, s, l);
    name[l] = 0;
    return env_set(name, eq[1] ? eq + 1 : NULL);
}
WIN_ALIAS("putenv", _putenv);
WIN(int, _putenv_s, (const char *n, const char *v)) { return env_set(n, v) < 0 ? 22 : 0; }
WIN(int, _wputenv, (const WCHAR *w)) { char *a = w_to_u8_dup(w); int r = w__putenv(a); free(a); return r; }
WIN(int, _dupenv_s, (char **buf, size_t *len, const char *name)) {
    const char *v = env_get(name);
    *buf = v ? strdup_n(v) : NULL;
    if (len) *len = v ? strlen(v) + 1 : 0;
    return 0;
}
WIN(int, system, (const char *cmd)) { if (!cmd) return 0; set_errno_w(2); return -1; }   /* no command interpreter to hand it to */
WIN(void, _splitpath, (const char *path, char *drive, char *dir, char *fname, char *ext)) {
    const char *p = path;
    if (drive) { if (p[0] && p[1] == ':') { drive[0] = p[0]; drive[1] = ':'; drive[2] = 0; } else drive[0] = 0; }
    if (p[0] && p[1] == ':') p += 2;
    const char *last = NULL;
    for (const char *q = p; *q; q++) if (*q == '\\' || *q == '/') last = q;
    const char *name = last ? last + 1 : p;
    if (dir) { size_t l = last ? (size_t)(last + 1 - p) : 0; memcpy(dir, p, l); dir[l] = 0; }
    const char *dot = strrchr(name, '.');
    if (fname) { size_t l = dot ? (size_t)(dot - name) : strlen(name); memcpy(fname, name, l); fname[l] = 0; }
    if (ext) { if (dot) strcpy_n(ext, dot); else ext[0] = 0; }
}
WIN(void, _makepath, (char *out, const char *drive, const char *dir, const char *fname, const char *ext)) {
    out[0] = 0;
    if (drive && *drive) { strcat_n(out, drive, 260); if (!strchr(drive, ':')) strcat_n(out, ":", 260); }
    if (dir && *dir) { strcat_n(out, dir, 260); size_t l = strlen(out); if (out[l - 1] != '\\' && out[l - 1] != '/') strcat_n(out, "\\", 260); }
    if (fname) strcat_n(out, fname, 260);
    if (ext && *ext) { if (*ext != '.') strcat_n(out, ".", 260); strcat_n(out, ext, 260); }
}

/* ---- math ---- */
#define M1(name) WIN(double, name, (double x)) { return name(x); }
#define M2(name) WIN(double, name, (double x, double y)) { return name(x, y); }
#define F1(name, base) WIN(float, name, (float x)) { return (float)base((double)x); }
#define F2(name, base) WIN(float, name, (float x, float y)) { return (float)base((double)x, (double)y); }
M1(acos) M1(asin) M1(atan) M1(cos) M1(sin) M1(tan) M1(cosh) M1(sinh) M1(tanh) M1(exp) M1(log) M1(log10)
M1(sqrt) M1(ceil) M1(floor) M1(fabs) M1(acosh) M1(asinh) M1(atanh) M1(cbrt) M1(exp2) M1(expm1) M1(log1p) M1(log2) M1(round) M1(trunc)
M2(atan2) M2(pow) M2(fmod) M2(hypot) M2(fmax) M2(fmin) M2(copysign)
F1(acosf, acos) F1(asinf, asin) F1(atanf, atan) F1(cosf, cos) F1(sinf, sin) F1(tanf, tan) F1(coshf, cosh) F1(sinhf, sinh) F1(tanhf, tanh)
F1(expf, exp) F1(logf, log) F1(log10f, log10) F1(sqrtf, sqrt) F1(ceilf, ceil) F1(floorf, floor) F1(fabsf, fabs) F1(cbrtf, cbrt) F1(exp2f, exp2)
F1(expm1f, expm1) F1(log1pf, log1p) F1(log2f, log2) F1(roundf, round) F1(truncf, trunc) F1(asinhf, asinh) F1(acoshf, acosh) F1(atanhf, atanh)
F2(atan2f, atan2) F2(powf, pow) F2(fmodf, fmod) F2(hypotf, hypot) F2(fmaxf, fmax) F2(fminf, fmin) F2(copysignf, copysign)
WIN(double, ldexp, (double x, int e)) { return ldexp(x, e); }
WIN(double, scalbn, (double x, int e)) { return scalbn(x, e); }
WIN(double, _scalb, (double x, long e)) { return scalbn(x, (int)e); }
WIN(float, ldexpf, (float x, int e)) { return (float)ldexp((double)x, e); }
WIN(double, frexp, (double x, int *e)) { return frexp(x, e); }
WIN(float, frexpf, (float x, int *e)) { return (float)frexp((double)x, e); }
WIN(double, modf, (double x, double *ip)) { return modf(x, ip); }
WIN(float, modff, (float x, float *ip)) { double d; double f = modf((double)x, &d); *ip = (float)d; return (float)f; }
WIN(long, lrint, (double x)) { return (long)lrint(x); }
WIN(long long, llrint, (double x)) { return (long long)lrint(x); }
WIN(long, lrintf, (float x)) { return (long)lrint((double)x); }
WIN(double, rint, (double x)) { double r = round(x); if (fabs(x - trunc(x)) == 0.5 && fmod(r, 2) != 0) r -= copysign(1.0, x); return r; }
WIN_ALIAS("nearbyint", rint);
WIN(float, rintf, (float x)) { return (float)w_rint((double)x); }
WIN(long, lround, (double x)) { return (long)round(x); }
WIN(long long, llround, (double x)) { return (long long)round(x); }
WIN(long, lroundf, (float x)) { return (long)round((double)x); }
WIN(double, fma, (double x, double y, double z)) { return x * y + z; }
WIN(float, fmaf, (float x, float y, float z)) { return (float)((double)x * y + z); }
WIN(double, fdim, (double x, double y)) { return x > y ? x - y : 0; }
WIN(double, remainder, (double x, double y)) { double q = w_rint(x / y); return x - q * y; }
WIN(double, nan, (const char *s)) { (void)s; return NAN; }
WIN(double, logb, (double x)) { int e; if (x == 0) return -HUGE_VAL; frexp(x, &e); return e - 1; }
WIN(int, ilogb, (double x)) { int e; if (x == 0) return INT32_MIN; frexp(x, &e); return e - 1; }
WIN(double, nextafter, (double x, double y)) {
    if (isnan(x) || isnan(y)) return NAN;
    if (x == y) return y;
    if (x == 0) return copysign(4.9406564584124654e-324, y);
    union { double d; int64_t i; } u = { x };
    if ((y > x) == (x > 0)) u.i++; else u.i--;
    return u.d;
}
WIN_ALIAS("_nextafter", nextafter);
WIN_ALIAS("_logb", logb);
WIN_ALIAS("_copysign", copysign);
WIN_ALIAS("_hypot", hypot);
WIN(double, _chgsign, (double x)) { return -x; }
WIN(int, _finite, (double x)) { return isfinite(x); }
WIN(int, _isnan, (double x)) { return isnan(x); }
WIN(int, _fpclass, (double x)) {
    if (isnan(x)) return 2;
    if (isinf(x)) return x < 0 ? 4 : 0x200;
    if (x == 0) return signbit(x) ? 0x20 : 0x40;
    return x < 0 ? 8 : 0x100;
}
/* UCRT classification helpers behind fpclassify() and friends: FP_NAN 2, FP_INFINITE 1, FP_ZERO 0, FP_NORMAL -1, FP_SUBNORMAL -2. */
WIN(short, _dclass, (double x)) { if (isnan(x)) return 2; if (isinf(x)) return 1; if (x == 0) return 0; return fabs(x) < 2.2250738585072014e-308 ? -2 : -1; }
WIN(short, _fdclass, (float x)) { return w__dclass((double)x); }
WIN(short, _dsign, (double x)) { return signbit(x) ? 0x8000 : 0; }
WIN(short, _fdsign, (float x)) { return signbit(x) ? 0x8000 : 0; }

/* ---- time ---- */
struct wtm { int sec, min, hour, mday, mon, year, wday, yday, isdst; };

static void to_wtm(const struct tm *t, struct wtm *w) {
    w->sec = t->tm_sec; w->min = t->tm_min; w->hour = t->tm_hour; w->mday = t->tm_mday; w->mon = t->tm_mon;
    w->year = t->tm_year; w->wday = t->tm_wday; w->yday = t->tm_yday; w->isdst = 0;
}
static struct wtm g_tm_buf;
WIN(int64_t, _time64, (int64_t *out)) { int64_t t = time(NULL); if (out) *out = t; return t; }
WIN_ALIAS("time", _time64);
WIN(struct wtm *, _gmtime64, (const int64_t *t)) {
    struct tm tm;
    if (*t < 0) { set_errno_w(W_EINVAL); return NULL; }
    gmtime_r(t, &tm);
    to_wtm(&tm, &g_tm_buf);
    return &g_tm_buf;
}
WIN_ALIAS("gmtime", _gmtime64);
WIN_ALIAS("localtime", _gmtime64);      /* the RTC already keeps local time */
WIN_ALIAS("_localtime64", _gmtime64);
WIN(int, _gmtime64_s, (struct wtm *out, const int64_t *t)) {
    struct wtm *r = w__gmtime64(t);
    if (!r) return W_EINVAL;
    *out = *r;
    return 0;
}
WIN_ALIAS("_localtime64_s", _gmtime64_s);
WIN(int64_t, _mktime64, (struct wtm *w)) {
    struct tm tm = { .tm_sec = w->sec, .tm_min = w->min, .tm_hour = w->hour, .tm_mday = w->mday, .tm_mon = w->mon, .tm_year = w->year };
    int64_t t = timegm(&tm);
    struct tm norm;
    gmtime_r(&t, &norm);
    to_wtm(&norm, w);
    return t;
}
WIN_ALIAS("mktime", _mktime64);
WIN_ALIAS("_mkgmtime64", _mktime64);
WIN(double, _difftime64, (int64_t a, int64_t b)) { return (double)(a - b); }
WIN_ALIAS("difftime", _difftime64);
WIN(int64_t, clock, (void)) { return uptime(); }
WIN(void, _ftime64, (int64_t *tb)) { tb[0] = time(NULL); ((uint16_t *)tb)[4] = (uint16_t)(uptime() % 1000); ((int16_t *)tb)[5] = 0; ((int16_t *)tb)[6] = 0; }
WIN(void, _tzset, (void)) {}
static long g_timezone;
static int g_daylight;
static char *g_tzname[2] = { "UTC", "UTC" };
WIN(long *, __p__timezone, (void)) { return &g_timezone; }
WIN(int *, __p__daylight, (void)) { return &g_daylight; }
WIN(char **, __p__tzname, (void)) { return g_tzname; }
WIN(int, _get_timezone, (long *t)) { *t = 0; return 0; }
WIN(int, _get_daylight, (int *d)) { *d = 0; return 0; }
WIN_DATA("_timezone", g_timezone);
WIN_DATA("_daylight", g_daylight);
WIN_DATA("_tzname", g_tzname);

static const char *const g_days[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
static const char *const g_months[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };

WIN(size_t, strftime, (char *buf, size_t max, const char *fmt, const struct wtm *t)) {
    size_t o = 0;
    char tmp[64];
#define PUT(...) do { int n_ = snprintf(tmp, sizeof(tmp), __VA_ARGS__); if (o + (size_t)n_ >= max) return 0; memcpy(buf + o, tmp, (size_t)n_); o += (size_t)n_; } while (0)
    for (; *fmt; fmt++) {
        if (*fmt != '%') { if (o + 1 >= max) return 0; buf[o++] = *fmt; continue; }
        fmt++;
        if (*fmt == '#' || *fmt == '-') fmt++;
        int wd = t->wday % 7, mo = t->mon % 12;
        switch (*fmt) {
        case 'a': PUT("%.3s", g_days[wd]); break;
        case 'A': PUT("%s", g_days[wd]); break;
        case 'b': case 'h': PUT("%.3s", g_months[mo]); break;
        case 'B': PUT("%s", g_months[mo]); break;
        case 'c': PUT("%.3s %.3s %2d %02d:%02d:%02d %d", g_days[wd], g_months[mo], t->mday, t->hour, t->min, t->sec, t->year + 1900); break;
        case 'C': PUT("%02d", (t->year + 1900) / 100); break;
        case 'd': PUT("%02d", t->mday); break;
        case 'D': PUT("%02d/%02d/%02d", t->mon + 1, t->mday, t->year % 100); break;
        case 'e': PUT("%2d", t->mday); break;
        case 'F': PUT("%d-%02d-%02d", t->year + 1900, t->mon + 1, t->mday); break;
        case 'H': PUT("%02d", t->hour); break;
        case 'I': PUT("%02d", t->hour % 12 ? t->hour % 12 : 12); break;
        case 'j': PUT("%03d", t->yday + 1); break;
        case 'm': PUT("%02d", t->mon + 1); break;
        case 'M': PUT("%02d", t->min); break;
        case 'n': PUT("\n"); break;
        case 'p': PUT("%s", t->hour < 12 ? "AM" : "PM"); break;
        case 'r': PUT("%02d:%02d:%02d %s", t->hour % 12 ? t->hour % 12 : 12, t->min, t->sec, t->hour < 12 ? "AM" : "PM"); break;
        case 'R': PUT("%02d:%02d", t->hour, t->min); break;
        case 'S': PUT("%02d", t->sec); break;
        case 't': PUT("\t"); break;
        case 'T': case 'X': PUT("%02d:%02d:%02d", t->hour, t->min, t->sec); break;
        case 'u': PUT("%d", wd ? wd : 7); break;
        case 'U': PUT("%02d", (t->yday + 7 - wd) / 7); break;
        case 'w': PUT("%d", wd); break;
        case 'W': PUT("%02d", (t->yday + 7 - (wd + 6) % 7) / 7); break;
        case 'x': PUT("%02d/%02d/%02d", t->mon + 1, t->mday, t->year % 100); break;
        case 'y': PUT("%02d", t->year % 100); break;
        case 'Y': PUT("%d", t->year + 1900); break;
        case 'z': PUT("+0000"); break;
        case 'Z': PUT("UTC"); break;
        case '%': PUT("%%"); break;
        default: PUT("%%%c", *fmt);
        }
    }
    if (o >= max) return 0;
    buf[o] = 0;
    return o;
#undef PUT
}
WIN(size_t, wcsftime, (WCHAR *buf, size_t max, const WCHAR *fmt, const struct wtm *t)) {
    char *f = w_to_u8_dup(fmt);
    char *tmp = malloc(max * 4 + 4);
    size_t n = tmp ? w_strftime(tmp, max * 4 + 4, f, t) : 0;
    size_t units = 0;
    if (n) {
        units = u8_to_u16(tmp, (ptrdiff_t)n, NULL, 0);
        if (units >= max) units = 0;
        else { u8_to_u16(tmp, (ptrdiff_t)n, buf, max); buf[units] = 0; }
    }
    free(f);
    free(tmp);
    return units;
}
WIN(char *, asctime, (const struct wtm *t)) {
    static char buf[32];
    snprintf(buf, sizeof(buf), "%.3s %.3s %2d %02d:%02d:%02d %d\n", g_days[t->wday % 7], g_months[t->mon % 12], t->mday, t->hour, t->min, t->sec, t->year + 1900);
    return buf;
}
WIN(char *, _ctime64, (const int64_t *t)) { struct wtm *w = w__gmtime64(t); return w ? w_asctime(w) : NULL; }
WIN_ALIAS("ctime", _ctime64);
WIN(int, asctime_s, (char *buf, size_t n, const struct wtm *t)) { if (n < 26) return 22; strcpy_n(buf, w_asctime(t)); return 0; }
WIN(int, _ctime64_s, (char *buf, size_t n, const int64_t *t)) { if (n < 26) return 22; char *s = w__ctime64(t); if (!s) return 22; strcpy_n(buf, s); return 0; }

/* ---- locale: one "C" locale, UTF-8 text ---- */
WIN(char *, setlocale, (int cat, const char *loc)) { (void)cat; (void)loc; return "C"; }
WIN(WCHAR *, _wsetlocale, (int cat, const WCHAR *loc)) { (void)cat; (void)loc; static WCHAR c[] = { 'C', 0 }; return c; }
struct wlconv {
    char *decimal_point, *thousands_sep, *grouping, *int_curr_symbol, *currency_symbol, *mon_decimal_point, *mon_thousands_sep, *mon_grouping, *positive_sign, *negative_sign;
    char int_frac_digits, frac_digits, p_cs_precedes, p_sep_by_space, n_cs_precedes, n_sep_by_space, p_sign_posn, n_sign_posn;
    WCHAR *_W_decimal_point, *_W_thousands_sep, *_W_int_curr_symbol, *_W_currency_symbol, *_W_mon_decimal_point, *_W_mon_thousands_sep, *_W_positive_sign, *_W_negative_sign;
};
WIN(struct wlconv *, localeconv, (void)) {
    static WCHAR dot[] = { '.', 0 }, none[] = { 0 };
    static struct wlconv lc;
    if (!lc.decimal_point) {
        lc = (struct wlconv){ ".", "", "", "", "", "", "", "", "", "", 127, 127, 127, 127, 127, 127, 127, 127, dot, none, none, none, none, none, none, none };
    }
    return &lc;
}
WIN(void *, _create_locale, (int cat, const char *loc)) { (void)cat; (void)loc; return calloc(1, 16); }
WIN(void, _free_locale, (void *l)) { free(l); }
WIN(void *, _get_current_locale, (void)) { static char l[16]; return l; }

/* ---- setjmp/longjmp: setjmp.S, Windows jmp_buf layout ---- */
WIN_ASM("_setjmp", winx_setjmp);
WIN_ASM("_setjmpex", winx_setjmp);
WIN_ASM("setjmp", winx_setjmp);
WIN_ASM("__intrinsic_setjmp", winx_setjmp);
WIN_ASM("__intrinsic_setjmpex", winx_setjmp);
WIN_ASM("longjmp", winx_longjmp);
WIN_ASM("_longjmpex", winx_longjmp);
