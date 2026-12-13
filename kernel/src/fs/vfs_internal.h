#pragma once
#include <prizma/vfs.h>

/* Called only while mounting the initrd. Returns an existing child of the same type, if any. */
struct vnode *vfs_add_child(struct vnode *dir, const char *name, size_t len, uint32_t type);
