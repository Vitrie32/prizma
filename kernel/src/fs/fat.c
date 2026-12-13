#include <prizma/vfs.h>
#include <prizma/block.h>
#include <prizma/drivers.h>
#include <prizma/lib.h>
#include <prizma/log.h>
#include <prizma/mm.h>

/* FAT32 with long file names, read and write. The disk image can be made and inspected on the
 * host with mkfs.fat / mtools, so files move between Linux and Prizma easily.
 * Directories are loaded into the vnode tree on first use; every change is written through
 * to the disk immediately. Called with the VFS lock held. */

#define ATTR_RO     0x01
#define ATTR_HIDDEN 0x02
#define ATTR_SYSTEM 0x04
#define ATTR_VOLUME 0x08
#define ATTR_DIR    0x10
#define ATTR_ARCHIVE 0x20
#define ATTR_LFN    0x0F

#define EOC 0x0FFFFFF8U
#define CLUSTER_MASK 0x0FFFFFFFU

struct dirent83 {
    uint8_t name[11];
    uint8_t attr, ntres, ctime_tenth;
    uint16_t ctime, cdate, adate, cluster_hi, wtime, wdate, cluster_lo;
    uint32_t size;
} PACKED;

struct lfn_entry {
    uint8_t order;
    uint16_t name1[5];
    uint8_t attr, type, checksum;
    uint16_t name2[6];
    uint16_t zero;
    uint16_t name3[2];
} PACKED;

static struct {
    uint64_t part_start;      /* first sector of the volume */
    uint64_t fat_start, data_start;
    uint32_t spc, fat_sectors, nfats, root_cluster, clusters, cluster_bytes;
    uint32_t free_hint;
} fat;

static const struct vnode_ops fat_ops;

/* ---- sectors, clusters, FAT ---- */

static uint64_t cluster_lba(uint32_t c) { return fat.data_start + (uint64_t)(c - 2) * fat.spc; }

static uint32_t fat_get(uint32_t c) {
    uint8_t sec[SECTOR_SIZE];
    uint64_t off = (uint64_t)c * 4;
    if (bcache_read(fat.fat_start + off / SECTOR_SIZE, sec)) return EOC;
    return *(uint32_t *)(sec + off % SECTOR_SIZE) & CLUSTER_MASK;
}

static int fat_set(uint32_t c, uint32_t value) {
    uint8_t sec[SECTOR_SIZE];
    uint64_t off = (uint64_t)c * 4;
    for (uint32_t i = 0; i < fat.nfats; i++) {
        uint64_t lba = fat.fat_start + (uint64_t)i * fat.fat_sectors + off / SECTOR_SIZE;
        if (bcache_read(lba, sec)) return -PRIZMA_EIO;
        uint32_t *e = (uint32_t *)(sec + off % SECTOR_SIZE);
        *e = (*e & ~CLUSTER_MASK) | (value & CLUSTER_MASK); /* the top 4 bits are reserved */
        if (bcache_write(lba, sec)) return -PRIZMA_EIO;
    }
    return 0;
}

static bool valid_cluster(uint32_t c) { return c >= 2 && c < fat.clusters + 2; }

static int zero_cluster(uint32_t c) {
    uint8_t zero[SECTOR_SIZE] = { 0 };
    for (uint32_t i = 0; i < fat.spc; i++)
        if (bcache_write(cluster_lba(c) + i, zero)) return -PRIZMA_EIO;
    return 0;
}

/* Allocates a zeroed cluster and links it after prev (0 = start of a new chain). */
static uint32_t alloc_cluster(uint32_t prev) {
    for (uint32_t i = 0; i < fat.clusters; i++) {
        uint32_t c = 2 + (fat.free_hint + i) % fat.clusters;
        if (fat_get(c) != 0) continue;
        if (fat_set(c, CLUSTER_MASK) || zero_cluster(c)) return 0;
        if (prev && fat_set(prev, c)) return 0;
        fat.free_hint = c - 2 + 1;
        return c;
    }
    return 0;
}

static void free_chain(uint32_t c) {
    for (uint32_t guard = 0; valid_cluster(c) && guard <= fat.clusters; guard++) {
        uint32_t next = fat_get(c);
        fat_set(c, 0);
        c = next;
    }
}

/* The cluster holding byte offset off of a chain, extending the chain when grow is set. */
static uint32_t cluster_at(struct vnode *n, uint64_t off, bool grow) {
    uint32_t c = (uint32_t)n->fs_cluster;
    if (!c) {
        if (!grow || !(c = alloc_cluster(0))) return 0;
        n->fs_cluster = c;
    }
    for (uint64_t i = off / fat.cluster_bytes; i > 0; i--) {
        uint32_t next = fat_get(c);
        if (next >= EOC || !valid_cluster(next)) {
            if (!grow || !(next = alloc_cluster(c))) return 0;
        }
        c = next;
    }
    return c;
}

/* ---- timestamps, names ---- */

/* FAT date in the high 16 bits, time in the low 16 bits. */
static uint32_t now(void) {
    struct prizma_time t;
    rtc_read(&t);
    uint32_t date = (uint32_t)(((t.year - 1980) << 9) | (t.month << 5) | t.day);
    uint32_t time = (uint32_t)((t.hour << 11) | (t.minute << 5) | (t.second / 2));
    return (date << 16) | time;
}

static uint8_t checksum(const uint8_t name[11]) {
    uint8_t sum = 0;
    for (int i = 0; i < 11; i++) sum = (uint8_t)(((sum & 1) << 7) + (sum >> 1) + name[i]);
    return sum;
}

/* UTF-8 -> UTF-16 (BMP only). Returns the number of units, or -1 if the name cannot be stored. */
static int to_utf16(const char *s, uint16_t *out, int max) {
    int n = 0;
    while (*s) {
        uint8_t b = (uint8_t)*s;
        uint32_t cp;
        int extra;
        if (b < 0x80) { cp = b; extra = 0; }
        else if ((b & 0xE0) == 0xC0) { cp = b & 0x1F; extra = 1; }
        else if ((b & 0xF0) == 0xE0) { cp = b & 0x0F; extra = 2; }
        else return -1;
        s++;
        for (int i = 0; i < extra; i++, s++) {
            if (((uint8_t)*s & 0xC0) != 0x80) return -1;
            cp = (cp << 6) | ((uint8_t)*s & 0x3F);
        }
        if (n >= max) return -1;
        out[n++] = (uint16_t)cp;
    }
    return n;
}

static int put_utf8(char *out, int pos, int max, uint16_t u) {
    if (u < 0x80) { if (pos + 1 >= max) return -1; out[pos++] = (char)u; }
    else if (u < 0x800) { if (pos + 2 >= max) return -1; out[pos++] = (char)(0xC0 | (u >> 6)); out[pos++] = (char)(0x80 | (u & 0x3F)); }
    else { if (pos + 3 >= max) return -1; out[pos++] = (char)(0xE0 | (u >> 12)); out[pos++] = (char)(0x80 | ((u >> 6) & 0x3F)); out[pos++] = (char)(0x80 | (u & 0x3F)); }
    return pos;
}

static void short_to_name(const struct dirent83 *e, char *out) {
    int pos = 0;
    for (int i = 0; i < 8 && e->name[i] != ' '; i++)
        out[pos++] = (char)((e->ntres & 0x08) && e->name[i] >= 'A' && e->name[i] <= 'Z' ? e->name[i] + 32 : e->name[i]);
    if (e->name[8] != ' ') {
        out[pos++] = '.';
        for (int i = 8; i < 11 && e->name[i] != ' '; i++)
            out[pos++] = (char)((e->ntres & 0x10) && e->name[i] >= 'A' && e->name[i] <= 'Z' ? e->name[i] + 32 : e->name[i]);
    }
    out[pos] = 0;
    if (out[0] == 0x05) out[0] = (char)0xE5;
}

/* ---- directory slots ---- */

/* Walks every 32-byte slot of the directory starting at cluster dc. fn returns true to stop.
 * Returns the last cluster of the chain (for extending it), 0 on I/O error. */
typedef bool (*slot_fn)(uint64_t pos, uint8_t *slot, void *ctx);
static uint32_t walk_dir(uint32_t dc, slot_fn fn, void *ctx, bool *stopped) {
    uint8_t sec[SECTOR_SIZE];
    uint32_t c = dc, last = dc;
    *stopped = false;
    for (uint32_t guard = 0; valid_cluster(c) && guard <= fat.clusters; guard++) {
        for (uint32_t s = 0; s < fat.spc; s++) {
            uint64_t lba = cluster_lba(c) + s;
            if (bcache_read(lba, sec)) return 0;
            for (int off = 0; off < SECTOR_SIZE; off += 32) {
                if (fn(lba * SECTOR_SIZE + off, sec + off, ctx)) { *stopped = true; return c; }
            }
        }
        last = c;
        c = fat_get(c);
        if (c >= EOC) break;
    }
    return last;
}

static int write_slot(uint64_t pos, const void *slot) {
    uint8_t sec[SECTOR_SIZE];
    if (bcache_read(pos / SECTOR_SIZE, sec)) return -PRIZMA_EIO;
    memcpy(sec + pos % SECTOR_SIZE, slot, 32);
    return bcache_write(pos / SECTOR_SIZE, sec);
}

static int read_slot(uint64_t pos, void *slot) {
    uint8_t sec[SECTOR_SIZE];
    if (bcache_read(pos / SECTOR_SIZE, sec)) return -PRIZMA_EIO;
    memcpy(slot, sec + pos % SECTOR_SIZE, 32);
    return 0;
}

/* ---- loading a directory ---- */

struct load_ctx {
    struct vnode *dir;
    uint16_t lfn[260];
    int lfn_count;        /* LFN slots collected so far */
    uint8_t lfn_sum;
    bool lfn_ok;
    int error;
};

static bool load_slot(uint64_t pos, uint8_t *slot, void *vctx) {
    struct load_ctx *ctx = vctx;
    if (slot[0] == 0x00) return true;                    /* end of directory */
    if (slot[0] == 0xE5) { ctx->lfn_count = 0; return false; }
    if (slot[11] == ATTR_LFN) {
        const struct lfn_entry *l = (const void *)slot;
        int order = l->order & 0x1F;
        if (l->order & 0x40) { ctx->lfn_count = 0; ctx->lfn_ok = true; ctx->lfn_sum = l->checksum; memset(ctx->lfn, 0xFF, sizeof(ctx->lfn)); }
        if (order < 1 || order > 20 || l->checksum != ctx->lfn_sum) ctx->lfn_ok = false;
        if (ctx->lfn_ok) {
            uint16_t *dst = ctx->lfn + (order - 1) * 13;
            memcpy(dst, l->name1, 10);
            memcpy(dst + 5, l->name2, 12);
            memcpy(dst + 11, l->name3, 4);
        }
        ctx->lfn_count++;
        return false;
    }
    const struct dirent83 *e = (const void *)slot;
    int lfn_slots = ctx->lfn_count;
    ctx->lfn_count = 0;
    if (e->attr & ATTR_VOLUME) return false;
    if (e->name[0] == '.' && (e->name[1] == ' ' || (e->name[1] == '.' && e->name[2] == ' '))) return false;

    char name[PRIZMA_NAME_MAX];
    bool have_long = false;
    if (lfn_slots && ctx->lfn_ok && checksum(e->name) == ctx->lfn_sum) {
        int pos2 = 0;
        have_long = true;
        for (int i = 0; i < 260 && ctx->lfn[i] != 0 && ctx->lfn[i] != 0xFFFF; i++) {
            pos2 = put_utf8(name, pos2, sizeof(name), ctx->lfn[i]);
            if (pos2 < 0) { have_long = false; break; }
        }
        if (have_long) name[pos2] = 0;
    }
    if (!have_long) { short_to_name(e, name); lfn_slots = 0; }
    if (!name[0]) return false;

    uint32_t type = (e->attr & ATTR_DIR) ? PRIZMA_TYPE_DIR : PRIZMA_TYPE_FILE;
    struct vnode *n = vfs_add_child(ctx->dir, name, strlen(name), type);
    if (!n) return false; /* duplicate or unusable name: skip it */
    n->fs_cluster = ((uint32_t)e->cluster_hi << 16) | e->cluster_lo;
    n->fs_entry = pos;
    n->fs_lfn = (uint32_t)lfn_slots;
    n->size = type == PRIZMA_TYPE_FILE ? e->size : 0;
    return false;
}

static int fat_load_dir(struct vnode *dir) {
    struct load_ctx *ctx = kzalloc(sizeof(*ctx));
    if (!ctx) return -PRIZMA_ENOMEM;
    ctx->dir = dir;
    bool stopped;
    uint32_t r = walk_dir((uint32_t)dir->fs_cluster, load_slot, ctx, &stopped);
    kfree(ctx);
    return r ? 0 : -PRIZMA_EIO;
}

/* ---- creating and deleting entries ---- */

struct free_ctx { int need, run; uint64_t positions[21]; bool end; };

static bool free_slot(uint64_t pos, uint8_t *slot, void *vctx) {
    struct free_ctx *ctx = vctx;
    if (slot[0] == 0x00 || slot[0] == 0xE5) {
        ctx->positions[ctx->run++] = pos;
        return ctx->run == ctx->need;
    }
    ctx->run = 0;
    return false;
}

/* Finds need consecutive free slots, growing the directory when there are not enough. */
static int find_free_slots(uint32_t dc, int need, uint64_t *positions) {
    struct free_ctx ctx = { .need = need };
    bool stopped;
    uint32_t last = walk_dir(dc, free_slot, &ctx, &stopped);
    if (!last) return -PRIZMA_EIO;
    while (!stopped) {
        /* Free slots at the end of the chain continue into the new cluster. */
        uint32_t c = alloc_cluster(last);
        if (!c) return -PRIZMA_ENOSPC;
        for (uint32_t i = 0; i < fat.cluster_bytes / 32 && ctx.run < need; i++)
            ctx.positions[ctx.run++] = cluster_lba(c) * SECTOR_SIZE + i * 32;
        stopped = ctx.run == need;
        last = c;
    }
    memcpy(positions, ctx.positions, sizeof(uint64_t) * need);
    return 0;
}

struct short_ctx { const uint8_t *name; bool found; };
static bool short_exists(uint64_t pos, uint8_t *slot, void *vctx) {
    UNUSED(pos);
    struct short_ctx *ctx = vctx;
    if (slot[0] == 0x00) return true;
    if (slot[0] != 0xE5 && slot[11] != ATTR_LFN && !memcmp(slot, ctx->name, 11)) { ctx->found = true; return true; }
    return false;
}

/* A unique 8.3 alias such as "NOTLAR~1TXT". The long name is always stored too. */
static int make_short_name(uint32_t dc, const char *name, uint8_t out[11]) {
    char base[9] = { 0 }, ext[4] = { 0 };
    const char *dot = NULL;
    for (const char *p = name; *p; p++) if (*p == '.') dot = p;
    if (dot == name) dot = NULL;
    int b = 0, x = 0;
    for (const char *p = name; *p && p != dot && b < 6; p++) {
        char c = *p;
        if (c >= 'a' && c <= 'z') c -= 32;
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) base[b++] = c;
        else if ((uint8_t)c < 0x80 && c != ' ' && c != '.') base[b++] = '_';
    }
    if (!b) base[b++] = 'F';
    for (const char *p = dot ? dot + 1 : ""; *p && x < 3; p++) {
        char c = *p;
        if (c >= 'a' && c <= 'z') c -= 32;
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) ext[x++] = c;
    }
    for (int num = 1; num < 1000000; num++) {
        char tail[8];
        int tl = snprintf(tail, sizeof(tail), "~%d", num);
        int keep = b + tl > 8 ? 8 - tl : b;
        memset(out, ' ', 11);
        memcpy(out, base, keep);
        memcpy(out + keep, tail, tl);
        memcpy(out + 8, ext, x);
        struct short_ctx ctx = { out, false };
        bool stopped;
        if (!walk_dir(dc, short_exists, &ctx, &stopped)) return -PRIZMA_EIO;
        if (!ctx.found) return 0;
    }
    return -PRIZMA_EEXIST;
}

/* Writes long-name slots plus the short entry e for name into directory dc. */
static int write_entries(uint32_t dc, const char *name, struct dirent83 *e, uint64_t *short_pos, uint32_t *lfn_slots) {
    uint16_t u[256];
    int units = to_utf16(name, u, 255);
    if (units <= 0) return -PRIZMA_EINVAL;
    int slots = (units + 12) / 13;
    int r = make_short_name(dc, name, e->name);
    if (r) return r;
    uint64_t pos[21];
    r = find_free_slots(dc, slots + 1, pos);
    if (r) return r;
    uint8_t sum = checksum(e->name);
    for (int i = 0; i < slots; i++) {
        int order = slots - i; /* on disk the last piece of the name comes first */
        struct lfn_entry l = { .order = (uint8_t)(order | (i == 0 ? 0x40 : 0)), .attr = ATTR_LFN, .checksum = sum };
        uint16_t chunk[13];
        for (int k = 0; k < 13; k++) {
            int idx = (order - 1) * 13 + k;
            chunk[k] = idx < units ? u[idx] : idx == units ? 0x0000 : 0xFFFF;
        }
        memcpy(l.name1, chunk, 10);
        memcpy(l.name2, chunk + 5, 12);
        memcpy(l.name3, chunk + 11, 4);
        if ((r = write_slot(pos[i], &l))) return r;
    }
    if ((r = write_slot(pos[slots], e))) return r;
    *short_pos = pos[slots];
    *lfn_slots = (uint32_t)slots;
    return 0;
}

struct del_ctx { uint64_t target; uint32_t lfn; uint64_t ring[21]; int count; bool done; };
static bool del_slot(uint64_t pos, uint8_t *slot, void *vctx) {
    UNUSED(slot);
    struct del_ctx *ctx = vctx;
    if (pos == ctx->target) {
        uint8_t mark = 0xE5;
        for (uint32_t i = 0; i < ctx->lfn && i < (uint32_t)ctx->count && i < 21; i++) {
            uint64_t p = ctx->ring[(ctx->count - 1 - i) % 21];
            uint8_t s[32];
            if (!read_slot(p, s)) { s[0] = mark; write_slot(p, s); }
        }
        uint8_t s[32];
        if (!read_slot(pos, s)) { s[0] = mark; write_slot(pos, s); }
        ctx->done = true;
        return true;
    }
    ctx->ring[ctx->count++ % 21] = pos;
    return false;
}

static int delete_entries(uint32_t dc, uint64_t short_pos, uint32_t lfn) {
    struct del_ctx ctx = { .target = short_pos, .lfn = lfn };
    bool stopped;
    if (!walk_dir(dc, del_slot, &ctx, &stopped)) return -PRIZMA_EIO;
    return ctx.done ? 0 : -PRIZMA_EIO;
}

static int update_entry(struct vnode *n) {
    struct dirent83 e;
    if (read_slot(n->fs_entry, &e)) return -PRIZMA_EIO;
    e.cluster_hi = (uint16_t)(n->fs_cluster >> 16);
    e.cluster_lo = (uint16_t)n->fs_cluster;
    e.size = n->type == PRIZMA_TYPE_FILE ? (uint32_t)n->size : 0;
    uint32_t stamp = now();
    e.wdate = (uint16_t)(stamp >> 16);
    e.wtime = (uint16_t)stamp;
    e.attr |= n->type == PRIZMA_TYPE_FILE ? ATTR_ARCHIVE : 0;
    return write_slot(n->fs_entry, &e);
}

/* The cluster a ".." entry stores for a directory: 0 means the root. */
static uint32_t dotdot_cluster(struct vnode *dir) {
    return dir->fs_cluster == fat.root_cluster ? 0 : (uint32_t)dir->fs_cluster;
}

/* ---- vnode operations ---- */

static int64_t fat_read(struct vnode *n, uint64_t off, void *buf, uint64_t len) {
    uint8_t sec[SECTOR_SIZE];
    uint64_t done = 0;
    uint32_t c = cluster_at(n, off, false);
    while (done < len && c) {
        uint64_t in_cluster = (off + done) % fat.cluster_bytes;
        uint64_t lba = cluster_lba(c) + in_cluster / SECTOR_SIZE;
        uint64_t in_sector = in_cluster % SECTOR_SIZE;
        uint64_t take = SECTOR_SIZE - in_sector;
        if (take > len - done) take = len - done;
        if (bcache_read(lba, sec)) return done ? (int64_t)done : -PRIZMA_EIO;
        memcpy((uint8_t *)buf + done, sec + in_sector, take);
        done += take;
        if ((off + done) % fat.cluster_bytes == 0 && done < len) {
            c = fat_get(c);
            if (c >= EOC || !valid_cluster(c)) break;
        }
    }
    return (int64_t)done;
}

static int64_t fat_write(struct vnode *n, uint64_t off, const void *buf, uint64_t len) {
    if (off + len > 0xFFFFFFFFULL) return -PRIZMA_ENOSPC; /* FAT file size is 32-bit */
    uint8_t sec[SECTOR_SIZE];
    uint64_t done = 0;
    bool had_cluster = n->fs_cluster != 0;
    if (off > n->size) {
        /* The gap between the old end and off must read back as zeros. */
        static const uint8_t zeros[256];
        for (uint64_t p = n->size; p < off;) {
            uint64_t k = off - p < sizeof(zeros) ? off - p : sizeof(zeros);
            int64_t w = fat_write(n, p, zeros, k);
            if (w < 0) return w;
            p += (uint64_t)w;
        }
    }
    uint32_t c = cluster_at(n, off, true);
    while (done < len) {
        if (!c) break;
        uint64_t in_cluster = (off + done) % fat.cluster_bytes;
        uint64_t lba = cluster_lba(c) + in_cluster / SECTOR_SIZE;
        uint64_t in_sector = in_cluster % SECTOR_SIZE;
        uint64_t take = SECTOR_SIZE - in_sector;
        if (take > len - done) take = len - done;
        if (take < SECTOR_SIZE && bcache_read(lba, sec)) break;
        memcpy(sec + in_sector, (const uint8_t *)buf + done, take);
        if (bcache_write(lba, sec)) break;
        done += take;
        if ((off + done) % fat.cluster_bytes == 0 && done < len) {
            uint32_t next = fat_get(c);
            if (next >= EOC || !valid_cluster(next)) next = alloc_cluster(c);
            c = next;
        }
    }
    if (off + done > n->size) n->size = off + done;
    if (done || !had_cluster) update_entry(n);
    if (!done) return c ? -PRIZMA_EIO : -PRIZMA_ENOSPC;
    return (int64_t)done;
}

static int fat_truncate(struct vnode *n, uint64_t size) {
    if (size > n->size) {
        static const uint8_t zero = 0;
        int64_t w = fat_write(n, size - 1, &zero, 1);
        return w < 0 ? (int)w : 0;
    }
    if (size == 0) {
        if (n->fs_cluster) free_chain((uint32_t)n->fs_cluster);
        n->fs_cluster = 0;
    } else {
        uint32_t last = cluster_at(n, size - 1, false);
        if (last) {
            uint32_t rest = fat_get(last);
            if (rest < EOC && valid_cluster(rest)) free_chain(rest);
            fat_set(last, CLUSTER_MASK);
        }
    }
    n->size = size;
    return update_entry(n);
}

static int fat_create(struct vnode *dir, const char *name, uint32_t type, struct vnode **out) {
    uint32_t dc = (uint32_t)dir->fs_cluster;
    struct dirent83 e = { .attr = type == PRIZMA_TYPE_DIR ? ATTR_DIR : ATTR_ARCHIVE };
    uint32_t stamp = now();
    e.cdate = (uint16_t)(stamp >> 16);
    e.ctime = (uint16_t)stamp;
    e.wdate = e.adate = e.cdate;
    e.wtime = e.ctime;
    uint32_t cluster = 0;
    if (type == PRIZMA_TYPE_DIR) {
        cluster = alloc_cluster(0);
        if (!cluster) return -PRIZMA_ENOSPC;
        struct dirent83 dot = e, dotdot = e;
        memcpy(dot.name, ".          ", 11);
        memcpy(dotdot.name, "..         ", 11);
        dot.cluster_hi = (uint16_t)(cluster >> 16);
        dot.cluster_lo = (uint16_t)cluster;
        uint32_t up = dotdot_cluster(dir);
        dotdot.cluster_hi = (uint16_t)(up >> 16);
        dotdot.cluster_lo = (uint16_t)up;
        uint64_t base = cluster_lba(cluster) * SECTOR_SIZE;
        if (write_slot(base, &dot) || write_slot(base + 32, &dotdot)) { free_chain(cluster); return -PRIZMA_EIO; }
        e.cluster_hi = (uint16_t)(cluster >> 16);
        e.cluster_lo = (uint16_t)cluster;
    }
    uint64_t pos;
    uint32_t lfn;
    int r = write_entries(dc, name, &e, &pos, &lfn);
    if (r) { if (cluster) free_chain(cluster); return r; }
    struct vnode *n = vfs_add_child(dir, name, strlen(name), type);
    if (!n) return -PRIZMA_ENOMEM;
    n->fs_cluster = cluster;
    n->fs_entry = pos;
    n->fs_lfn = lfn;
    n->loaded = type == PRIZMA_TYPE_DIR; /* a new directory has nothing to load */
    *out = n;
    return 0;
}

static int fat_unlink(struct vnode *n) {
    int r = delete_entries((uint32_t)n->parent->fs_cluster, n->fs_entry, n->fs_lfn);
    if (r) return r;
    if (n->fs_cluster) free_chain((uint32_t)n->fs_cluster);
    n->fs_cluster = 0;
    vfs_detach(n);
    return 0;
}

static int fat_rename(struct vnode *n, struct vnode *new_dir, const char *new_name) {
    struct dirent83 e;
    if (read_slot(n->fs_entry, &e)) return -PRIZMA_EIO;
    struct vnode *old_dir = n->parent;
    uint64_t pos;
    uint32_t lfn;
    int r = write_entries((uint32_t)new_dir->fs_cluster, new_name, &e, &pos, &lfn);
    if (r) return r;
    delete_entries((uint32_t)old_dir->fs_cluster, n->fs_entry, n->fs_lfn);
    if (n->type == PRIZMA_TYPE_DIR && old_dir != new_dir && n->fs_cluster) {
        /* Point the moved directory's ".." at its new parent. */
        uint64_t dd = cluster_lba((uint32_t)n->fs_cluster) * SECTOR_SIZE + 32;
        struct dirent83 up;
        if (!read_slot(dd, &up)) {
            uint32_t c = dotdot_cluster(new_dir);
            up.cluster_hi = (uint16_t)(c >> 16);
            up.cluster_lo = (uint16_t)c;
            write_slot(dd, &up);
        }
    }
    n->fs_entry = pos;
    n->fs_lfn = lfn;
    vfs_detach(n);
    strncpy(n->name, new_name, sizeof(n->name) - 1);
    n->name[sizeof(n->name) - 1] = 0;
    vfs_attach(new_dir, n);
    return 0;
}

static const struct vnode_ops fat_ops = {
    .load_dir = fat_load_dir, .read = fat_read, .write = fat_write, .truncate = fat_truncate,
    .create = fat_create, .unlink = fat_unlink, .rename = fat_rename,
};

/* ---- mounting ---- */

static bool read_bpb(uint64_t lba, uint8_t *sec) {
    if (bcache_read(lba, sec)) return false;
    uint16_t bps = *(uint16_t *)(sec + 11);
    return sec[510] == 0x55 && sec[511] == 0xAA && bps == SECTOR_SIZE &&
           *(uint16_t *)(sec + 22) == 0 && *(uint32_t *)(sec + 36) != 0 && sec[13] != 0;
}

struct vnode *fat_mount(void) {
    if (!disk_present()) return NULL;
    uint8_t sec[SECTOR_SIZE];
    fat.part_start = 0;
    if (!read_bpb(0, sec)) {
        /* Not a bare volume: try the first MBR partition. */
        if (bcache_read(0, sec) || sec[510] != 0x55 || sec[511] != 0xAA) return NULL;
        fat.part_start = *(uint32_t *)(sec + 446 + 8);
        if (!fat.part_start || !read_bpb(fat.part_start, sec)) return NULL;
    }
    fat.spc = sec[13];
    uint32_t reserved = *(uint16_t *)(sec + 14);
    fat.nfats = sec[16];
    uint32_t total = *(uint16_t *)(sec + 19) ? *(uint16_t *)(sec + 19) : *(uint32_t *)(sec + 32);
    fat.fat_sectors = *(uint32_t *)(sec + 36);
    fat.root_cluster = *(uint32_t *)(sec + 44);
    uint16_t fsinfo = *(uint16_t *)(sec + 48);
    fat.fat_start = fat.part_start + reserved;
    fat.data_start = fat.fat_start + (uint64_t)fat.nfats * fat.fat_sectors;
    fat.clusters = (total - (reserved + fat.nfats * fat.fat_sectors)) / fat.spc;
    fat.cluster_bytes = fat.spc * SECTOR_SIZE;
    fat.free_hint = 0;
    if (fat.clusters < 65525 || !valid_cluster(fat.root_cluster)) return NULL; /* not FAT32 */

    /* The free-cluster hint in FSInfo goes stale as soon as we allocate; mark it unknown. */
    if (fsinfo && fsinfo < reserved && !bcache_read(fat.part_start + fsinfo, sec) &&
        *(uint32_t *)sec == 0x41615252) {
        *(uint32_t *)(sec + 488) = 0xFFFFFFFF;
        *(uint32_t *)(sec + 492) = 0xFFFFFFFF;
        bcache_write(fat.part_start + fsinfo, sec);
    }

    struct vnode *root = kzalloc(sizeof(*root));
    if (!root) return NULL;
    strncpy(root->name, "/", sizeof(root->name));
    root->type = PRIZMA_TYPE_DIR;
    root->ops = &fat_ops;
    root->fs = &fat;
    root->fs_cluster = fat.root_cluster;
    LOG_OK("Disk mounted at /home: FAT32, %u clusters of %u bytes", fat.clusters, fat.cluster_bytes);
    return root;
}
