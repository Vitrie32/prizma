#include <prizma/proc.h>
#include <prizma/boot.h>
#include <prizma/lib.h>
#include <prizma/mm.h>

/* Loads a static ELF64 x86-64 executable into p's address space. Every field is checked against
 * the image size and the user half of the address space before it is used. */

struct elf64_ehdr {
    uint8_t ident[16];
    uint16_t type, machine;
    uint32_t version;
    uint64_t entry, phoff, shoff;
    uint32_t flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} PACKED;

struct elf64_phdr {
    uint32_t type, flags;
    uint64_t offset, vaddr, paddr, filesz, memsz, align;
} PACKED;

#define PT_LOAD 1
#define PF_X 1
#define PF_W 2
#define ET_EXEC 2
#define EM_X86_64 62
#define USER_MIN 0x10000UL

int elf_load(struct process *p, const uint8_t *image, uint64_t size) {
    if (size < sizeof(struct elf64_ehdr)) return -PRIZMA_ENOEXEC;
    const struct elf64_ehdr *eh = (const void *)image;
    if (memcmp(eh->ident, "\x7f" "ELF", 4) || eh->ident[4] != 2 || eh->ident[5] != 1 ||
        eh->type != ET_EXEC || eh->machine != EM_X86_64 || eh->phentsize != sizeof(struct elf64_phdr))
        return -PRIZMA_ENOEXEC;
    if (eh->phoff > size || (uint64_t)eh->phnum * sizeof(struct elf64_phdr) > size - eh->phoff)
        return -PRIZMA_ENOEXEC;
    if (eh->entry < USER_MIN || eh->entry >= USER_STACK_TOP - USER_STACK_SIZE) return -PRIZMA_ENOEXEC;

    uint64_t top = 0;
    const struct elf64_phdr *ph = (const void *)(image + eh->phoff);
    for (uint16_t i = 0; i < eh->phnum; i++) {
        const struct elf64_phdr *seg = &ph[i];
        if (seg->type != PT_LOAD || seg->memsz == 0) continue;
        uint64_t limit = USER_STACK_TOP - USER_STACK_SIZE - PAGE_SIZE;
        if (seg->filesz > seg->memsz || seg->offset > size || seg->filesz > size - seg->offset ||
            seg->vaddr < USER_MIN || seg->vaddr >= limit || seg->memsz > limit - seg->vaddr)
            return -PRIZMA_ENOEXEC;

        uint64_t flags = VMM_USER | ((seg->flags & PF_W) ? VMM_WRITE : 0) | ((seg->flags & PF_X) ? 0 : VMM_NX);
        uint64_t end = seg->vaddr + seg->memsz;
        for (uint64_t page = ALIGN_DOWN(seg->vaddr, PAGE_SIZE); page < end; page += PAGE_SIZE) {
            uint64_t entry = vmm_query(p->space, page), frame;
            if (entry) {
                /* Two segments share this page: keep the more permissive rights. */
                frame = entry & 0x000FFFFFFFFFF000UL;
                uint64_t merged = VMM_USER | ((entry | flags) & VMM_WRITE) | (entry & flags & VMM_NX);
                if (!vmm_map_in(p->space, page, frame, merged)) return -PRIZMA_ENOMEM;
            } else {
                frame = pmm_alloc();
                if (!frame || !vmm_map_in(p->space, page, frame, flags)) {
                    if (frame) pmm_free(frame);
                    return -PRIZMA_ENOMEM;
                }
                p->user_pages++;
            }
            /* Copy the part of the file image that falls into this page (frames start zeroed). */
            uint64_t copy_start = page > seg->vaddr ? page : seg->vaddr;
            uint64_t file_end = seg->vaddr + seg->filesz;
            uint64_t copy_end = page + PAGE_SIZE < file_end ? page + PAGE_SIZE : file_end;
            if (copy_start < copy_end)
                memcpy((uint8_t *)phys_to_virt(frame) + (copy_start - page),
                       image + seg->offset + (copy_start - seg->vaddr), copy_end - copy_start);
        }
        if (end > top) top = end;
    }
    if (!top) return -PRIZMA_ENOEXEC;
    p->entry = eh->entry;
    p->brk_start = p->brk = ALIGN_UP(top, PAGE_SIZE);
    return 0;
}
