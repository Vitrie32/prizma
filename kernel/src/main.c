#include <prizma/arch.h>
#include <prizma/boot.h>
#include <prizma/drivers.h>
#include <prizma/lib.h>
#include <prizma/log.h>
#include <prizma/mm.h>
#include <prizma/shell.h>
#include <prizma/version.h>
#include <prizma/vfs.h>
#include <prizma/proc.h>
#include <prizma/sched.h>
#include <prizma/block.h>
#include <prizma/net.h>
void vfs_mount_all(void);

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

/* User-mode test programs run after the kernel tests; each exits 0 when all its checks pass. */
static const struct { const char *program, *label; } user_tests[] = {
    { "utest", "user mode tests" },
    { "fstest", "file system tests" },
    { "nettest", "network tests" },
    { "jstest", "JavaScript tests" },
    { "wintest", "Windows program tests" },
};

static bool run_selftests(void) {
    bool ok = selftest_run();
    for (size_t i = 0; i < ARRAY_SIZE(user_tests); i++) {
        char path[96];
        snprintf(path, sizeof(path), PROGRAMS_DIR "/%s", user_tests[i].program);
        if (!vfs_lookup(path)) continue;
        kprintf("Running %s in user mode\n", user_tests[i].program);
        const char *argv[] = { user_tests[i].program, NULL };
        int pid = process_spawn(path, argv, NULL);
        int code = pid < 0 ? pid : process_kernel_wait(pid);
        kprintf("  [%s] %s (exit %d)\n", code == 0 ? "PASS" : "FAIL", user_tests[i].label, code);
        ok = ok && code == 0;
    }
    return ok;
}

static void kernel_shell_thread(void *arg) {
    UNUSED(arg);
    shell_run();
}

/* Everything after early boot runs in a normal thread so it can sleep and block. */
static void kernel_main(void *arg) {
    UNUSED(arg);
    vfs_mount_all();
    if (cmdline_has("selftest")) {
        bool ok = run_selftests();
        qemu_debug_exit(ok ? 0x10 : 0x11);
        kprintf("selftest %s (no isa-debug-exit device)\n", ok ? "passed" : "FAILED");
        return;
    }
    if (!cmdline_has("kshell")) {
        const char *argv[] = { "init", NULL };
        int pid = process_spawn(PROGRAMS_DIR "/init", argv, NULL);
        if (pid > 0) {
            LOG_OK("Started init (pid %d)", pid);
            int code = process_kernel_wait(pid);
            kprintf("init exited with status %d; starting the kernel shell\n", code);
        } else {
            kprintf("Could not start init (error %d); starting the kernel shell\n", -pid);
        }
    }
    thread_create("kshell", kernel_shell_thread, NULL, NULL);
}

void kmain(void) {
    serial_init();
    boot_check();
    console_init();

    kprintf("\x1b[96m%s\x1b[0m %s \"%s\"\n\n", PRIZMA_NAME, PRIZMA_VERSION, PRIZMA_CODENAME);

    gdt_init();
    fpu_init();
    LOG_OK("GDT and TSS loaded, FPU/SSE enabled");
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
    sched_init();
    syscall_init();
    pic_init();
    pit_init();
    keyboard_init();
    mouse_init();
    bga_init();
    virtio_blk_init();
    net_init();
    serial_enable_irq();
    LOG_OK("Scheduler, system calls, PIT %d Hz, PS/2 keyboard, %s mouse, serial input", TIMER_HZ,
           mouse_is_absolute() ? "absolute (vmmouse)" : "PS/2");

    thread_create("main", kernel_main, NULL, NULL);
    sti();
    /* The boot thread is now the idle thread: it only runs when nothing else can. */
    for (;;) hlt();
}
