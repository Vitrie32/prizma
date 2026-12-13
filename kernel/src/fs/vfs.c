#include "vfs_internal.h"
#include <prizma/lib.h>
#include <prizma/log.h>
#include <prizma/mm.h>
#include <prizma/sched.h>

/* The root holds one directory per volume ("Sistem", "Ev", "Geçici"); user programs never see it,
 * they write "Ev:/Belgeler" and the system call layer turns that into "/Ev/Belgeler". */
static struct vnode root = { .name = "/", .type = PRIZMA_TYPE_DIR, .parent = &root, .loaded = true };
static struct vnode initrd = { .name = "/", .type = PRIZMA_TYPE_DIR, .parent = &initrd, .loaded = true };

struct vnode *initrd_root(void) { return &initrd; }
static struct mutex fs_lock;

struct vnode *vfs_root(void) { return &root; }

/* ---- tree helpers (lock held) ---- */

static bool name_is(const struct vnode *n, const char *name, size_t len) {
    return !strncmp(n->name, name, len) && !n->name[len];
}

static int load(struct vnode *dir) {
    if (dir->loaded || !dir->ops || !dir->ops->load_dir) return 0;
    int r = dir->ops->load_dir(dir);
    if (!r) dir->loaded = true;
    return r;
}

static struct vnode *mounted(struct vnode *n) {
    while (n && n->mounted) n = n->mounted;
    return n;
}

static struct vnode *find_child(struct vnode *dir, const char *name, size_t len) {
    if (load(dir)) return NULL;
    for (struct vnode *n = dir->children; n; n = n->next)
        if (name_is(n, name, len)) return n;
    return NULL;
}

void vfs_attach(struct vnode *dir, struct vnode *n) {
    n->parent = dir;
    n->next = dir->children;
    dir->children = n;
}

void vfs_detach(struct vnode *n) {
    for (struct vnode **pp = &n->parent->children; *pp; pp = &(*pp)->next)
        if (*pp == n) { *pp = n->next; break; }
    n->next = NULL;
}

struct vnode *vfs_add_child(struct vnode *dir, const char *name, size_t len, uint32_t type) {
    if (!len || len >= PRIZMA_NAME_MAX || dir->type != PRIZMA_TYPE_DIR) return NULL;
    for (struct vnode *n = dir->children; n; n = n->next)
        if (name_is(n, name, len)) return n->type == type ? n : NULL;
    struct vnode *n = kzalloc(sizeof(*n));
    if (!n) return NULL;
    memcpy(n->name, name, len);
    n->type = type;
    n->ops = dir->ops;
    n->fs = dir->fs;
    if (type == PRIZMA_TYPE_DIR && !n->ops) n->loaded = true;
    vfs_attach(dir, n);
    return n;
}

void vfs_mount(struct vnode *dir, struct vnode *fs_root) {
    dir->mounted = fs_root;
    fs_root->parent = dir->parent;
}

static struct vnode *lookup(const char *path) {
    if (!path || *path != '/') return NULL;
    struct vnode *n = mounted(&root);
    while (*path) {
        while (*path == '/') path++;
        if (!*path) break;
        if (n->type != PRIZMA_TYPE_DIR) return NULL;
        const char *start = path;
        while (*path && *path != '/') path++;
        size_t len = path - start;
        if (len >= PRIZMA_NAME_MAX) return NULL;
        if (len == 1 && *start == '.') continue;
        if (len == 2 && !memcmp(start, "..", 2)) n = mounted(n->parent);
        else n = mounted(find_child(n, start, len));
        if (!n) return NULL;
    }
    return n;
}

/* Splits "/a/b/c" into the vnode of "/a/b" and the name "c". */
static int split(const char *path, struct vnode **dir, char name[PRIZMA_NAME_MAX]) {
    if (!path || *path != '/') return -PRIZMA_ENOENT;
    size_t len = strlen(path);
    while (len > 1 && path[len - 1] == '/') len--;
    size_t slash = len;
    while (slash > 0 && path[slash - 1] != '/') slash--;
    size_t name_len = len - slash;
    if (name_len == 0 || name_len >= PRIZMA_NAME_MAX) return name_len ? -PRIZMA_ENAMETOOLONG : -PRIZMA_EINVAL;
    if ((name_len == 1 && path[slash] == '.') || (name_len == 2 && !memcmp(path + slash, "..", 2))) return -PRIZMA_EINVAL;
    for (size_t i = 0; i < name_len; i++) {
        char c = path[slash + i];
        if ((uint8_t)c < 0x20 || strchr("\\:*?\"<>|", c)) return -PRIZMA_EINVAL; /* FAT cannot store these */
    }
    char parent[PRIZMA_PATH_MAX];
    if (slash >= sizeof(parent)) return -PRIZMA_ENAMETOOLONG;
    memcpy(parent, path, slash);
    parent[slash ? slash : 1] = 0;
    if (!slash) parent[0] = '/';
    *dir = lookup(parent);
    if (!*dir) return -PRIZMA_ENOENT;
    if ((*dir)->type != PRIZMA_TYPE_DIR) return -PRIZMA_ENOTDIR;
    if (load(*dir)) return -PRIZMA_EIO;
    memcpy(name, path + slash, name_len);
    name[name_len] = 0;
    return 0;
}

static int64_t read_locked(struct vnode *node, uint64_t offset, void *buf, uint64_t len) {
    if (node->type != PRIZMA_TYPE_FILE) return -PRIZMA_EISDIR;
    if (offset >= node->size || !len) return 0;
    if (len > node->size - offset) len = node->size - offset;
    if (node->ops && node->ops->read) return node->ops->read(node, offset, buf, len);
    const uint8_t *src = node->data ? node->data : node->buf;
    if (!src) return 0;
    memcpy(buf, src + offset, len);
    return (int64_t)len;
}

/* ---- public API ---- */

struct vnode *vfs_lookup(const char *path) {
    mutex_lock(&fs_lock);
    struct vnode *n = lookup(path);
    mutex_unlock(&fs_lock);
    return n;
}

int64_t vfs_read(struct vnode *node, uint64_t offset, void *buf, uint64_t len) {
    if (!node) return -PRIZMA_ENOENT;
    mutex_lock(&fs_lock);
    int64_t r = read_locked(node, offset, buf, len);
    mutex_unlock(&fs_lock);
    return r;
}

int64_t vfs_write(struct vnode *node, uint64_t offset, const void *buf, uint64_t len) {
    if (node->type != PRIZMA_TYPE_FILE) return -PRIZMA_EISDIR;
    if (!node->ops || !node->ops->write) return -PRIZMA_EROFS;
    if (node->deleted) return -PRIZMA_ENOENT;
    if (!len) return 0;
    mutex_lock(&fs_lock);
    int64_t r = node->ops->write(node, offset, buf, len);
    mutex_unlock(&fs_lock);
    return r;
}

int vfs_truncate(struct vnode *node, uint64_t size) {
    if (node->type != PRIZMA_TYPE_FILE) return -PRIZMA_EISDIR;
    if (!node->ops || !node->ops->truncate) return -PRIZMA_EROFS;
    mutex_lock(&fs_lock);
    int r = node->deleted ? -PRIZMA_ENOENT : node->ops->truncate(node, size);
    mutex_unlock(&fs_lock);
    return r;
}

int vfs_readdir(struct vnode *dir, uint64_t index, struct prizma_dirent *out) {
    if (!dir) return -PRIZMA_ENOENT;
    mutex_lock(&fs_lock);
    dir = mounted(dir);
    int r = dir->type != PRIZMA_TYPE_DIR ? -PRIZMA_ENOTDIR : load(dir) ? -PRIZMA_EIO : 0;
    if (!r) {
        struct vnode *n = dir->children;
        while (n && index) { n = n->next; index--; }
        if (!n) {
            r = -PRIZMA_ENOENT;
        } else {
            memset(out, 0, sizeof(*out));
            memcpy(out->name, n->name, sizeof(out->name));
            out->type = n->type;
            out->size = n->size;
        }
    }
    mutex_unlock(&fs_lock);
    return r;
}

int vfs_open(const char *path, uint32_t flags, struct vnode **out) {
    if (!flags) flags = PRIZMA_O_READ;
    bool writing = flags & (PRIZMA_O_WRITE | PRIZMA_O_APPEND | PRIZMA_O_TRUNC);
    mutex_lock(&fs_lock);
    int r = 0;
    struct vnode *n = lookup(path);
    if (!n && (flags & PRIZMA_O_CREATE)) {
        struct vnode *dir;
        char name[PRIZMA_NAME_MAX];
        r = split(path, &dir, name);
        if (!r) r = dir->ops && dir->ops->create ? dir->ops->create(dir, name, PRIZMA_TYPE_FILE, &n) : -PRIZMA_EROFS;
    } else if (!n) {
        r = -PRIZMA_ENOENT;
    }
    if (!r && n->type == PRIZMA_TYPE_DIR) r = -PRIZMA_EISDIR;
    if (!r && writing && (!n->ops || !n->ops->write)) r = -PRIZMA_EROFS;
    if (!r && (flags & PRIZMA_O_TRUNC) && n->size) r = n->ops->truncate(n, 0);
    mutex_unlock(&fs_lock);
    if (!r) *out = n;
    return r;
}

int vfs_mkdir(const char *path) {
    mutex_lock(&fs_lock);
    struct vnode *dir, *n;
    char name[PRIZMA_NAME_MAX];
    int r = split(path, &dir, name);
    if (!r && find_child(dir, name, strlen(name))) r = -PRIZMA_EEXIST;
    if (!r) r = dir->ops && dir->ops->create ? dir->ops->create(dir, name, PRIZMA_TYPE_DIR, &n) : -PRIZMA_EROFS;
    mutex_unlock(&fs_lock);
    return r;
}

int vfs_unlink(const char *path) {
    mutex_lock(&fs_lock);
    struct vnode *n = lookup(path);
    int r = 0;
    if (!n) r = -PRIZMA_ENOENT;
    else if (n == mounted(&root) || n->mounted || n->parent->mounted == n || !n->ops || !n->ops->unlink) r = -PRIZMA_EROFS;
    else if (n->type == PRIZMA_TYPE_DIR && (load(n) || n->children)) r = -PRIZMA_ENOTEMPTY;
    if (!r) r = n->ops->unlink(n);
    if (!r) n->deleted = true;
    mutex_unlock(&fs_lock);
    return r;
}

int vfs_rename(const char *from, const char *to) {
    mutex_lock(&fs_lock);
    struct vnode *n = lookup(from), *dir = NULL;
    char name[PRIZMA_NAME_MAX];
    int r = n ? split(to, &dir, name) : -PRIZMA_ENOENT;
    if (!r && (!n->ops || !n->ops->rename || n->mounted || n->parent->mounted == n)) r = -PRIZMA_EROFS;
    if (!r && (dir->fs != n->fs || dir->ops != n->ops)) r = -PRIZMA_EXDEV;
    if (!r && find_child(dir, name, strlen(name))) r = -PRIZMA_EEXIST;
    for (struct vnode *a = dir; !r && a && a != a->parent; a = a->parent)
        if (a == n) r = -PRIZMA_EINVAL; /* a directory cannot move into itself */
    if (!r) r = n->ops->rename(n, dir, name);
    mutex_unlock(&fs_lock);
    return r;
}

/* Mounts the volumes: the initrd as Sistem, the disk (or RAM) as Ev, RAM as Geçici. */
void vfs_mount_all(void) {
    mutex_lock(&fs_lock);
    struct vnode *sys = vfs_add_child(&root, VOL_SYSTEM, strlen(VOL_SYSTEM), PRIZMA_TYPE_DIR);
    struct vnode *tmp = vfs_add_child(&root, VOL_TEMP, strlen(VOL_TEMP), PRIZMA_TYPE_DIR);
    struct vnode *home = vfs_add_child(&root, VOL_HOME, strlen(VOL_HOME), PRIZMA_TYPE_DIR);
    mutex_unlock(&fs_lock);
    if (sys) vfs_mount(sys, &initrd);
    if (tmp) { struct vnode *r = ramfs_create_root(); if (r) vfs_mount(tmp, r); }
    if (!home) return;
    struct vnode *disk = fat_mount();
    if (disk) {
        vfs_mount(home, disk);
    } else {
        struct vnode *r = ramfs_create_root();
        if (r) vfs_mount(home, r);
        LOG_INFO("No FAT32 disk: Ev: lives in memory and is lost on reboot");
    }
}
