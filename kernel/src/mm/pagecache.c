#include <prizma/mm.h>
#include <prizma/boot.h>
#include <prizma/cpu.h>
#include <prizma/lib.h>
#include <prizma/vfs.h>

/* Pages of initrd files, filled once and shared read-only. The initrd never changes, so entries
 * never go stale and stay for the life of the system (they hold one reference each). */

#define BUCKETS 512

struct entry { struct vnode *node; uint64_t index, frame; struct entry *next; };
static struct entry *buckets[BUCKETS];

uint64_t pagecache_get(struct vnode *node, uint64_t index) {
    if (!node || !node->data || index * PAGE_SIZE >= node->size) return 0;
    /* The initrd is packed with every file starting on a page boundary (tools/mkinitrd.py), so
     * its pages can be mapped as they are: no copy at all. Those frames are not the allocator's,
     * so references and frees leave them alone. */
    uint64_t phys = virt_to_phys_hhdm(node->data);
    if (phys % PAGE_SIZE == 0 && !pmm_owns(phys)) return phys + index * PAGE_SIZE;
    unsigned b = (unsigned)(((uintptr_t)node >> 4) ^ index) % BUCKETS;
    uint64_t f = irq_save();
    for (struct entry *e = buckets[b]; e; e = e->next)
        if (e->node == node && e->index == index) {
            pmm_ref(e->frame);
            irq_restore(f);
            return e->frame;
        }
    irq_restore(f);

    struct entry *e = kmalloc(sizeof(*e));
    uint64_t frame = pmm_alloc();
    if (!e || !frame) { kfree(e); if (frame) pmm_free(frame); return 0; }
    uint64_t off = index * PAGE_SIZE, n = node->size - off < PAGE_SIZE ? node->size - off : PAGE_SIZE;
    memcpy(phys_to_virt(frame), node->data + off, n);   /* the rest of the frame is already zero */
    *e = (struct entry){ node, index, frame, NULL };
    f = irq_save();
    e->next = buckets[b];
    buckets[b] = e;
    pmm_ref(frame);   /* one reference stays with the cache */
    irq_restore(f);
    return frame;
}
