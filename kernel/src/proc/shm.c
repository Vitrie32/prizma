#include <prizma/proc.h>
#include <prizma/cpu.h>
#include <prizma/lib.h>
#include <prizma/mm.h>

/* Shared memory objects: page frames owned by the object, mapped into any number of processes.
 * A process holds one reference per object from create or map until unmap or exit. */

#define SHM_OBJECTS 128
#define SHM_MAX_SIZE (64UL * 1024 * 1024)

struct shm_object {
    int id;
    uint64_t pages;
    uint64_t *frames;
    int refs;
};

static struct shm_object objects[SHM_OBJECTS];
static int next_id = 1;

static struct shm_object *find(int id) {
    for (int i = 0; i < SHM_OBJECTS; i++) if (objects[i].id == id && id) return &objects[i];
    return NULL;
}

static void put(struct shm_object *o) {
    if (--o->refs > 0) return;
    for (uint64_t i = 0; i < o->pages; i++) pmm_free(o->frames[i]);
    kfree(o->frames);
    o->id = 0;
}

static struct shm_ref *ref_of(struct process *p, int id) {
    for (int i = 0; i < MAX_SHM; i++) if (p->shm[i].id == id) return &p->shm[i];
    return NULL;
}

int shm_create(struct process *p, uint64_t size) {
    if (size == 0 || size > SHM_MAX_SIZE) return -PRIZMA_EINVAL;
    struct shm_ref *slot = ref_of(p, 0);
    if (!slot) return -PRIZMA_EMFILE;
    struct shm_object *o = NULL;
    for (int i = 0; i < SHM_OBJECTS && !o; i++) if (!objects[i].id) o = &objects[i];
    if (!o) return -PRIZMA_ENOMEM;
    uint64_t pages = DIV_ROUND_UP(size, PAGE_SIZE);
    uint64_t *frames = kzalloc(pages * sizeof(uint64_t));
    if (!frames) return -PRIZMA_ENOMEM;
    for (uint64_t i = 0; i < pages; i++) {
        frames[i] = pmm_alloc();
        if (!frames[i]) {
            while (i--) pmm_free(frames[i]);
            kfree(frames);
            return -PRIZMA_ENOMEM;
        }
    }
    *o = (struct shm_object){ .id = next_id++, .pages = pages, .frames = frames, .refs = 1 };
    *slot = (struct shm_ref){ .id = o->id };
    return o->id;
}

/* Lowest address in the shm region where `pages` pages fit between the current mappings.
 * Reusing freed ranges keeps the region (and its page tables) from growing forever while windows
 * repeatedly release and get back their buffers. */
static uint64_t free_range(struct process *p, uint64_t pages) {
    uint64_t addr = SHM_USER_BASE;
    for (bool moved = true; moved;) {
        moved = false;
        for (int i = 0; i < MAX_SHM; i++) {
            struct shm_ref *r = &p->shm[i];
            if (!r->id || !r->addr) continue;
            uint64_t start = r->addr, end = r->addr + (r->pages + 1) * PAGE_SIZE;
            if (addr < end && start < addr + pages * PAGE_SIZE) { addr = end; moved = true; }
        }
    }
    return addr;
}

int64_t shm_map(struct process *p, int id) {
    struct shm_object *o = find(id);
    if (!o) return -PRIZMA_ENOENT;
    struct shm_ref *r = ref_of(p, id);
    if (r && r->addr) return (int64_t)r->addr;
    if (!r) {
        r = ref_of(p, 0);
        if (!r) return -PRIZMA_EMFILE;
        *r = (struct shm_ref){ .id = id };
        o->refs++;
    }
    uint64_t addr = free_range(p, o->pages + 1);   /* + one unmapped guard page */
    for (uint64_t i = 0; i < o->pages; i++) {
        if (!vmm_map_in(p->space, addr + i * PAGE_SIZE, o->frames[i], VMM_USER | VMM_WRITE | VMM_NX)) {
            for (uint64_t j = 0; j < i; j++) vmm_unmap_in(p->space, addr + j * PAGE_SIZE);
            return -PRIZMA_ENOMEM;
        }
    }
    r->addr = addr;
    r->pages = o->pages;
    return (int64_t)addr;
}

int shm_unmap(struct process *p, int id) {
    struct shm_ref *r = id ? ref_of(p, id) : NULL;
    if (!r) return -PRIZMA_ENOENT;
    /* Clear the PTEs without freeing: the frames belong to the object. */
    for (uint64_t i = 0; r->addr && i < r->pages; i++) vmm_unmap_in(p->space, r->addr + i * PAGE_SIZE);
    struct shm_object *o = find(id);
    *r = (struct shm_ref){ 0 };
    if (o) put(o);
    return 0;
}

void shm_release_all(struct process *p) {
    for (int i = 0; i < MAX_SHM; i++) if (p->shm[i].id) shm_unmap(p, p->shm[i].id);
}
