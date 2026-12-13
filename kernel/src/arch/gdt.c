#include <prizma/arch.h>
#include <prizma/lib.h>

struct tss {
    uint32_t reserved0;
    uint64_t rsp[3];
    uint64_t reserved1;
    uint64_t ist[7];
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap_base;
} PACKED;

struct gdtr { uint16_t limit; uint64_t base; } PACKED;

static uint64_t gdt[7];
static struct tss tss;

/* Separate stacks so a double fault or NMI never runs on a broken kernel stack. */
#define IST_STACK_SIZE 16384
static uint8_t df_stack[IST_STACK_SIZE] __attribute__((aligned(16)));
static uint8_t nmi_stack[IST_STACK_SIZE] __attribute__((aligned(16)));

void gdt_load_segments(void); /* arch/isr.S */

void gdt_init(void) {
    gdt[0] = 0;
    gdt[1] = 0x00AF9A000000FFFFULL; /* 0x08 kernel code, 64-bit */
    gdt[2] = 0x00CF92000000FFFFULL; /* 0x10 kernel data */
    gdt[3] = 0x00CFF2000000FFFFULL; /* 0x18 user data (DPL 3), order required by SYSRET */
    gdt[4] = 0x00AFFA000000FFFFULL; /* 0x20 user code (DPL 3) */

    memset(&tss, 0, sizeof(tss));
    tss.ist[0] = (uint64_t)(df_stack + IST_STACK_SIZE);
    tss.ist[1] = (uint64_t)(nmi_stack + IST_STACK_SIZE);
    tss.iomap_base = sizeof(tss);

    uint64_t base = (uint64_t)&tss, limit = sizeof(tss) - 1;
    gdt[5] = (limit & 0xFFFF) | ((base & 0xFFFFFF) << 16) | (0x89ULL << 40) |
             (((limit >> 16) & 0xF) << 48) | (((base >> 24) & 0xFF) << 56);
    gdt[6] = base >> 32;

    struct gdtr gdtr = { sizeof(gdt) - 1, (uint64_t)gdt };
    __asm__ volatile("lgdt %0" :: "m"(gdtr));
    gdt_load_segments();
    __asm__ volatile("ltr %w0" :: "r"((uint16_t)GDT_TSS));
}

void tss_set_rsp0(uint64_t rsp0) { tss.rsp[0] = rsp0; }
