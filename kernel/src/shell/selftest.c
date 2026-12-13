#include <prizma/arch.h>
#include <prizma/boot.h>
#include <prizma/drivers.h>
#include <prizma/lib.h>
#include <prizma/log.h>
#include <prizma/mm.h>
#include <prizma/shell.h>
#include <prizma/vfs.h>

static bool filled(const uint8_t *p, size_t size, uint8_t value) {
    for (size_t i = 0; i < size; i++)
        if (p[i] != value) return false;
    return true;
}

static const char *test_pmm(void) {
    uint64_t frames[64];
    size_t baseline = pmm_free_pages(), count = 0;
    const char *error = NULL;
    while (count < ARRAY_SIZE(frames)) {
        uint64_t frame = pmm_alloc();
        if (!frame) { error = "allocation failed"; break; }
        if (frame % PAGE_SIZE) { error = "unaligned frame"; break; }
        for (size_t i = 0; i < count; i++)
            if (frames[i] == frame) error = "duplicate frame";
        if (error) break;
        frames[count++] = frame;
        void *p = phys_to_virt(frame);
        if (!filled(p, PAGE_SIZE, 0)) { error = "frame was not zeroed"; break; }
        memset(p, (int)count, PAGE_SIZE);
    }
    for (size_t i = 0; i < count; i++) {
        if (!error && !filled(phys_to_virt(frames[i]), PAGE_SIZE, i + 1))
            error = "frame pattern changed";
        pmm_free(frames[i]);
    }
    if (error) return error;
    if (pmm_free_pages() != baseline) return "free count after single frames";

    uint64_t run = pmm_alloc_contig(16);
    if (!run || run % PAGE_SIZE) return "could not allocate aligned 16-page run";
    if (baseline - pmm_free_pages() != 16) error = "contiguous allocation count";
    for (size_t i = 0; i < 16; i++) {
        void *page = phys_to_virt(run + i * PAGE_SIZE);
        if (!filled(page, PAGE_SIZE, 0)) error = "contiguous page was not zeroed";
        memset(page, (int)i + 1, PAGE_SIZE);
    }
    for (size_t i = 0; i < 16; i++)
        if (!filled(phys_to_virt(run + i * PAGE_SIZE), PAGE_SIZE, i + 1))
            error = "contiguous page pattern changed";
    pmm_free_contig(run, 16);
    if (pmm_free_pages() != baseline) return "free count after contiguous run";
    return error;
}

static const char *test_vmm(void) {
    const uint64_t va = 0xffffd00000000000UL;
    if (vmm_translate(va)) return "test address already mapped";
    uint64_t frame = pmm_alloc();
    if (!frame) return "frame allocation failed";
    if (!vmm_map(va, frame, VMM_WRITE | VMM_NX)) {
        pmm_free(frame);
        return "map failed";
    }
    const char *error = NULL;
    if (vmm_translate(va) != frame || vmm_translate(va + 73) != frame + 73) {
        error = "wrong translation";
    } else {
        *(volatile uint64_t *)va = 0x0123456789abcdefUL;
        if (*(volatile uint64_t *)phys_to_virt(frame) != 0x0123456789abcdefUL)
            error = "mapping and direct map disagree";
    }
    vmm_unmap(va);
    if (vmm_translate(va)) return "translation survived unmap";
    pmm_free(frame);
    return error;
}

static uint32_t next_random(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *state = x;
}

static const char *test_heap(void) {
    /* static: together these are ~24 KiB, more than a kernel thread stack */
    static struct { uint8_t *ptr; size_t size; } blocks[1000];
    static size_t order[ARRAY_SIZE(blocks)];
    size_t baseline = heap_used(), count = 0;
    uint32_t seed = 0x1234abcd;
    const char *error = NULL;
    while (count < ARRAY_SIZE(blocks)) {
        size_t i = count;
        blocks[i].size = 1 + next_random(&seed) % 4096;
        blocks[i].ptr = kmalloc(blocks[i].size);
        if (!blocks[i].ptr) { error = "kmalloc failed"; break; }
        order[count++] = i;
        if ((uintptr_t)blocks[i].ptr % 16) { error = "unaligned kmalloc"; break; }
        memset(blocks[i].ptr, (uint8_t)(i + 1), blocks[i].size);
    }

    /* Draw without replacement. Check each live block just before freeing it. */
    while (count) {
        size_t pick = next_random(&seed) % count;
        size_t i = order[pick];
        order[pick] = order[--count];
        if (!error && !filled(blocks[i].ptr, blocks[i].size, (uint8_t)(i + 1)))
            error = "kmalloc pattern changed";
        kfree(blocks[i].ptr);
    }
    if (error) return error;
    if (heap_used() != baseline) return "heap usage after shuffled frees";

    uint8_t *p = kmalloc(61);
    if (!p) return "could not allocate realloc source";
    memset(p, 0xa5, 61);
    uint8_t *grown = krealloc(p, 513);
    if (!grown) { kfree(p); return "krealloc failed"; }
    if ((uintptr_t)grown % 16 || !filled(grown, 61, 0xa5)) error = "krealloc alignment or contents";
    kfree(grown);
    if (error) return error;

    p = kzalloc(61);
    if (!p) return "kzalloc failed";
    if ((uintptr_t)p % 16 || !filled(p, 61, 0)) error = "kzalloc alignment or contents";
    kfree(p);
    if (heap_used() != baseline) return "heap usage after krealloc/kzalloc";
    return error;
}

static const char *test_printf(void) {
    char buf[64];
    snprintf(buf, sizeof(buf), "%d %u %x %08x", -123, 456u, 0xabcdu, 0x12u);
    if (strcmp(buf, "-123 456 abcd 00000012")) return "integer formatting";
    snprintf(buf, sizeof(buf), "%-5s|", "xy");
    if (strcmp(buf, "xy   |")) return "left justification";
    snprintf(buf, sizeof(buf), "%p", (void *)0x1234);
    if (strcmp(buf, "0x0000000000001234")) return "pointer formatting";
    snprintf(buf, sizeof(buf), "%lu %zu", UINT64_MAX, (size_t)4294967296UL);
    if (strcmp(buf, "18446744073709551615 4294967296")) return "long or size_t formatting";
    memset(buf, '!', sizeof(buf));
    int n = snprintf(buf, 4, "%s", "abcdef");
    if (n != 6 || memcmp(buf, "abc", 4) || buf[4] != '!') return "truncation";
    return NULL;
}

static const char *test_string(void) {
    char buf[] = "abcdef";
    memmove(buf + 1, buf, 5);
    if (memcmp(buf, "aabcde", 7)) return "overlapping move to the right";
    memmove(buf, buf + 1, 5);
    if (memcmp(buf, "abcdee", 7)) return "overlapping move to the left";
    if (strcmp("ab", "ab") || strcmp("a", "ab") >= 0 || strcmp("b", "a") <= 0)
        return "strcmp ordering";
    if (strncmp("abc", "abd", 2) || strncmp("abc", "abd", 3) >= 0)
        return "strncmp length or ordering";
    uint64_t v;
    if (!str_to_u64("12345", &v) || v != 12345) return "decimal parsing";
    if (!str_to_u64("0xAbCd", &v) || v != 0xabcd) return "hex parsing";
    if (str_to_u64("18446744073709551616", &v) || str_to_u64("0x10000000000000000", &v))
        return "overflow accepted";
    return NULL;
}

static const char *test_vfs(void) {
    static const char expected[] = "Prizma'ya hoş geldiniz! Welcome to Prizma!\n";
    struct vnode *bin = vfs_lookup("/Sistem/Programlar"), *motd = vfs_lookup("/Sistem/Ayarlar/motd");
    if (!bin || bin->type != PRIZMA_TYPE_DIR) return "missing /bin directory";
    if (!motd || motd->type != PRIZMA_TYPE_FILE || motd->size != sizeof(expected) - 1)
        return "missing or wrong size /etc/motd";
    if (vfs_lookup("/Sistem/Ayarlar//motd") != motd || vfs_lookup("/Sistem/Programlar/../Ayarlar/motd") != motd ||
        vfs_lookup("/Sistem/./Programlar///") != bin || vfs_lookup("/nope")) return "path resolution";

    char buf[sizeof(expected)];
    if (vfs_read(motd, 0, buf, sizeof(buf)) != sizeof(expected) - 1 ||
        memcmp(buf, expected, sizeof(expected) - 1)) return "motd contents";
    if (vfs_read(motd, motd->size - 4, buf, sizeof(buf)) != 4 ||
        memcmp(buf, expected + motd->size - 4, 4)) return "read across EOF";
    if (vfs_read(motd, motd->size, buf, 1) || vfs_read(motd, UINT64_MAX, buf, 1))
        return "read at or after EOF";
    struct prizma_dirent entry;
    if (vfs_readdir(bin, 0, &entry) || vfs_readdir(bin, UINT64_MAX, &entry) != -PRIZMA_ENOENT ||
        vfs_readdir(motd, 0, &entry) != -PRIZMA_ENOTDIR) return "directory enumeration";
    return NULL;
}

static const char *test_timer(void) {
    uint64_t start = timer_ticks();
    timer_sleep_ms(50);
    return timer_ticks() - start >= 4 ? NULL : "fewer than four ticks in 50 ms";
}

static volatile bool breakpoint_seen;

static void breakpoint_handler(struct interrupt_frame *frame) {
    breakpoint_seen = frame->vector == 3;
}

static const char *test_interrupts(void) {
    breakpoint_seen = false;
    interrupt_register(3, breakpoint_handler);
    __asm__ volatile("int3" ::: "memory");
    interrupt_register(3, NULL);
    return breakpoint_seen ? NULL : "breakpoint handler did not run";
}

bool selftest_run(void) {
    static const struct {
        const char *name;
        const char *(*run)(void);
    } tests[] = {
        { "pmm", test_pmm }, { "vmm", test_vmm }, { "heap", test_heap },
        { "printf", test_printf }, { "string", test_string }, { "timer", test_timer },
        { "interrupts", test_interrupts }, { "vfs", test_vfs },
    };
    size_t passed = 0;
    for (size_t i = 0; i < ARRAY_SIZE(tests); i++) {
        const char *error = tests[i].run();
        if (error) kprintf("  [FAIL] %s: %s\n", tests[i].name, error);
        else { kprintf("  [PASS] %s\n", tests[i].name); passed++; }
    }
    kprintf("%zu/%zu tests passed\n", passed, ARRAY_SIZE(tests));
    return passed == ARRAY_SIZE(tests);
}
