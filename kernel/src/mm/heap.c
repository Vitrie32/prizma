#include <prizma/mm.h>
#include <prizma/cpu.h>
#include <prizma/lib.h>
#include <prizma/log.h>

/* First-fit allocator over a contiguous virtual region that grows page by page.
 * Blocks form one address-ordered list; free neighbours are merged on kfree. */

#define HEAP_MAGIC 0x50524953u /* "PRIS" */
#define MIN_SPLIT 32

struct block {
    uint32_t magic;
    uint32_t free;
    size_t size;            /* payload bytes */
    struct block *prev, *next;
};
_Static_assert(sizeof(struct block) % 16 == 0, "block header must keep 16-byte alignment");

static struct block *head, *tail;
static size_t mapped, used;

static bool grow(size_t min_bytes) {
    size_t bytes = ALIGN_UP(min_bytes + sizeof(struct block), 16 * PAGE_SIZE);
    if (mapped + bytes > HEAP_MAX) return false;
    uint64_t start = HEAP_BASE + mapped;
    for (size_t off = 0; off < bytes; off += PAGE_SIZE) {
        uint64_t frame = pmm_alloc();
        if (!frame || !vmm_map(start + off, frame, VMM_WRITE | VMM_NX)) {
            if (frame) pmm_free(frame);
            for (size_t undo = 0; undo < off; undo += PAGE_SIZE) {
                pmm_free(vmm_translate(start + undo));
                vmm_unmap(start + undo);
            }
            return false;
        }
    }
    mapped += bytes;
    if (tail && tail->free) { tail->size += bytes; return true; }
    struct block *b = (struct block *)start;
    *b = (struct block){ HEAP_MAGIC, 1, bytes - sizeof(struct block), tail, NULL };
    if (tail) tail->next = b; else head = b;
    tail = b;
    return true;
}

void heap_init(void) {
    if (!grow(64 * 1024)) panic("heap: initial grow failed");
}

static void split(struct block *b, size_t size) {
    if (b->size < size + sizeof(struct block) + MIN_SPLIT) return;
    struct block *n = (struct block *)((uint8_t *)(b + 1) + size);
    *n = (struct block){ HEAP_MAGIC, 1, b->size - size - sizeof(struct block), b, b->next };
    if (b->next) b->next->prev = n; else tail = n;
    b->next = n;
    b->size = size;
}

void *kmalloc(size_t size) {
    if (size == 0) return NULL;
    size = ALIGN_UP(size, 16);
    uint64_t f = irq_save();
    for (int attempt = 0; attempt < 2; attempt++) {
        for (struct block *b = head; b; b = b->next) {
            if (!b->free || b->size < size) continue;
            split(b, size);
            b->free = 0;
            used += b->size;
            irq_restore(f);
            return b + 1;
        }
        if (!grow(size)) break;
    }
    irq_restore(f);
    return NULL;
}

void *kzalloc(size_t size) {
    void *p = kmalloc(size);
    if (p) memset(p, 0, size);
    return p;
}

void kfree(void *ptr) {
    if (!ptr) return;
    struct block *b = (struct block *)ptr - 1;
    if (b->magic != HEAP_MAGIC || b->free) panic("kfree: bad or double free at %p", ptr);
    uint64_t f = irq_save();
    b->free = 1;
    used -= b->size;
    if (b->next && b->next->free) {
        struct block *n = b->next;
        b->size += sizeof(struct block) + n->size;
        b->next = n->next;
        if (n->next) n->next->prev = b; else tail = b;
        n->magic = 0;
    }
    if (b->prev && b->prev->free) {
        struct block *p = b->prev;
        p->size += sizeof(struct block) + b->size;
        p->next = b->next;
        if (b->next) b->next->prev = p; else tail = p;
        b->magic = 0;
    }
    irq_restore(f);
}

void *krealloc(void *ptr, size_t size) {
    if (!ptr) return kmalloc(size);
    if (size == 0) { kfree(ptr); return NULL; }
    struct block *b = (struct block *)ptr - 1;
    if (b->size >= size) return ptr;
    void *n = kmalloc(size);
    if (!n) return NULL;
    memcpy(n, ptr, b->size);
    kfree(ptr);
    return n;
}

size_t heap_used(void) { return used; }
size_t heap_mapped(void) { return mapped; }
