#include "vfs_internal.h"
#include <prizma/boot.h>
#include <prizma/lib.h>
#include <prizma/log.h>

struct tar_header {
    char name[100], mode[8], uid[8], gid[8], size[12], mtime[12], checksum[8];
    char type, linkname[100], magic[6], version[2], uname[32], gname[32];
    char devmajor[8], devminor[8], prefix[155], pad[12];
};

#define BLOCK 512
_Static_assert(sizeof(struct tar_header) == BLOCK, "USTAR header size");

static size_t field_len(const char *field, size_t cap) {
    size_t len = 0;
    while (len < cap && field[len]) len++;
    return len;
}

/* The longest numeric field we decode is 12 octal digits (36 bits). */
static bool octal(const char *field, size_t len, uint64_t *value) {
    size_t i = 0;
    while (i < len && field[i] == ' ') i++;
    size_t start = i;
    *value = 0;
    while (i < len && field[i] >= '0' && field[i] <= '7')
        *value = *value * 8 + (field[i++] - '0');
    if (i == start) return false;
    while (i < len && (!field[i] || field[i] == ' ')) i++;
    return i == len;
}

static bool valid_header(const struct tar_header *h, uint64_t *size) {
    uint64_t checksum;
    if (memcmp(h->magic, "ustar", 5) || !octal(h->size, sizeof(h->size), size) ||
        !octal(h->checksum, sizeof(h->checksum), &checksum)) return false;
    const uint8_t *raw = (const uint8_t *)h;
    size_t pos = offsetof(struct tar_header, checksum);
    unsigned sum = 0;
    for (size_t i = 0; i < BLOCK; i++)
        sum += (i >= pos && i < pos + sizeof(h->checksum)) ? ' ' : raw[i];
    return sum == checksum;
}

static struct vnode *add_member(const struct tar_header *h, uint32_t type) {
    char path[sizeof(h->prefix) + 1 + sizeof(h->name) + 1];
    size_t prefix = field_len(h->prefix, sizeof(h->prefix));
    size_t name = field_len(h->name, sizeof(h->name));
    if (!name) return NULL;
    memcpy(path, h->prefix, prefix);
    if (prefix) path[prefix++] = '/';
    memcpy(path + prefix, h->name, name);
    path[prefix + name] = 0;

    const char *p = path;
    struct vnode *dir = initrd_root();
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *start = p;
        while (*p && *p != '/') p++;
        size_t len = p - start;
        while (*p == '/') p++;
        if (len == 1 && *start == '.') continue;
        if (len == 2 && !memcmp(start, "..", 2)) return NULL;
        dir = vfs_add_child(dir, start, len, *p ? PRIZMA_TYPE_DIR : type);
        if (!dir) return NULL;
    }
    return dir->type == type ? dir : NULL;
}

void vfs_init(void) {
    struct limine_file *f = boot_module("initrd.tar");
    if (!f) {
        LOG_INFO("Initrd: no module, empty root");
        return;
    }
    const uint8_t *p = f->address;
    uint64_t remaining = f->size, files = 0, bytes = 0;
    static const uint8_t zero[BLOCK];
    bool last_zero = false;
    while (remaining >= BLOCK) {
        const struct tar_header *h = (const void *)p;
        p += BLOCK;
        remaining -= BLOCK;
        if (!memcmp(h, zero, BLOCK)) {
            if (last_zero) {
                LOG_OK("Initrd: %lu files, %lu KiB", files, bytes / 1024);
                return;
            }
            last_zero = true;
            continue;
        }
        last_zero = false;
        uint64_t size;
        if (!valid_header(h, &size)) break;
        uint64_t padded = ALIGN_UP(size, BLOCK);
        if (padded > remaining) break;
        if (h->type == '0' || !h->type || h->type == '5') {
            uint32_t type = h->type == '5' ? PRIZMA_TYPE_DIR : PRIZMA_TYPE_FILE;
            struct vnode *n = add_member(h, type);
            if (!n) {
                LOG_INFO("Initrd: cannot mount entry at offset %lu", f->size - remaining - BLOCK);
            } else if (type == PRIZMA_TYPE_FILE) {
                if (!n->data) files++;
                bytes = bytes - n->size + size;
                n->data = p;
                n->size = size;
            }
        }
        p += padded;
        remaining -= padded;
    }
    LOG_INFO("Initrd: invalid or truncated archive after %lu files", files);
}
