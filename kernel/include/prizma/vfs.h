#pragma once
#include <prizma/types.h>
#include <prizma/abi.h>

/* Read-only virtual file system. v0.2 has one backend: the initrd (a USTAR archive loaded by
 * Limine as a module), mounted at "/". */

struct vnode {
    char name[PRIZMA_NAME_MAX];
    uint32_t type;            /* PRIZMA_TYPE_* */
    uint64_t size;
    const uint8_t *data;      /* file contents (initrd memory) */
    struct vnode *parent;
    struct vnode *children;   /* first child (directories) */
    struct vnode *next;       /* next sibling */
};

void vfs_init(void);                 /* builds the tree from the initrd; an empty root if there is none */
struct vnode *vfs_root(void);
/* Absolute path lookup ("/bin/sh"). Handles repeated and trailing slashes, "." and "..". NULL if missing. */
struct vnode *vfs_lookup(const char *path);
/* Reads up to len bytes at offset; returns bytes read (0 at EOF) or a negative PRIZMA_E* error. */
int64_t vfs_read(struct vnode *node, uint64_t offset, void *buf, uint64_t len);
/* Fills out with the index-th entry of dir; 0 on success, -PRIZMA_ENOENT past the end, -PRIZMA_ENOTDIR. */
int vfs_readdir(struct vnode *dir, uint64_t index, struct prizma_dirent *out);
