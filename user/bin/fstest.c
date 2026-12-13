/* File system tests for the writable volumes: Ev: (FAT32 on the disk, or RAM without one)
 * and Geçici: (RAM). Leaves "Ev:/Kalıcı dosya.txt" behind so the build can check the disk image
 * with independent host tools (mtools, fsck.fat). Exits 0 iff every check passes. */
#include <prizma.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

static void check(const char *name, bool pass) {
    printf("[%s] %s\n", pass ? "PASS" : "FAIL", name);
    if (!pass) failures++;
}

static bool write_file(const char *path, const void *data, size_t len, uint32_t flags) {
    int fd = open_flags(path, flags);
    if (fd < 0) return false;
    bool ok = write(fd, data, len) == (int64_t)len;
    return close(fd) == 0 && ok;
}

/* Reads a whole file into buf; returns its length or -1. */
static int64_t read_file(const char *path, void *buf, size_t max) {
    int fd = open(path);
    if (fd < 0) return -1;
    size_t used = 0;
    int64_t n;
    while (used < max && (n = read(fd, (char *)buf + used, max - used)) > 0) used += (size_t)n;
    close(fd);
    return (int64_t)used;
}

static bool listed(const char *dir, const char *name, uint32_t type) {
    struct prizma_dirent e;
    for (uint64_t i = 0; !readdir(dir, i, &e); i++)
        if (!strcmp(e.name, name) && e.type == type) return true;
    return false;
}

static void suite(const char *root) {
    char path[256], path2[256], buf[512];
    printf("-- %s\n", root);
    const uint32_t create = PRIZMA_O_WRITE | PRIZMA_O_CREATE | PRIZMA_O_TRUNC;

    snprintf(path, sizeof(path), "%s/notlar.txt", root);
    static const char text[] = "Merhaba, dünya! İçerik kalıcı mı?\n";
    check("create and write", write_file(path, text, sizeof(text) - 1, create));
    check("read back", read_file(path, buf, sizeof(buf)) == sizeof(text) - 1 && !memcmp(buf, text, sizeof(text) - 1));
    check("append", write_file(path, "ek\n", 3, PRIZMA_O_WRITE | PRIZMA_O_APPEND) &&
          read_file(path, buf, sizeof(buf)) == sizeof(text) + 2 && !memcmp(buf + sizeof(text) - 1, "ek\n", 3));
    struct prizma_stat st;
    check("stat size", stat(path, &st) == 0 && st.size == sizeof(text) + 2);

    int fd = open_flags(path, PRIZMA_O_READ | PRIZMA_O_WRITE);
    check("seek and overwrite", fd >= 0 && seek(fd, 0, PRIZMA_SEEK_SET) == 0 && write(fd, "MERHABA", 7) == 7 &&
          seek(fd, -3, PRIZMA_SEEK_END) == (int64_t)sizeof(text) - 1 && read(fd, buf, 3) == 3 && !memcmp(buf, "ek\n", 3));
    if (fd >= 0) close(fd);
    check("truncate on open", write_file(path, "", 0, create) && stat(path, &st) == 0 && st.size == 0);
    check("read-only fd rejects writes", (fd = open(path)) >= 0 && write(fd, "x", 1) < 0);
    if (fd >= 0) close(fd);

    /* Several clusters with a pattern that shows misplaced blocks. */
    size_t big = 300 * 1024 + 123;
    uint8_t *data = malloc(big), *back = malloc(big);
    for (size_t i = 0; i < big; i++) data[i] = (uint8_t)(i * 7 + i / 511);
    snprintf(path2, sizeof(path2), "%s/büyük dosya.bin", root);
    check("large file write", data && back && write_file(path2, data, big, create));
    check("large file read", read_file(path2, back, big) == (int64_t)big && !memcmp(data, back, big));
    free(data);
    free(back);

    snprintf(path, sizeof(path), "%s/Klasör Bir", root);
    check("mkdir", mkdir(path) == 0 && listed(root, "Klasör Bir", PRIZMA_TYPE_DIR));
    check("mkdir existing fails", mkdir(path) == -PRIZMA_EEXIST);
    snprintf(path2, sizeof(path2), "%s/Klasör Bir/iç.txt", root);
    check("file in subdirectory", write_file(path2, "iç", 3, create) && listed(path, "iç.txt", PRIZMA_TYPE_FILE));
    check("unlink non-empty dir fails", unlink(path) == -PRIZMA_ENOTEMPTY);

    char moved[256];
    snprintf(moved, sizeof(moved), "%s/taşındı.txt", root);
    check("rename across directories", rename(path2, moved) == 0 && !listed(path, "iç.txt", PRIZMA_TYPE_FILE) &&
          read_file(moved, buf, sizeof(buf)) == 3 && !memcmp(buf, "iç", 3));
    snprintf(path2, sizeof(path2), "%s/Klasör İki", root);
    check("rename directory", rename(path, path2) == 0 && listed(root, "Klasör İki", PRIZMA_TYPE_DIR) &&
          !listed(root, "Klasör Bir", PRIZMA_TYPE_DIR));
    snprintf(path, sizeof(path), "%s/Klasör İki/alt", root);
    char deeper[256];
    snprintf(deeper, sizeof(deeper), "%s/alt", root);
    check("move directory up and keep contents", mkdir(path) == 0 && write_file("Geçici:/x", "", 0, create) &&
          rename(path, deeper) == 0 && listed(root, "alt", PRIZMA_TYPE_DIR));
    check("rename onto existing fails", rename(moved, deeper) == -PRIZMA_EEXIST);
    check("unlink file", unlink(moved) == 0 && open(moved) == -PRIZMA_ENOENT);
    check("unlink empty dirs", unlink(deeper) == 0 && unlink(path2) == 0);
    snprintf(path, sizeof(path), "%s/büyük dosya.bin", root);
    check("unlink large file", unlink(path) == 0);

    char longname[256];
    int pos = snprintf(longname, sizeof(longname), "%s/", root);
    for (int i = 0; i < 40; i++) longname[pos++] = (char)('a' + i % 26);
    snprintf(longname + pos, sizeof(longname) - pos, "_çok_uzun_ad.txt");
    check("long name", write_file(longname, "u", 1, create) && unlink(longname) == 0);
    snprintf(path, sizeof(path), "%s/bad:name", root);
    check("invalid name rejected", open_flags(path, create) == -PRIZMA_EINVAL);
}

int main(void) {
    suite("Geçici:");
    suite("Ev:");

    check("system files are read-only", open_flags("Sistem:/Ayarlar/motd", PRIZMA_O_WRITE) == -PRIZMA_EROFS &&
          mkdir("Sistem:/Programlar/x") == -PRIZMA_EROFS && unlink("Sistem:/Ayarlar/motd") == -PRIZMA_EROFS);
    check("rename between file systems fails", write_file("Geçici:/a", "a", 1, PRIZMA_O_WRITE | PRIZMA_O_CREATE) &&
          rename("Geçici:/a", "Ev:/a") == -PRIZMA_EXDEV);

    /* A program copied to the disk must run from there. */
    static char exe[64 * 1024];
    int64_t n = read_file("Sistem:/Programlar/hello", exe, sizeof(exe));
    check("copy a program to Ev:", n > 0 && write_file("Ev:/hello", exe, (size_t)n,
          PRIZMA_O_WRITE | PRIZMA_O_CREATE | PRIZMA_O_TRUNC));
    const char *argv[] = { "hello", "diskten", NULL };
    int status = -1, pid = spawn("Ev:/hello", argv);
    check("run a program from Ev:", pid > 0 && waitpid(pid, &status) == pid && status == 0);
    unlink("Ev:/hello");

    static const char keep[] = "Bu dosya yeniden başlatmadan sonra da durmalı.\n";
    check("leave a file for the host check", write_file("Ev:/Kalıcı dosya.txt", keep, sizeof(keep) - 1,
          PRIZMA_O_WRITE | PRIZMA_O_CREATE | PRIZMA_O_TRUNC));

    printf("%s: %d failure(s)\n", failures ? "FAIL" : "PASS", failures);
    return failures ? 1 : 0;
}
