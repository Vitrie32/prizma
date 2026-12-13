#include "vfs_internal.h"
#include <prizma/lib.h>
#include <prizma/mm.h>

static struct vnode root = { .name = "/", .type = PRIZMA_TYPE_DIR, .parent = &root };

struct vnode *vfs_root(void) { return &root; }

static struct vnode *find_child(struct vnode *dir, const char *name, size_t len) {
    for (struct vnode *n = dir->children; n; n = n->next)
        if (!strncmp(n->name, name, len) && !n->name[len]) return n;
    return NULL;
}

struct vnode *vfs_add_child(struct vnode *dir, const char *name, size_t len, uint32_t type) {
    if (!len || len >= PRIZMA_NAME_MAX || dir->type != PRIZMA_TYPE_DIR) return NULL;
    struct vnode *n = find_child(dir, name, len);
    if (n) return n->type == type ? n : NULL;

    n = kzalloc(sizeof(*n));
    if (!n) return NULL;
    memcpy(n->name, name, len);
    n->type = type;
    n->parent = dir;
    n->next = dir->children;
    dir->children = n;
    return n;
}

struct vnode *vfs_lookup(const char *path) {
    if (!path || *path != '/') return NULL;
    struct vnode *n = &root;
    while (*path) {
        while (*path == '/') path++;
        if (!*path) break;
        if (n->type != PRIZMA_TYPE_DIR) return NULL;
        const char *start = path;
        while (*path && *path != '/') path++;
        size_t len = path - start;
        if (len >= PRIZMA_NAME_MAX) return NULL;
        if (len == 1 && *start == '.') continue;
        if (len == 2 && !memcmp(start, "..", 2)) n = n->parent;
        else n = find_child(n, start, len);
        if (!n) return NULL;
    }
    return n;
}

int64_t vfs_read(struct vnode *node, uint64_t offset, void *buf, uint64_t len) {
    if (!node) return -PRIZMA_ENOENT;
    if (node->type != PRIZMA_TYPE_FILE) return -PRIZMA_EISDIR;
    if (offset >= node->size || !len) return 0;
    if (!buf) return -PRIZMA_EFAULT;
    if (len > node->size - offset) len = node->size - offset;
    memcpy(buf, node->data + offset, len);
    return len;
}

int vfs_readdir(struct vnode *dir, uint64_t index, struct prizma_dirent *out) {
    if (!dir || dir->type != PRIZMA_TYPE_DIR) return -PRIZMA_ENOTDIR;
    struct vnode *n = dir->children;
    while (n && index) {
        n = n->next;
        index--;
    }
    if (!n) return -PRIZMA_ENOENT;
    if (!out) return -PRIZMA_EFAULT;
    memcpy(out->name, n->name, sizeof(out->name));
    out->type = n->type;
    out->reserved = 0;
    out->size = n->size;
    return 0;
}
