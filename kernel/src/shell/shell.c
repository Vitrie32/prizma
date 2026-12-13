#include <prizma/boot.h>
#include <prizma/cpu.h>
#include <prizma/drivers.h>
#include <prizma/lib.h>
#include <prizma/log.h>
#include <prizma/mm.h>
#include <prizma/shell.h>
#include <prizma/version.h>
#include <prizma/vfs.h>

#define MAX_LINE 256
#define MAX_ARGS 16
#define PROMPT "\x1b[96mprizma> \x1b[0m"
#define CLEAR_SCREEN "\x1b[2J\x1b[H"

static void cmd_help(char **args);

static void cmd_clear(char **args) {
    UNUSED(args);
    kputs(CLEAR_SCREEN);
}

static void cmd_echo(char **args) {
    for (size_t i = 0; args[i]; i++) {
        if (i) kputc(' ');
        kputs(args[i]);
    }
    kputc('\n');
}

static void cmd_ls(char **args) {
    if (args[0] && args[1]) { kputs("usage: ls [path]\n"); return; }
    const char *path = args[0] ? args[0] : "/";
    struct vnode *n = vfs_lookup(path);
    if (!n) { kprintf("ls: %s: not found\n", path); return; }
    if (n->type != PRIZMA_TYPE_DIR) {
        kprintf("%8lu  %s\n", n->size, n->name);
        return;
    }
    struct prizma_dirent entry;
    for (uint64_t i = 0; vfs_readdir(n, i, &entry) == 0; i++)
        kprintf("%8lu  %s%s\n", entry.size, entry.name, entry.type == PRIZMA_TYPE_DIR ? "/" : "");
}

static void cmd_cat(char **args) {
    if (!args[0] || args[1]) { kputs("usage: cat <path>\n"); return; }
    struct vnode *n = vfs_lookup(args[0]);
    if (!n) { kprintf("cat: %s: not found\n", args[0]); return; }
    if (n->type == PRIZMA_TYPE_DIR) { kprintf("cat: %s: is a directory\n", args[0]); return; }
    char buf[256];
    uint64_t off = 0;
    int64_t count;
    while ((count = vfs_read(n, off, buf, sizeof(buf))) > 0) {
        for (int64_t i = 0; i < count; i++) kputc(buf[i]);
        off += count;
    }
    if (count < 0) kprintf("cat: %s: read error %ld\n", args[0], count);
}

static void cmd_version(char **args) {
    UNUSED(args);
    kprintf("%s %s \"%s\"\n", PRIZMA_NAME, PRIZMA_VERSION, PRIZMA_CODENAME);
}

static void cmd_uptime(char **args) {
    UNUSED(args);
    uint64_t ms = timer_uptime_ms(), sec = ms / 1000;
    kprintf("%lu:%02lu:%02lu.%02lu\n", sec / 3600, sec / 60 % 60, sec % 60, ms / 10 % 100);
}

static void print_pages(const char *label, size_t pages) {
    size_t kib = pages * (PAGE_SIZE / 1024);
    kprintf("  %-5s %zu MiB (%zu KiB)\n", label, kib / 1024, kib);
}

static void cmd_mem(char **args) {
    UNUSED(args);
    size_t total = pmm_total_pages(), free = pmm_free_pages();
    kputs("Physical memory\n");
    print_pages("total", total);
    print_pages("free", free);
    print_pages("used", total - free);
    kprintf("Heap: %zu bytes used, %zu bytes mapped\n", heap_used(), heap_mapped());
}

static void cmd_cpu(char **args) {
    UNUSED(args);
    uint32_t a, b, c, d;
    char vendor[13] = {0};
    cpuid(0, 0, &a, &b, &c, &d);
    memcpy(vendor, &b, 4);
    memcpy(vendor + 4, &d, 4);
    memcpy(vendor + 8, &c, 4);
    kprintf("Vendor: %s\n", vendor);

    cpuid(0x80000000, 0, &a, &b, &c, &d);
    uint32_t max_ext = a;
    if (max_ext >= 0x80000004) {
        char brand[49] = {0};
        for (unsigned i = 0; i < 3; i++) {
            uint32_t words[4];
            cpuid(0x80000002 + i, 0, &words[0], &words[1], &words[2], &words[3]);
            memcpy(brand + i * 16, words, sizeof(words));
        }
        kprintf("Brand: %s\n", brand);
    }

    bool nx = false;
    if (max_ext >= 0x80000001) {
        cpuid(0x80000001, 0, &a, &b, &c, &d);
        nx = (d & (1u << 20)) != 0;
    }
    cpuid(1, 0, &a, &b, &c, &d);
    unsigned family = (a >> 8) & 15, model = (a >> 4) & 15;
    if (family == 6 || family == 15) model |= ((a >> 16) & 15) << 4;
    if (family == 15) family += (a >> 20) & 255;
    kprintf("Family %u, model %u, stepping %u\n", family, model, a & 15);
    kprintf("Features: apic=%u sse2=%u nx=%u x2apic=%u hypervisor=%u\n",
            (d >> 9) & 1, (d >> 26) & 1, (unsigned)nx, (c >> 21) & 1, c >> 31);
}

static void cmd_memmap(char **args) {
    UNUSED(args);
    static const char *const names[] = {
        [LIMINE_MEMMAP_USABLE] = "usable",
        [LIMINE_MEMMAP_RESERVED] = "reserved",
        [LIMINE_MEMMAP_ACPI_RECLAIMABLE] = "ACPI reclaimable",
        [LIMINE_MEMMAP_ACPI_NVS] = "ACPI NVS",
        [LIMINE_MEMMAP_BAD_MEMORY] = "bad memory",
        [LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE] = "bootloader reclaimable",
        [LIMINE_MEMMAP_EXECUTABLE_AND_MODULES] = "executable and modules",
        [LIMINE_MEMMAP_FRAMEBUFFER] = "framebuffer",
    };
    struct limine_memmap_response *map = boot_memmap();
    kputs("Base               Length             Type\n");
    for (uint64_t i = 0; i < map->entry_count; i++) {
        struct limine_memmap_entry *entry = map->entries[i];
        kprintf("0x%016lx 0x%016lx %s\n", entry->base, entry->length,
                entry->type < ARRAY_SIZE(names) ? names[entry->type] : "unknown");
    }
}

static void cmd_sleep(char **args) {
    uint64_t ms;
    if (!args[0] || args[1] || !str_to_u64(args[0], &ms) || ms > (UINT64_MAX - 999) / TIMER_HZ) {
        kputs("usage: sleep <ms>\n");
        return;
    }
    timer_sleep_ms(ms);
}

static bool canonical(uint64_t va) {
    /* Four-level paging sign-extends bit 47. The page walker only uses bits 47..0. */
    return (va >> 47) == 0 || (va >> 47) == 0x1ffff;
}

static void cmd_peek(char **args) {
    char prefixed[MAX_LINE + 3];
    uint64_t va;
    if (!args[0] || args[1]) { kputs("usage: peek <hex address>\n"); return; }
    const char *s = args[0];
    if (s[0] != '0' || (s[1] != 'x' && s[1] != 'X')) {
        snprintf(prefixed, sizeof(prefixed), "0x%s", s);
        s = prefixed;
    }
    if (!str_to_u64(s, &va)) { kputs("usage: peek <hex address>\n"); return; }

    /* A 16-byte read can span two pages. Validate both ends before touching either. */
    if (va > UINT64_MAX - 15 || !canonical(va) || !canonical(va + 15) ||
        !vmm_translate(va) || !vmm_translate(va + 15)) {
        kputs("peek: unmapped or invalid address\n");
        return;
    }
    kprintf("%016lx:", va);
    for (size_t i = 0; i < 16; i++) kprintf(" %02x", (unsigned)*(volatile uint8_t *)(va + i));
    kputc('\n');
}

static void cmd_ticks(char **args) {
    UNUSED(args);
    kprintf("%lu\n", timer_ticks());
}

static void cmd_panic(char **args) {
    UNUSED(args);
    panic("requested by user");
}

static void cmd_fault(char **args) {
    UNUSED(args);
    (void)*(volatile uint8_t *)0xdead0000UL;
}

static void cmd_layout(char **args) {
    if (args[0] && !keyboard_set_layout(args[0])) {
        kprintf("layout: unknown layout '%s' (available: tr, us)\n", args[0]);
        return;
    }
    kprintf("Keyboard layout: %s\n", keyboard_layout());
}

static void cmd_reboot(char **args) {
    UNUSED(args);
    power_reboot();
}

static void cmd_poweroff(char **args) {
    UNUSED(args);
    power_off();
}

static const struct {
    const char *name, *help;
    void (*run)(char **args);
} commands[] = {
    { "help",     "List commands", cmd_help },
    { "ls",       "[path]  List files and sizes", cmd_ls },
    { "cat",      "<path>  Print a file", cmd_cat },
    { "clear",    "Clear the screen", cmd_clear },
    { "echo",     "<text...>  Print the arguments", cmd_echo },
    { "version",  "Show the kernel version", cmd_version },
    { "uptime",   "Show time since boot", cmd_uptime },
    { "mem",      "Show physical and heap memory usage", cmd_mem },
    { "cpu",      "Show CPU identification and features", cmd_cpu },
    { "memmap",   "List boot memory regions", cmd_memmap },
    { "sleep",    "<ms>  Wait for the given milliseconds", cmd_sleep },
    { "peek",     "<hex address>  Read 16 bytes of virtual memory", cmd_peek },
    { "layout",   "[tr|us]  Show or change the keyboard layout", cmd_layout },
    { "ticks",    "Show the PIT tick count", cmd_ticks },
    { "panic",    "Trigger a kernel panic", cmd_panic },
    { "fault",    "Trigger a page fault", cmd_fault },
    { "reboot",   "Restart the machine", cmd_reboot },
    { "halt",     "Power off the machine", cmd_poweroff },
    { "poweroff", "Power off the machine", cmd_poweroff },
};

static void cmd_help(char **args) {
    UNUSED(args);
    for (size_t i = 0; i < ARRAY_SIZE(commands); i++)
        kprintf("  %-8s %s\n", commands[i].name, commands[i].help);
}

static void execute(char *line) {
    char *argv[MAX_ARGS + 1];
    size_t argc = 0;
    while (*line) {
        while (*line == ' ') line++;
        if (!*line) break;
        if (argc == MAX_ARGS) { kputs("too many arguments\n"); return; }
        argv[argc++] = line;
        while (*line && *line != ' ') line++;
        if (*line) *line++ = '\0';
    }
    if (!argc) return;
    argv[argc] = NULL;
    for (size_t i = 0; i < ARRAY_SIZE(commands); i++) {
        if (strcmp(argv[0], commands[i].name) == 0) {
            commands[i].run(argv + 1);
            return;
        }
    }
    kprintf("%s: command not found; type 'help'\n", argv[0]);
}

void shell_run(void) {
    char line[MAX_LINE + 1];
    size_t len = 0;
    kputs("Welcome to Prizma. Type 'help' for commands.\n" PROMPT);
    for (;;) {
        char c = input_getc();
        switch (c) {
        case '\n':
            kputc('\n');
            line[len] = '\0';
            execute(line);
            len = 0;
            kputs(PROMPT);
            break;
        case '\b':
            if (!len) break;
            /* Remove one whole UTF-8 character: its continuation bytes, then the lead byte. */
            while (len && ((uint8_t)line[len - 1] & 0xC0) == 0x80) len--;
            if (len) len--;
            kputs("\b \b");
            break;
        case 0x03:
            kputs("^C\n" PROMPT);
            len = 0;
            break;
        case 0x0c:
            kputs(CLEAR_SCREEN PROMPT);
            for (size_t i = 0; i < len; i++) kputc(line[i]);
            break;
        default:
            if ((c >= ' ' && c <= '~' && len < MAX_LINE) || ((uint8_t)c >= 0x80 && len + 4 <= MAX_LINE)) {
                line[len++] = c;
                kputc(c);
            }
        }
    }
}
