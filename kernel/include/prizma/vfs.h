#pragma once
#include <prizma/types.h>
#include <prizma/abi.h>

/* Virtual file system. Every file system shows up as a tree of vnodes kept in memory:
 * - the initrd at "/" (read-only, data points into the Limine module),
 * - a RAM file system at "/tmp" (and as the fallback for "/home" without a disk),
 * - FAT32 on the disk at "/home" (directories are loaded on first use).
 * All operations run under one file system lock. */

struct vnode;

struct vnode_ops {
    int (*load_dir)(struct vnode *dir);                                   /* fill children */
    int64_t (*read)(struct vnode *n, uint64_t off, void *buf, uint64_t len);
    int64_t (*write)(struct vnode *n, uint64_t off, const void *buf, uint64_t len);
    int (*truncate)(struct vnode *n, uint64_t size);
    int (*create)(struct vnode *dir, const char *name, uint32_t type, struct vnode **out);
    int (*unlink)(struct vnode *n);
    int (*rename)(struct vnode *n, struct vnode *new_dir, const char *new_name);
};

struct vnode {
    char name[PRIZMA_NAME_MAX];
    uint32_t type;            /* PRIZMA_TYPE_* */
    uint64_t size;
    const uint8_t *data;      /* initrd: file contents */
    uint8_t *buf;             /* ramfs: file contents */
    uint64_t cap;
    struct vnode *parent;
    struct vnode *children;   /* first child (directories) */
    struct vnode *next;       /* next sibling */
    struct vnode *mounted;    /* root of a file system mounted on this directory */
    const struct vnode_ops *ops; /* NULL: read-only memory node (initrd) */
    void *fs;                 /* file system instance */
    uint64_t fs_cluster;      /* FAT: first cluster */
    uint64_t fs_entry;        /* FAT: byte position of the short directory entry on disk */
    uint32_t fs_lfn;          /* FAT: number of long-name entries in front of it */
    bool loaded;              /* directory children are present */
    bool deleted;             /* unlinked while still open */
};

/* Volume names; in the kernel they are the top-level directories "/Sistem", "/Ev", "/Geçici". */
#define VOL_SYSTEM "Sistem"
#define VOL_HOME   "Ev"
#define VOL_TEMP   "Ge\xc3\xa7ici"
#define PROGRAMS_DIR "/Sistem/Programlar"

void vfs_init(void);
struct vnode *vfs_root(void);
/* Absolute path lookup ("/bin/sh"). Handles repeated and trailing slashes, "." and "..". NULL if missing. */
struct vnode *vfs_lookup(const char *path);
int64_t vfs_read(struct vnode *node, uint64_t offset, void *buf, uint64_t len);
int64_t vfs_write(struct vnode *node, uint64_t offset, const void *buf, uint64_t len);
int vfs_truncate(struct vnode *node, uint64_t size);
int vfs_readdir(struct vnode *dir, uint64_t index, struct prizma_dirent *out);
/* Opens path per PRIZMA_O_* flags (creating the file if asked); returns the vnode in *out. */
int vfs_open(const char *path, uint32_t flags, struct vnode **out);
int vfs_mkdir(const char *path);
int vfs_unlink(const char *path);
int vfs_rename(const char *from, const char *to);

/* Helpers for file system drivers (call with the lock held). */
struct vnode *vfs_add_child(struct vnode *dir, const char *name, size_t len, uint32_t type);
void vfs_detach(struct vnode *n);
void vfs_attach(struct vnode *dir, struct vnode *n);
void vfs_mount(struct vnode *dir, struct vnode *fs_root);

/* ramfs.c, fat.c */
struct vnode *ramfs_create_root(void);
struct vnode *fat_mount(void);  /* NULL if the disk holds no FAT32 file system */
