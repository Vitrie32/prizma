#include <prizma.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char motd[] = "Prizma'ya hoş geldiniz! Welcome to Prizma!\n";
static int failures;

static void check(const char *name, bool pass) {
    printf("[%s] %s\n", pass ? "PASS" : "FAIL", name);
    if (!pass) failures++;
}

static void test_files(void) {
    static const char line[] = "utest: writing to stdout\n";
    check("write stdout", write(1, line, sizeof(line) - 1) == sizeof(line) - 1);

    int fd = open("Sistem:/Ayarlar/motd");
    char buf[sizeof(motd)];
    size_t used = 0;
    int64_t n = -1;
    if (fd >= 0) {
        while (used < sizeof(buf) && (n = read(fd, buf + used, sizeof(buf) - used)) > 0)
            used += n;
    }
    check("open and read exact motd to EOF", used == sizeof(motd) - 1 && n == 0 &&
          !memcmp(buf, motd, used));
    check("file descriptor is read-only", fd >= 0 && write(fd, "x", 1) < 0);
    if (fd >= 0) check("close motd", close(fd) == 0);

    struct prizma_stat info;
    check("stat motd", stat("Sistem:/Ayarlar/motd", &info) == 0 && info.type == PRIZMA_TYPE_FILE &&
          info.size == sizeof(motd) - 1);
    struct prizma_dirent entry;
    bool found = false;
    int err;
    for (uint64_t i = 0; !(err = readdir(PRIZMA_PROGRAMS, i, &entry)); i++)
        if (!strcmp(entry.name, "hello") && entry.type == PRIZMA_TYPE_FILE && entry.size)
            found = true;
    check("enumerate /bin", found && err == -PRIZMA_ENOENT);
    check("missing file", open("Sistem:/yok") == -PRIZMA_ENOENT);
    check("invalid write buffer", write(1, (void *)0x10, 1) == -PRIZMA_EFAULT);
}

static bool test_break(void) {
    intptr_t base = sbrk(0);
    if (base < 0 || sbrk(4097) != base) return false;
    volatile char *p = (void *)base;
    p[0] = 'a';
    p[4096] = 'b';
    return p[0] == 'a' && p[4096] == 'b' && sbrk(0) == base + 4097;
}

static bool test_alloc(void) {
    unsigned char *blocks[64] = {0};
    bool ok = true;
    for (size_t round = 0; round < 4 && ok; round++) {
        for (size_t i = 0; i < ARRAY_SIZE(blocks); i++) {
            size_t size = (i + 1) * 9 + round;
            blocks[i] = malloc(size);
            if (!blocks[i] || (uintptr_t)blocks[i] % 16) { ok = false; break; }
            memset(blocks[i], (int)i, size);
        }
        /* Visit each slot once in a different order than it was allocated. */
        for (size_t j = 0; j < ARRAY_SIZE(blocks); j++) {
            size_t i = (j * 17) % ARRAY_SIZE(blocks);
            if (blocks[i]) {
                for (size_t k = 0; k < (i + 1) * 9 + round; k++)
                    if (blocks[i][k] != i) ok = false;
                free(blocks[i]);
                blocks[i] = NULL;
            }
        }
    }
    unsigned char *p = calloc(17, 13);
    if (!p) return false;
    for (size_t i = 0; i < 17 * 13; i++)
        if (p[i]) ok = false;
    p[10] = 42;
    unsigned char *q = realloc(p, 500);
    if (!q) { free(p); return false; }
    ok = ok && q[10] == 42;
    free(q);
    return ok;
}

int main(void) {
    test_files();
    check("sbrk grow and write", test_break());
    check("allocator stress", test_alloc());
    check("getpid", getpid() > 0);

    int status = -1;
    const char *hello[] = { "Sistem:/Programlar/hello", "from", "utest", NULL };
    int pid = spawn(hello[0], hello);
    check("spawn hello and wait for status 0", pid > 0 && waitpid(pid, &status) == pid && status == 0);
    check("wait with no children", waitpid(-1, &status) == -PRIZMA_ECHILD);

    int64_t start = uptime();
    check("sleep 50 ms", start >= 0 && sleep(50) == 0 && uptime() - start >= 40);
    const char *crash[] = { "Sistem:/Programlar/crash", NULL };
    pid = spawn(crash[0], crash);
    status = 0;
    check("NULL fault kills child", pid > 0 && waitpid(pid, &status) == pid && status != 0);
    return failures != 0;
}
