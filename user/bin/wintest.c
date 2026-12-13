/* wintest: runs the Windows test programs (built from tests/win) through winexe with known input
 * and checks their output and exit status. Part of the kernel's self-test. Programs that were
 * not built (no MinGW on the build machine, or a C runtime the toolchain lacks) are skipped. */
#include <prizma.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define DIR "Sistem:/Programlar/windows-test/"
#define OUT_MAX 8192

struct test {
    const char *program;        /* file name without variant and .exe */
    const char *args[4];
    const char *input;          /* stdin text, NULL for none */
    int exit_code;
    const char *expect;         /* exact merged stdout and stderr */
};

#include "wintest_cases.h"

/* Runs one program; returns 0 when output and exit status match. */
static int run(const char *path, const struct test *t, int *ran) {
    int in_pipe[2], out_pipe[2];
    if (pipe(in_pipe) < 0 || pipe(out_pipe) < 0) { printf("  pipe failed\n"); return 1; }
    const char *argv[6] = { path };
    int argc = 1;
    for (int i = 0; i < 4 && t->args[i]; i++) argv[argc++] = t->args[i];
    argv[argc] = NULL;
    int fds[3] = { in_pipe[0], out_pipe[1], out_pipe[1] };
    int pid = spawn_fds(path, argv, fds);
    close(in_pipe[0]);
    close(out_pipe[1]);
    if (pid < 0) { close(in_pipe[1]); close(out_pipe[0]); printf("  spawn failed: %s\n", strerror_tr(pid)); return 1; }
    *ran = 1;
    if (t->input) write_all(in_pipe[1], t->input, strlen(t->input));
    close(in_pipe[1]);
    static char out[OUT_MAX];
    size_t n = 0;
    for (;;) {
        int64_t r = read(out_pipe[0], out + n, OUT_MAX - 1 - n);
        if (r <= 0) break;
        n += (size_t)r;
        if (n >= OUT_MAX - 1) break;
    }
    out[n] = 0;
    close(out_pipe[0]);
    int status = -1;
    waitpid(pid, &status);
    int bad = 0;
    if (status != t->exit_code) { printf("  exit status %d, expected %d\n", status, t->exit_code); bad = 1; }
    if (strcmp(out, t->expect)) {
        printf("  output differs. got:\n%s\n  ---- expected:\n%s\n  ----\n", out, t->expect);
        bad = 1;
    }
    return bad;
}

/* Damaged and unsupported images: winexe must refuse each with a clear message and status 3. */
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v & 0xFFFF); put16(p + 2, v >> 16); }

static int run_bad(const uint8_t *good, size_t size, const char *what, int kind, const char *needle) {
    static uint8_t img[64 * 1024];
    if (size > sizeof(img)) return 0;
    memcpy(img, good, size);
    size_t len = size;
    uint32_t pe = le32(img + 0x3C);
    uint8_t *opt = img + pe + 24;
    uint8_t *sections = opt + (img[pe + 20] | img[pe + 21] << 8);
    switch (kind) {
    case 0: put16(img + pe + 4, 0x14c); break;                   /* 32-bit x86 */
    case 1: put16(img + pe + 4, 0xAA64); break;                  /* ARM64 */
    case 2: put16(opt, 0x10B); break;                            /* PE32 optional header */
    case 3: put32(opt + 0x70 + 14 * 8, 0x1000); break;           /* CLR header: a .NET program */
    case 4: len = 100; break;                                    /* cut off in the DOS stub */
    case 5: put32(sections + 20, 0x7FFFFFF0); break;             /* section data outside the file */
    case 6: put32(opt + 56, 0x40000000); break;                  /* an image far too big to map */
    case 7: put32(opt + 16, 0x7FFFFFF0); break;                  /* entry point outside the image */
    }
    const char *path = "Geçici:/winbad.exe";
    int fd = open_flags(path, PRIZMA_O_WRITE | PRIZMA_O_CREATE | PRIZMA_O_TRUNC);
    if (fd < 0) { printf("  cannot write %s\n", path); return 1; }
    write_all(fd, img, len);
    close(fd);
    int out_pipe[2];
    if (pipe(out_pipe) < 0) return 1;
    const char *argv[] = { path, NULL };
    int fds[3] = { -1, out_pipe[1], out_pipe[1] };
    int pid = spawn_fds(path, argv, fds);
    close(out_pipe[1]);
    char out[512];
    size_t n = 0;
    for (int64_t r; pid > 0 && n < sizeof(out) - 1 && (r = read(out_pipe[0], out + n, sizeof(out) - 1 - n)) > 0;) n += (size_t)r;
    out[n] = 0;
    close(out_pipe[0]);
    int status = -1;
    if (pid > 0) waitpid(pid, &status);
    unlink(path);
    int bad = status != 3 || !strstr(out, needle);
    printf("  [%s] refuses %s\n", bad ? "FAIL" : "PASS", what);
    if (bad) printf("    status %d, output: %s\n", status, out);
    return bad;
}

static int bad_image_tests(void) {
    int fd = open(DIR "hello-ucrt.exe");
    if (fd < 0) fd = open(DIR "hello-msvcrt.exe");
    if (fd < 0) return 0;
    static uint8_t good[64 * 1024];
    int64_t size = 0, r;
    while ((r = read(fd, good + size, sizeof(good) - (size_t)size)) > 0) size += r;
    close(fd);
    if (size <= 0 || size >= (int64_t)sizeof(good) - 1) return 0;
    int bad = 0;
    bad += run_bad(good, (size_t)size, "a 32-bit program", 0, "32 bit");
    bad += run_bad(good, (size_t)size, "an ARM program", 1, "ARM");
    bad += run_bad(good, (size_t)size, "a PE32 optional header", 2, "PE32");
    bad += run_bad(good, (size_t)size, "a .NET program", 3, ".NET");
    bad += run_bad(good, (size_t)size, "a truncated file", 4, "PE başlığı");
    bad += run_bad(good, (size_t)size, "a section outside the file", 5, "taşıyor");
    bad += run_bad(good, (size_t)size, "an image that is too big", 6, "sığmıyor");
    bad += run_bad(good, (size_t)size, "an entry point outside the image", 7, "giriş noktası");
    return bad;
}

/* winexe -v lists the imports it could not resolve. */
static int verbose_test(void) {
    const char *path = DIR "missing-ucrt.exe";
    struct prizma_stat st;
    if (stat(path, &st) < 0) path = DIR "missing-msvcrt.exe";
    if (stat(path, &st) < 0) return 0;
    int out_pipe[2];
    if (pipe(out_pipe) < 0) return 1;
    const char *argv[] = { "winexe", "-v", path, NULL };
    int fds[3] = { -1, out_pipe[1], out_pipe[1] };
    int pid = spawn_fds(PRIZMA_PROGRAMS "/winexe", argv, fds);
    close(out_pipe[1]);
    char out[512];
    size_t n = 0;
    for (int64_t r; pid > 0 && n < sizeof(out) - 1 && (r = read(out_pipe[0], out + n, sizeof(out) - 1 - n)) > 0;) n += (size_t)r;
    out[n] = 0;
    close(out_pipe[0]);
    int status = -1;
    if (pid > 0) waitpid(pid, &status);
    int bad = status != 0 || !strstr(out, "eksik: USER32.dll!MessageBoxA") || !strstr(out, "after");
    printf("  [%s] winexe -v lists missing imports\n", bad ? "FAIL" : "PASS");
    if (bad) printf("    status %d, output: %s\n", status, out);
    return bad;
}

int main(void) {
    static const char *const variants[] = { "msvcrt", "ucrt" };
    int failed = 0, ran_total = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        for (size_t v = 0; v < 2; v++) {
            char path[128];
            snprintf(path, sizeof(path), DIR "%s-%s.exe", cases[i].program, variants[v]);
            struct prizma_stat st;
            if (stat(path, &st) < 0) continue;
            int ran = 0;
            int bad = run(path, &cases[i], &ran);
            printf("  [%s] %s-%s\n", bad ? "FAIL" : "PASS", cases[i].program, variants[v]);
            failed += bad;
            ran_total += ran;
        }
    }
    if (!ran_total) { puts("  no Windows test programs installed, skipped"); return 0; }
    failed += bad_image_tests() + verbose_test();
    return failed != 0;
}
