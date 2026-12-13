#pragma once
/* winexe: runs Windows x64 console programs (PE32+) on Prizma.
 *
 * Programs call our functions through the Microsoft x64 calling convention (MS). Each exported
 * function is defined with WIN(), which also adds it to the "winexports" section; the import
 * resolver searches that section by function name. The DLL name only decides whether an import
 * is ours (kernel32, the C runtime, ...) or missing. */
#include <prizma.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MS __attribute__((ms_abi))
#define PAGE 4096UL

typedef uint8_t BYTE;
typedef uint16_t WORD, WCHAR;
typedef uint32_t DWORD, UINT;
typedef int32_t BOOL, LONG;
typedef int64_t LONGLONG;
typedef uint64_t ULONGLONG, ULONG_PTR;
typedef void *HANDLE;
#define TRUE 1
#define FALSE 0
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)

struct winexport { const char *name; void *addr; };

#define WIN_CAT2(a, b) a##b
#define WIN_CAT(a, b) WIN_CAT2(a, b)
#define WIN(ret, name, params) \
    ret MS w_##name params; \
    static const struct winexport e_##name __attribute__((section("winexports"), used)) = { #name, (void *)w_##name }; \
    ret MS w_##name params
/* Another name for an existing WIN() function (A/W pairs, CRT variants). */
#define WIN_ALIAS(str, fn) \
    static const struct winexport WIN_CAT(a_, __COUNTER__) __attribute__((section("winexports"), used)) = { str, (void *)w_##fn }
/* An exported variable (msvcrt data imports such as _fmode). */
#define WIN_DATA(str, var) \
    static const struct winexport WIN_CAT(d_, __COUNTER__) __attribute__((section("winexports"), used)) = { str, (void *)&(var) }

/* ---- Win32 error codes and errno values used in more than one file ---- */
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_PATH_NOT_FOUND 3
#define ERROR_ACCESS_DENIED 5
#define ERROR_INVALID_HANDLE 6
#define ERROR_NOT_ENOUGH_MEMORY 8
#define ERROR_NO_MORE_FILES 18
#define ERROR_HANDLE_EOF 38
#define ERROR_FILE_EXISTS 80
#define ERROR_INVALID_PARAMETER 87
#define ERROR_BROKEN_PIPE 109
#define ERROR_DISK_FULL 112
#define ERROR_INSUFFICIENT_BUFFER 122
#define ERROR_INVALID_NAME 123
#define ERROR_MOD_NOT_FOUND 126
#define ERROR_PROC_NOT_FOUND 127
#define ERROR_DIR_NOT_EMPTY 145
#define ERROR_ALREADY_EXISTS 183
#define ERROR_ENVVAR_NOT_FOUND 203
#define ERROR_NOT_SUPPORTED 50
#define ERROR_CALL_NOT_IMPLEMENTED 120
#define ERROR_NO_UNICODE_TRANSLATION 1113

#define W_ENOENT 2
#define W_EBADF 9
#define W_ENOMEM 12
#define W_EACCES 13
#define W_EEXIST 17
#define W_ENOTDIR 20
#define W_EINVAL 22
#define W_EMFILE 24
#define W_ENOSPC 28
#define W_EPIPE 32
#define W_EDOM 33
#define W_ERANGE 34
#define W_ENOTEMPTY 41
#define W_EILSEQ 42

/* ---- process-wide state (pe.c) ---- */
struct teb;
extern struct teb *g_teb;
extern uint8_t *g_image;           /* loaded image base */
extern uint32_t g_image_size;
extern const char *g_exe_path;     /* Prizma path of the program */
extern int g_argc;
extern char **g_argv;              /* UTF-8, argv[0] is the Windows-style program path */
extern bool g_verbose;
extern char *g_cmdline;            /* Windows command line, UTF-8 */
extern WCHAR *g_cmdlinew;
extern char *g_image_path_win;     /* "S:\\Programlar\\x.exe" */
#define PEWIN_BASE 0x140000000UL
void env_init(void);

void set_last_error(DWORD e);
DWORD get_last_error(void);
void set_errno_w(int e);           /* CRT errno (Windows values) */
int *errno_ptr(void);
DWORD err_from_prizma(int64_t r);  /* negative PRIZMA_E* -> Win32 error */
int errno_from_prizma(int64_t r);  /* negative PRIZMA_E* -> CRT errno */
_Noreturn void win_exit(int code); /* flushes the CRT, then ends the process */
void win_fatal(const char *msg);   /* Turkish message on stderr, exit status 3 */

/* ---- UTF-8 / UTF-16 (wstr.c) ---- */
size_t u16_to_u8(const WCHAR *w, ptrdiff_t wlen, char *out, size_t cap); /* wlen -1: NUL terminated; counts the NUL then */
size_t u8_to_u16(const char *s, ptrdiff_t slen, WCHAR *out, size_t cap);
char *w_to_u8_dup(const WCHAR *w);   /* malloc'd */
WCHAR *u8_to_w_dup(const char *s);
size_t wlen(const WCHAR *w);

/* ---- paths and handles (k32file.c) ---- */
int path_win_to_prizma(const char *in, char *out, size_t cap);   /* 0 or -PRIZMA_E* */
void path_prizma_to_win(const char *in, char *out, size_t cap);
int win_getcwd(char *out, size_t cap);                           /* Windows form, UTF-8 */

enum { H_FREE, H_FILE, H_FIND, H_PROC, H_THREAD, H_EVENT };
struct hobj {
    int kind;
    int fd;                 /* H_FILE */
    bool is_std;            /* console handle: never closed */
    int pid;                /* H_PROC */
    DWORD exit_code;        /* H_PROC */
    bool done;              /* H_PROC finished, H_EVENT signalled */
    bool manual;            /* H_EVENT */
    char *dir, *pattern;    /* H_FIND */
    uint64_t index;
    bool pipe;              /* H_FILE: a pipe end */
    uint32_t oflags;        /* H_FILE: PRIZMA_O_* it was opened with */
    char *path;             /* H_FILE: Prizma path (SetEndOfFile reopens it) */
};
HANDLE h_alloc(int kind);
struct hobj *h_get(HANDLE h);
void h_free(HANDLE h);
HANDLE h_for_fd(int fd);            /* handle wrapping an already open fd (also CRT _get_osfhandle) */
int h_fd(HANDLE h);                 /* fd of a file handle, -1 otherwise */
int parse_cmdline(const char *cmd, char ***argv_out);   /* Windows rules; returns argc, one malloc'd block */

/* ---- C runtime pieces other files need ---- */
struct wfile {                      /* 48 bytes: msvcrt programs index the array behind __iob_func() */
    uint8_t *buf;
    int pos, len, cap;              /* read: pos..len valid; write: len bytes pending */
    int fd, flags, unget;
    char *tmpname;
    uint64_t pad;
};
_Static_assert(sizeof(struct wfile) == 48, "msvcrt FILE stride");
extern struct wfile g_iob[3];
void crt_flush_all(void);

typedef struct {
    int (*put)(void *ctx, const char *s, size_t n);   /* nonzero: output failed */
    void *ctx;
    size_t count;
    bool failed;
} sink_t;
typedef __builtin_ms_va_list ms_va_list;
int fmt_engine(sink_t *out, const char *fmt, bool wide_fmt, ms_va_list ap);
int scan_engine(int (*getc_fn)(void *), void (*ungetc_fn)(void *, int), void *ctx, const char *fmt, ms_va_list ap);

/* ---- time helpers (k32sys.c) ---- */
uint64_t filetime_now(void);        /* 100 ns ticks since 1601 */

/* Small helpers: our libc has no strdup/strcat. */
static inline char *strdup_n(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}
static inline void strcat_n(char *dst, const char *src, size_t cap) {
    size_t l = strlen(dst);
    size_t n = strlen(src);
    if (l + n + 1 > cap) n = cap > l + 1 ? cap - l - 1 : 0;
    memcpy(dst + l, src, n);
    dst[l + n] = 0;
}
static inline void strcpy_n(char *dst, const char *src) { memcpy(dst, src, strlen(src) + 1); }

/* ---- environment (k32sys.c): NULL-terminated "NAME=value" strings in UTF-8, also the CRT's _environ ---- */
extern char **g_environ;
const char *env_get(const char *name);
int env_set(const char *name, const char *value);   /* value NULL removes; 0 or -1 */
void *win_find_export(const char *name);            /* pe.c: our implementation of a DLL function */

double crt_strtod(const char *s, char **end);                  /* crt_lib.c */
uint32_t w_upper(uint32_t c);                                  /* k32sys.c: Unicode simple case mapping */
uint32_t w_lower(uint32_t c);

/* An exported symbol defined in assembly (setjmp.S). */
#define WIN_ASM(str, sym) \
    extern char sym[]; \
    static const struct winexport WIN_CAT(s_, __COUNTER__) __attribute__((section("winexports"), used)) = { str, (void *)sym }

extern void *g_unhandled_filter;                               /* k32sys.c: SetUnhandledExceptionFilter */
extern void *g_exception_dir;                                  /* seh.c: the image's .pdata */
extern uint32_t g_exception_dir_size;
