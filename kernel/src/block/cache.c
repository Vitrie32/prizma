#include <prizma/block.h>
#include <prizma/abi.h>
#include <prizma/lib.h>
#include <prizma/sched.h>
#include <prizma/mm.h>

/* Direct-mapped, write-through sector cache. File system metadata (FAT, directories) is read
 * over and over; this keeps those reads off the disk. Writes go straight through, so a crash
 * never loses acknowledged data. */

#define CACHE_LINES 128   /* 66 KiB: directories and the FAT stay hot; data streams through */

struct line { uint64_t sector; bool valid; uint8_t data[SECTOR_SIZE]; };
static struct line *lines;
static struct mutex lock;

static struct line *line_for(uint64_t sector) {
    if (!lines) lines = kzalloc(sizeof(struct line) * CACHE_LINES);
    return lines ? &lines[sector % CACHE_LINES] : NULL;
}

int bcache_read(uint64_t sector, void *buf) {
    mutex_lock(&lock);
    struct line *l = line_for(sector);
    int r = 0;
    if (l && l->valid && l->sector == sector) {
        memcpy(buf, l->data, SECTOR_SIZE);
    } else {
        r = disk_read(sector, 1, buf);
        if (!r && l) { l->sector = sector; l->valid = true; memcpy(l->data, buf, SECTOR_SIZE); }
    }
    mutex_unlock(&lock);
    return r;
}

int bcache_write(uint64_t sector, const void *buf) {
    mutex_lock(&lock);
    struct line *l = line_for(sector);
    int r = disk_write(sector, 1, buf);
    if (l) {
        if (!r) { l->sector = sector; l->valid = true; memcpy(l->data, buf, SECTOR_SIZE); }
        else if (l->sector == sector) l->valid = false;
    }
    mutex_unlock(&lock);
    return r;
}
