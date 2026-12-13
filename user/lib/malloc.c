#include <prizma.h>
#include <stdlib.h>
#include <string.h>

struct block {
    size_t size;
    struct block *next;
};

#define ALIGNMENT 16UL
#define CHUNK 4096UL
_Static_assert(sizeof(struct block) % ALIGNMENT == 0, "payload alignment");

/* Address order lets free coalesce by looking at just the two neighbours. */
static struct block *available;

static void merge_next(struct block *b) {
    struct block *next = b->next;
    if (next && (uintptr_t)(b + 1) + b->size == (uintptr_t)next) {
        b->size += sizeof(*next) + next->size;
        b->next = next->next;
    }
}

void free(void *ptr) {
    if (!ptr) return;
    struct block *b = (struct block *)ptr - 1;
    struct block **link = &available, *prev = NULL;
    while (*link && (uintptr_t)*link < (uintptr_t)b) {
        prev = *link;
        link = &prev->next;
    }
    b->next = *link;
    *link = b;
    merge_next(b);
    if (prev) merge_next(prev);
}

static struct block *grow(size_t size) {
    size_t bytes = size + sizeof(struct block);
    if (bytes < CHUNK) bytes = CHUNK;
    /* Applications may also use sbrk directly, leaving the break unaligned. */
    intptr_t brk = sbrk(0);
    if (brk < 0) return NULL;
    size_t pad = -(uintptr_t)brk % ALIGNMENT;
    intptr_t base = sbrk(bytes + pad);
    if (base < 0) return NULL;
    struct block *b = (void *)((uintptr_t)base + pad);
    b->size = bytes - sizeof(*b);
    return b;
}

void *malloc(size_t size) {
    if (!size || size > INT64_MAX - sizeof(struct block) - 2 * ALIGNMENT) return NULL;
    size = (size + ALIGNMENT - 1) & ~(ALIGNMENT - 1);
    struct block **link = &available;
    while (*link && (*link)->size < size) link = &(*link)->next;
    struct block *b = *link;
    if (b) *link = b->next;
    else {
        b = grow(size);
        if (!b) return NULL;
    }
    if (b->size - size >= sizeof(*b) + ALIGNMENT) {
        struct block *tail = (void *)((char *)(b + 1) + size);
        tail->size = b->size - size - sizeof(*b);
        b->size = size;
        free(tail + 1);
    }
    return b + 1;
}

void *calloc(size_t count, size_t size) {
    if (size && count > SIZE_MAX / size) return NULL;
    size_t bytes = count * size;
    void *p = malloc(bytes);
    if (p) memset(p, 0, bytes);
    return p;
}

void *realloc(void *ptr, size_t size) {
    if (!ptr) return malloc(size);
    if (!size) { free(ptr); return NULL; }
    struct block *b = (struct block *)ptr - 1;
    if (size <= b->size) return ptr;
    void *p = malloc(size);
    if (p) {
        memcpy(p, ptr, b->size);
        free(ptr);
    }
    return p;
}

size_t malloc_usable_size(void *ptr) {
    return ptr ? ((struct block *)ptr - 1)->size : 0;
}
