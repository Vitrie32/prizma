#include <prizma/mm.h>
#include <prizma/boot.h>
#include <prizma/cpu.h>
#include <prizma/lib.h>
#include <prizma/log.h>

/* One bit per 4 KiB frame up to the highest usable address. 1 = used. */
static uint8_t *bitmap;
/* Extra owners per frame beyond the first, for pages shared between processes (program code,
 * mapped system files). 255 means "pinned": such a frame is never freed again. */
static uint8_t *extra_refs;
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
    size_t bitmap_bytes = ALIGN_UP(DIV_ROUND_UP(bitmap_frames, 8) + bitmap_frames, PAGE_SIZE);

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
    memset(bitmap, 0xFF, DIV_ROUND_UP(bitmap_frames, 8));
    extra_refs = bitmap + DIV_ROUND_UP(bitmap_frames, 8);
    memset(extra_refs, 0, bitmap_frames);

    for (uint64_t i = 0; i < mm->entry_count; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->type != LIMINE_MEMMAP_USABLE) continue;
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
        if (f >= bitmap_frames || !bit_test(f)) panic("pmm: double free or bad frame 0x%lx", f * PAGE_SIZE);
        if (extra_refs[f]) {
            if (extra_refs[f] != 255) extra_refs[f]--;
            continue;
        }
        bit_clear(f);
        free_pages++;
    }
    if (phys / PAGE_SIZE < next_hint) next_hint = phys / PAGE_SIZE;
    irq_restore(flags);
}

void pmm_free(uint64_t phys) { pmm_free_contig(phys, 1); }

void pmm_ref(uint64_t phys) {
    size_t f = phys / PAGE_SIZE;
    uint64_t flags = irq_save();
    if (f < bitmap_frames && bit_test(f) && extra_refs[f] != 255) extra_refs[f]++;
    irq_restore(flags);
}
size_t pmm_total_pages(void) { return total_pages; }
size_t pmm_free_pages(void) { return free_pages; }
