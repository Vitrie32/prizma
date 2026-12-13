#pragma once
#include <prizma/types.h>

/* pmm.c: physical page frame allocator (bitmap) */
void pmm_init(void);
uint64_t pmm_alloc(void);              /* one zeroed 4 KiB frame, 0 on failure */
uint64_t pmm_alloc_contig(size_t pages);
void pmm_free(uint64_t phys);
void pmm_free_contig(uint64_t phys, size_t pages);
size_t pmm_total_pages(void);
size_t pmm_free_pages(void);

/* vmm.c: 4-level paging; the kernel owns its page tables after vmm_init */
#define VMM_WRITE   (1ULL << 1)
#define VMM_USER    (1ULL << 2)
#define VMM_PWT     (1ULL << 3)
#define VMM_PCD     (1ULL << 4)
#define VMM_NX      (1ULL << 63)
void vmm_init(void);
bool vmm_map(uint64_t virt, uint64_t phys, uint64_t flags);
void vmm_unmap(uint64_t virt);
uint64_t vmm_translate(uint64_t virt); /* physical address, or 0 if unmapped */

/* heap.c: kernel heap */
#define HEAP_BASE 0xffffc00000000000UL
#define HEAP_MAX  (256UL * 1024 * 1024)
void heap_init(void);
void *kmalloc(size_t size);
void *kzalloc(size_t size);
void *krealloc(void *ptr, size_t size);
void kfree(void *ptr);
size_t heap_used(void);
size_t heap_mapped(void);
