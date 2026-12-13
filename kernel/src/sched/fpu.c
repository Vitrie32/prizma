#include <prizma/sched.h>
#include <prizma/lib.h>

/* x87 and SSE for user programs. The kernel itself is compiled without SSE, so the state only
 * has to be saved and restored when threads switch (sched.c). */

static uint8_t clean_state[512] __attribute__((aligned(16)));

void fpu_init(void) {
    uint64_t cr0, cr4;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1UL << 2);            /* EM: no emulation */
    cr0 |= (1UL << 1) | (1UL << 5); /* MP, NE: native FPU errors */
    cr0 &= ~(1UL << 3);            /* TS: no lazy switching */
    __asm__ volatile("mov %0, %%cr0" :: "r"(cr0));
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1UL << 9) | (1UL << 10); /* OSFXSR, OSXMMEXCPT */
    __asm__ volatile("mov %0, %%cr4" :: "r"(cr4));
    uint32_t mxcsr = 0x1F80;        /* all SSE exceptions masked */
    __asm__ volatile("fninit; ldmxcsr %0; fxsave (%1)" :: "m"(mxcsr), "r"(clean_state) : "memory");
}

void fpu_init_state(uint8_t *area) {
    memcpy(area, clean_state, sizeof(clean_state));
}
