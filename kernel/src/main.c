#include <prizma/arch.h>
#include <prizma/boot.h>
#include <prizma/drivers.h>
#include <prizma/lib.h>
#include <prizma/log.h>
#include <prizma/mm.h>
#include <prizma/shell.h>
#include <prizma/version.h>
#include <prizma/vfs.h>

void boot_check(void);
void kmain(void);

static bool cmdline_has(const char *word) {
    const char *s = boot_cmdline();
    size_t n = strlen(word);
    while (*s) {
        while (*s == ' ') s++;
        const char *e = s;
        while (*e && *e != ' ') e++;
        if ((size_t)(e - s) == n && strncmp(s, word, n) == 0) return true;
        s = e;
    }
    return false;
}

void kmain(void) {
    serial_init();
    boot_check();
    console_init();

    kprintf("\x1b[96m%s\x1b[0m %s \"%s\"\n\n", PRIZMA_NAME, PRIZMA_VERSION, PRIZMA_CODENAME);

    gdt_init();
    LOG_OK("GDT and TSS loaded");
    idt_init();
    LOG_OK("IDT loaded, 32 exception handlers");
    pmm_init();
    LOG_OK("Physical memory: %zu MiB usable, %zu MiB free",
           pmm_total_pages() * PAGE_SIZE >> 20, pmm_free_pages() * PAGE_SIZE >> 20);
    vmm_init();
    LOG_OK("Paging: kernel page tables active (W^X, NX)");
    heap_init();
    LOG_OK("Kernel heap at 0x%lx", HEAP_BASE);
    vfs_init();
    pic_init();
    pit_init();
    keyboard_init();
    sti();
    LOG_OK("Interrupts on: PIT %d Hz, PS/2 keyboard", TIMER_HZ);

    if (cmdline_has("selftest")) {
        bool ok = selftest_run();
        qemu_debug_exit(ok ? 0x10 : 0x11);
        kprintf("selftest %s (no isa-debug-exit device, halting)\n", ok ? "passed" : "FAILED");
        halt_forever();
    }

    shell_run();
}
