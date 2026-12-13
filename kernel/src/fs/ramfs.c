#include <prizma/vfs.h>
#include <prizma/lib.h>
#include <prizma/mm.h>

/* Files in kernel memory. Contents live in a kmalloc'd buffer that grows by doubling. */

#define RAMFS_FILE_MAX (64UL * 1024 * 1024)

static int64_t ram_read(struct vnode *n, uint64_t off, void *buf, uint64_t len) {
    memcpy(buf, n->buf + off, len);
    return (int64_t)len;
}

static int reserve(struct vnode *n, uint64_t size) {
    if (size <= n->cap) return 0;
    if (size > RAMFS_FILE_MAX) return -PRIZMA_ENOSPC;
    uint64_t cap = n->cap ? n->cap : 256;
    while (cap < size) cap *= 2;
    uint8_t *b = krealloc(n->buf, cap);
    if (!b) return -PRIZMA_ENOSPC;
    n->buf = b;
    n->cap = cap;
    return 0;
}

static int64_t ram_write(struct vnode *n, uint64_t off, const void *buf, uint64_t len) {
    if (off + len < off) return -PRIZMA_EINVAL;
    int r = reserve(n, off + len);
    if (r) return r;
    if (off > n->size) memset(n->buf + n->size, 0, off - n->size); /* a hole reads as zeros */
    memcpy(n->buf + off, buf, len);
    if (off + len > n->size) n->size = off + len;
    return (int64_t)len;
}

static int ram_truncate(struct vnode *n, uint64_t size) {
    int r = reserve(n, size);
    if (r) return r;
    if (size > n->size) memset(n->buf + n->size, 0, size - n->size);
    n->size = size;
    return 0;
}

static int ram_create(struct vnode *dir, const char *name, uint32_t type, struct vnode **out) {
    struct vnode *n = vfs_add_child(dir, name, strlen(name), type);
    if (!n) return -PRIZMA_ENOMEM;
    n->loaded = true;
    *out = n;
    return 0;
}

static int ram_unlink(struct vnode *n) {
    vfs_detach(n);
    return 0; /* the vnode itself stays allocated: an open file may still point at it */
}

static int ram_rename(struct vnode *n, struct vnode *new_dir, const char *new_name) {
    vfs_detach(n);
    strncpy(n->name, new_name, sizeof(n->name) - 1);
    n->name[sizeof(n->name) - 1] = 0;
    vfs_attach(new_dir, n);
    return 0;
}

static const struct vnode_ops ramfs_ops = {
    .read = ram_read, .write = ram_write, .truncate = ram_truncate,
    .create = ram_create, .unlink = ram_unlink, .rename = ram_rename,
};

struct vnode *ramfs_create_root(void) {
    struct vnode *r = kzalloc(sizeof(*r));
    if (!r) return NULL;
    strncpy(r->name, "/", sizeof(r->name));
    r->type = PRIZMA_TYPE_DIR;
    r->ops = &ramfs_ops;
    r->fs = r;
    r->loaded = true;
    return r;
}
