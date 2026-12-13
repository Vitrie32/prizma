#include <prizma/proc.h>
#include <prizma/cpu.h>
#include <prizma/lib.h>
#include <prizma/mm.h>

/* Every user pointer is checked page by page against the current page tables before the kernel
 * touches it, so a bad pointer becomes -EFAULT instead of a kernel page fault. */

bool user_range_ok(uint64_t addr, uint64_t len, bool write) {
    if (len == 0) return true;
    if (addr >= USER_TOP || len > USER_TOP - addr) return false;
    uint64_t space = read_cr3() & ~0xFFFUL;
    for (uint64_t page = ALIGN_DOWN(addr, PAGE_SIZE); page < addr + len; page += PAGE_SIZE) {
        uint64_t e = vmm_query(space, page);
        if (!e && process_fault_in(page)) e = vmm_query(space, page);
        if (!e || !(e & VMM_USER) || (write && !(e & VMM_WRITE))) return false;
    }
    return true;
}

int copy_from_user(void *dst, const void *user_src, uint64_t len) {
    if (!user_range_ok((uint64_t)user_src, len, false)) return -PRIZMA_EFAULT;
    memcpy(dst, user_src, len);
    return 0;
}

int copy_to_user(void *user_dst, const void *src, uint64_t len) {
    if (!user_range_ok((uint64_t)user_dst, len, true)) return -PRIZMA_EFAULT;
    memcpy(user_dst, src, len);
    return 0;
}

int64_t strncpy_from_user(char *dst, const char *user_src, uint64_t max) {
    uint64_t addr = (uint64_t)user_src;
    for (uint64_t i = 0; i < max; i++) {
        if ((i == 0 || ((addr + i) & (PAGE_SIZE - 1)) == 0) && !user_range_ok(addr + i, 1, false))
            return -PRIZMA_EFAULT;
        dst[i] = user_src[i];
        if (!dst[i]) return (int64_t)i;
    }
    return -PRIZMA_ENAMETOOLONG;
}
