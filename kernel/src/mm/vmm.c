#include <prizma/mm.h>
#include <prizma/boot.h>
#include <prizma/cpu.h>
#include <prizma/lib.h>
#include <prizma/log.h>

#define PTE_PRESENT (1ULL << 0)
#define PTE_HUGE    (1ULL << 7)
#define PTE_GLOBAL  (1ULL << 8)
#define PTE_ADDR    0x000FFFFFFFFFF000ULL
#define HUGE_2M     (2ULL * 1024 * 1024)

extern char __kernel_start[], __text_start[], __text_end[], __rodata_start[], __rodata_end[],
            __data_start[], __data_end[], __kernel_end[];

static uint64_t *kernel_pml4;
static uint64_t kernel_pml4_phys;

static uint64_t *next_level(uint64_t *table, size_t idx, bool alloc) {
    uint64_t e = table[idx];
    if (e & PTE_PRESENT) {
        if (e & PTE_HUGE) return NULL;
        return phys_to_virt(e & PTE_ADDR);
    }
    if (!alloc) return NULL;
    uint64_t frame = pmm_alloc();
    if (!frame) return NULL;
    /* Intermediate levels are permissive; the leaf entry decides the real rights. */
    table[idx] = frame | PTE_PRESENT | VMM_WRITE | VMM_USER;
    return phys_to_virt(frame);
}

static bool map_in(uint64_t *pml4, uint64_t virt, uint64_t phys, uint64_t flags, bool huge) {
    uint64_t *pdpt = next_level(pml4, (virt >> 39) & 0x1FF, true);
    if (!pdpt) return false;
    uint64_t *pd = next_level(pdpt, (virt >> 30) & 0x1FF, true);
    if (!pd) return false;
    size_t pdi = (virt >> 21) & 0x1FF;
    if (huge) {
        if (pd[pdi] & PTE_PRESENT) return (pd[pdi] & PTE_HUGE) != 0; /* already covered */
        pd[pdi] = (phys & PTE_ADDR) | flags | PTE_PRESENT | PTE_HUGE;
        return true;
    }
    uint64_t *pt = next_level(pd, pdi, true);
    if (!pt) return (pd[pdi] & PTE_HUGE) != 0;
    pt[(virt >> 12) & 0x1FF] = (phys & PTE_ADDR) | flags | PTE_PRESENT;
    return true;
}

static uint64_t *leaf(uint64_t virt, uint64_t *page_size) {
    uint64_t *pdpt = next_level(kernel_pml4, (virt >> 39) & 0x1FF, false);
    if (!pdpt) return NULL;
    uint64_t *pd = next_level(pdpt, (virt >> 30) & 0x1FF, false);
    if (!pd) return NULL;
    uint64_t *pde = &pd[(virt >> 21) & 0x1FF];
    if ((*pde & PTE_PRESENT) && (*pde & PTE_HUGE)) { *page_size = HUGE_2M; return pde; }
    uint64_t *pt = next_level(pd, (virt >> 21) & 0x1FF, false);
    if (!pt) return NULL;
    *page_size = PAGE_SIZE;
    return &pt[(virt >> 12) & 0x1FF];
}

static void map_kernel_range(char *start, char *end, uint64_t flags) {
    struct limine_executable_address_response *ka = boot_kernel_address();
    for (uint64_t v = (uint64_t)start; v < (uint64_t)end; v += PAGE_SIZE) {
        uint64_t p = v - ka->virtual_base + ka->physical_base;
        if (!map_in(kernel_pml4, v, p, flags | PTE_GLOBAL, false)) panic("vmm: out of memory mapping kernel");
    }
}

static void map_hhdm_range(uint64_t base, uint64_t end, uint64_t flags) {
    base = ALIGN_DOWN(base, PAGE_SIZE);
    end = ALIGN_UP(end, PAGE_SIZE);
    while (base < end) {
        bool huge = (base % HUGE_2M) == 0 && end - base >= HUGE_2M;
        if (!map_in(kernel_pml4, base + hhdm_offset, base, flags, huge)) panic("vmm: out of memory mapping HHDM");
        base += huge ? HUGE_2M : PAGE_SIZE;
    }
}

void vmm_init(void) {
    /* Enable no-execute (EFER.NXE) and global pages (CR4.PGE). */
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000080));
    lo |= 1 << 11;
    __asm__ volatile("wrmsr" :: "a"(lo), "d"(hi), "c"(0xC0000080));
    uint64_t cr4;
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    __asm__ volatile("mov %0, %%cr4" :: "r"(cr4 | (1 << 7)));

    kernel_pml4_phys = pmm_alloc();
    if (!kernel_pml4_phys) panic("vmm: no memory for PML4");
    kernel_pml4 = phys_to_virt(kernel_pml4_phys);

    map_kernel_range(__kernel_start, __text_start, VMM_WRITE | VMM_NX); /* Limine requests */
    map_kernel_range(__text_start, __text_end, 0);
    map_kernel_range(__rodata_start, __rodata_end, VMM_NX);
    map_kernel_range(__data_start, __kernel_end, VMM_WRITE | VMM_NX);

    /* Direct map: the first 4 GiB (legacy areas, ACPI, MMIO) plus every memory map entry. */
    map_hhdm_range(0, 4ULL << 30, VMM_WRITE | VMM_NX);
    struct limine_memmap_response *mm = boot_memmap();
    for (uint64_t i = 0; i < mm->entry_count; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        if (e->type == LIMINE_MEMMAP_BAD_MEMORY) continue;
        map_hhdm_range(e->base, e->base + e->length, VMM_WRITE | VMM_NX);
    }

    /* New address spaces copy the kernel-half PML4 entries once, so every kernel slot that gets
     * mappings later must already have its PDPT. After boot only the heap grows (the direct map
     * and the kernel image are complete), so that one slot is enough: 4 KiB instead of 1 MiB. */
    if (!next_level(kernel_pml4, (HEAP_BASE >> 39) & 0x1FF, true)) panic("vmm: out of memory for the heap PDPT");

    write_cr3(kernel_pml4_phys);
}

bool vmm_map(uint64_t virt, uint64_t phys, uint64_t flags) {
    uint64_t f = irq_save();
    bool ok = map_in(kernel_pml4, virt, phys, flags, false);
    irq_restore(f);
    if (ok) invlpg(virt);
    return ok;
}

void vmm_unmap(uint64_t virt) {
    uint64_t size;
    uint64_t f = irq_save();
    uint64_t *e = leaf(virt, &size);
    if (e && size == PAGE_SIZE) *e = 0;
    irq_restore(f);
    invlpg(virt);
}

uint64_t vmm_translate(uint64_t virt) {
    uint64_t size;
    uint64_t *e = leaf(virt, &size);
    if (!e || !(*e & PTE_PRESENT)) return 0;
    return (*e & PTE_ADDR & ~(size - 1)) + (virt & (size - 1));
}

uint64_t vmm_kernel_space(void) { return kernel_pml4_phys; }

uint64_t vmm_space_create(void) {
    uint64_t phys = pmm_alloc();
    if (!phys) return 0;
    uint64_t *pml4 = phys_to_virt(phys);
    for (size_t i = 256; i < 512; i++) pml4[i] = kernel_pml4[i];
    return phys;
}

void vmm_space_destroy(uint64_t space) {
    uint64_t *pml4 = phys_to_virt(space);
    for (size_t i = 0; i < 256; i++) {
        if (!(pml4[i] & PTE_PRESENT)) continue;
        uint64_t *pdpt = phys_to_virt(pml4[i] & PTE_ADDR);
        for (size_t j = 0; j < 512; j++) {
            if (!(pdpt[j] & PTE_PRESENT)) continue;
            uint64_t *pd = phys_to_virt(pdpt[j] & PTE_ADDR);
            for (size_t k = 0; k < 512; k++) {
                if (!(pd[k] & PTE_PRESENT)) continue;
                uint64_t *pt = phys_to_virt(pd[k] & PTE_ADDR);
                for (size_t l = 0; l < 512; l++)
                    if (pt[l] & PTE_PRESENT) pmm_free(pt[l] & PTE_ADDR);
                pmm_free(pd[k] & PTE_ADDR);
            }
            pmm_free(pdpt[j] & PTE_ADDR);
        }
        pmm_free(pml4[i] & PTE_ADDR);
    }
    pmm_free(space);
}

bool vmm_map_in(uint64_t space, uint64_t virt, uint64_t phys, uint64_t flags) {
    uint64_t f = irq_save();
    bool ok = map_in(phys_to_virt(space), virt, phys, flags, false);
    irq_restore(f);
    if (ok && read_cr3() == space) invlpg(virt);
    return ok;
}

static uint64_t *leaf_in(uint64_t space, uint64_t virt) {
    uint64_t *pdpt = next_level(phys_to_virt(space), (virt >> 39) & 0x1FF, false);
    if (!pdpt) return NULL;
    uint64_t *pd = next_level(pdpt, (virt >> 30) & 0x1FF, false);
    if (!pd) return NULL;
    uint64_t *pt = next_level(pd, (virt >> 21) & 0x1FF, false);
    if (!pt) return NULL;
    return &pt[(virt >> 12) & 0x1FF];
}

uint64_t vmm_unmap_in(uint64_t space, uint64_t virt) {
    uint64_t f = irq_save();
    uint64_t *e = leaf_in(space, virt), phys = 0;
    if (e && (*e & PTE_PRESENT)) { phys = *e & PTE_ADDR; *e = 0; }
    irq_restore(f);
    if (phys && read_cr3() == space) invlpg(virt);
    return phys;
}

uint64_t vmm_query(uint64_t space, uint64_t virt) {
    uint64_t *e = leaf_in(space, virt);
    return e && (*e & PTE_PRESENT) ? *e : 0;
}

void vmm_switch(uint64_t space) {
    if (read_cr3() != space) write_cr3(space);
}
