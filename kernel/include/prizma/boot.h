#pragma once
#include <prizma/types.h>
#include <limine.h>

/* Bootloader responses, valid after kmain starts. Boot-time memory is never reclaimed in v0.1. */
extern uint64_t hhdm_offset;
struct limine_memmap_response *boot_memmap(void);
struct limine_framebuffer *boot_framebuffer(void);
struct limine_executable_address_response *boot_kernel_address(void);
const char *boot_cmdline(void);
void *boot_rsdp(void);
/* A Limine module whose path ends with suffix (e.g. "initrd.tar"), or NULL. address is an HHDM pointer. */
struct limine_file *boot_module(const char *suffix);

static inline void *phys_to_virt(uint64_t phys) { return (void *)(phys + hhdm_offset); }
static inline uint64_t virt_to_phys_hhdm(const void *virt) { return (uint64_t)virt - hhdm_offset; }
