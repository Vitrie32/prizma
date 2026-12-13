/* Placeholder until the initrd-backed VFS lands. */
#include <prizma/vfs.h>
static struct vnode root = { .name = "/", .type = PRIZMA_TYPE_DIR };
void vfs_init(void) {}
struct vnode *vfs_root(void) { return &root; }
struct vnode *vfs_lookup(const char *path) { return path[0] == '/' && !path[1] ? &root : NULL; }
int64_t vfs_read(struct vnode *n, uint64_t o, void *b, uint64_t l) { (void)n; (void)o; (void)b; (void)l; return -PRIZMA_EISDIR; }
int vfs_readdir(struct vnode *d, uint64_t i, struct prizma_dirent *out) { (void)d; (void)i; (void)out; return -PRIZMA_ENOENT; }
