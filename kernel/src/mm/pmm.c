#include <prizma/mm.h>
#include <prizma/boot.h>
#include <prizma/cpu.h>
#include <prizma/lib.h>
#include <prizma/log.h>

/* One bit per 4 KiB frame up to the highest usable address. 1 = used. */
static uint8_t *bitmap;
/* Extra owners of shared frames (beyond the first), in a small open-addressing table: only a
 * handful of frames are ever shared, so a counter per frame (a byte per 4 KiB of RAM) would
 * mostly hold zeros. */
#define SHARED_SLOTS 1024
static struct { uint64_t frame; uint32_t extra; } shared[SHARED_SLOTS];
/* Usable RAM regions (frame ranges). Anything else, such as the initrd module, is not ours. */
#define REGIONS_MAX 64
static struct { uint64_t from, to; } regions[REGIONS_MAX];
static int region_count;

static int shared_slot(size_t f, bool create) {
    unsigned h = (unsigned)(f * 2654435761u) % SHARED_SLOTS;
    for (unsigned n = 0; n < SHARED_SLOTS; n++, h = (h + 1) % SHARED_SLOTS) {
        if (shared[h].frame == f + 1) return (int)h;
        if (!shared[h].frame) {
            if (!create) return -1;
            shared[h].frame = f + 1;
            shared[h].extra = 0;
            return (int)h;
        }
    }
    return -1;
}
static size_t bitmap_frames, total_pages, free_pages, next_hint;

static inline void bit_set(size_t i)   { bitmap[i / 8] |= 1 << (i % 8); }
static inline void bit_clear(size_t i) { bitmap[i / 8] &= ~(1 << (i % 8)); }
static inline bool bit_test(size_t i)  { return bitmap[i / 8] & (1 << (i % 8)); }

void pmm_init(void) {
    struct limine_memmap_response *mm = boot_memmap();
    uint64_t top = 0;
    for (uint64_t i = 0; i < mm->entry_count; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE && e->base + e->length > top) top = e->base + e->length;
    }
    bitmap_frames = top / PAGE_SIZE;
    size_t bitmap_bytes = ALIGN_UP(DIV_ROUND_UP(bitmap_frames, 8), PAGE_SIZE);

    /* Place the bitmap at the start of the first usable region that fits it. */
    uint64_t bitmap_phys = 0;
    for (uint64_t i = 0; i < mm->entry_count; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->type != LIMINE_MEMMAP_USABLE) continue;
        uint64_t base = e->base ? e->base : PAGE_SIZE; /* keep physical page 0 out of use */
        if (e->base + e->length >= base + bitmap_bytes) { bitmap_phys = base; break; }
    }
    if (!bitmap_phys) panic("pmm: no room for the frame bitmap");
    bitmap = phys_to_virt(bitmap_phys);
    memset(bitmap, 0xFF, bitmap_bytes);

    for (uint64_t i = 0; i < mm->entry_count; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->type != LIMINE_MEMMAP_USABLE) continue;
        if (region_count < REGIONS_MAX) {
            regions[region_count].from = ALIGN_UP(e->base, PAGE_SIZE) / PAGE_SIZE;
            regions[region_count].to = (e->base + e->length) / PAGE_SIZE;
            region_count++;
        }
        for (uint64_t a = ALIGN_UP(e->base, PAGE_SIZE); a + PAGE_SIZE <= e->base + e->length; a += PAGE_SIZE) {
            bit_clear(a / PAGE_SIZE);
            total_pages++;
            free_pages++;
        }
    }
    for (uint64_t a = bitmap_phys; a < bitmap_phys + bitmap_bytes; a += PAGE_SIZE) {
        bit_set(a / PAGE_SIZE);
        free_pages--;
    }
    if (!bit_test(0)) { bit_set(0); free_pages--; } /* never hand out physical address 0 */
}

uint64_t pmm_alloc_contig(size_t pages) {
    if (pages == 0) return 0;
    uint64_t flags = irq_save();
    for (int pass = 0; pass < 2; pass++) {
        size_t start = pass == 0 ? next_hint : 0, end = pass == 0 ? bitmap_frames : next_hint;
        size_t run = 0;
        for (size_t i = start; i < end; i++) {
            if (bit_test(i)) { run = 0; continue; }
            if (++run == pages) {
                size_t first = i + 1 - pages;
                for (size_t j = first; j <= i; j++) bit_set(j);
                free_pages -= pages;
                next_hint = i + 1;
                irq_restore(flags);
                memset(phys_to_virt(first * PAGE_SIZE), 0, pages * PAGE_SIZE);
                return first * PAGE_SIZE;
            }
        }
    }
    irq_restore(flags);
    return 0;
}

uint64_t pmm_alloc(void) { return pmm_alloc_contig(1); }

void pmm_free_contig(uint64_t phys, size_t pages) {
    uint64_t flags = irq_save();
    for (size_t i = 0; i < pages; i++) {
        size_t f = phys / PAGE_SIZE + i;
        if (!pmm_owns(f * PAGE_SIZE)) continue;   /* initrd or kernel image mapped directly */
        if (!bit_test(f)) panic("pmm: double free or bad frame 0x%lx", f * PAGE_SIZE);
        int slot = shared_slot(f, false);
        if (slot >= 0) {
            if (shared[slot].extra) { shared[slot].extra--; continue; }
            shared[slot].frame = 0;   /* last owner: drop the entry (rehash its neighbours) */
            for (unsigned h = (unsigned)(slot + 1) % SHARED_SLOTS; shared[h].frame; h = (h + 1) % SHARED_SLOTS) {
                uint64_t moved = shared[h].frame - 1;
                uint32_t extra = shared[h].extra;
                shared[h].frame = 0;
                int to = shared_slot(moved, true);
                shared[to].extra = extra;
            }
        }
        bit_clear(f);
        free_pages++;
    }
    if (phys / PAGE_SIZE < next_hint) next_hint = phys / PAGE_SIZE;
    irq_restore(flags);
}

void pmm_free(uint64_t phys) { pmm_free_contig(phys, 1); }

bool pmm_owns(uint64_t phys) {
    uint64_t f = phys / PAGE_SIZE;
    for (int i = 0; i < region_count; i++)
        if (f >= regions[i].from && f < regions[i].to) return true;
    return false;
}

void pmm_ref(uint64_t phys) {
    size_t f = phys / PAGE_SIZE;
    if (!pmm_owns(phys)) return;
    uint64_t flags = irq_save();
    int slot = bit_test(f) ? shared_slot(f, true) : -1;
    if (slot >= 0) shared[slot].extra++;
    irq_restore(flags);
}
size_t pmm_total_pages(void) { return total_pages; }
size_t pmm_free_pages(void) { return free_pages; }
