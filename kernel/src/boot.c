#include <prizma/boot.h>
#include <prizma/log.h>

/* Limine protocol requests. They live in their own section so the bootloader finds them. */
__attribute__((used, section(".limine_requests")))
static volatile LIMINE_BASE_REVISION(3);

__attribute__((used, section(".limine_requests")))
static volatile struct limine_framebuffer_request fb_req = { .id = LIMINE_FRAMEBUFFER_REQUEST, .revision = 0 };

__attribute__((used, section(".limine_requests")))
static volatile struct limine_memmap_request memmap_req = { .id = LIMINE_MEMMAP_REQUEST, .revision = 0 };

__attribute__((used, section(".limine_requests")))
static volatile struct limine_hhdm_request hhdm_req = { .id = LIMINE_HHDM_REQUEST, .revision = 0 };

__attribute__((used, section(".limine_requests")))
static volatile struct limine_executable_address_request kaddr_req = { .id = LIMINE_EXECUTABLE_ADDRESS_REQUEST, .revision = 0 };

__attribute__((used, section(".limine_requests")))
static volatile struct limine_executable_cmdline_request cmdline_req = { .id = LIMINE_EXECUTABLE_CMDLINE_REQUEST, .revision = 0 };

__attribute__((used, section(".limine_requests")))
static volatile struct limine_rsdp_request rsdp_req = { .id = LIMINE_RSDP_REQUEST, .revision = 0 };

__attribute__((used, section(".limine_requests")))
static volatile struct limine_module_request module_req = { .id = LIMINE_MODULE_REQUEST, .revision = 0 };

__attribute__((used, section(".limine_requests_start")))
static volatile LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests_end")))
static volatile LIMINE_REQUESTS_END_MARKER;

uint64_t hhdm_offset;

void boot_check(void);
void boot_check(void) {
    if (!LIMINE_BASE_REVISION_SUPPORTED) panic("bootloader does not support Limine base revision 3");
    if (!hhdm_req.response || !memmap_req.response || !kaddr_req.response)
        panic("missing required Limine responses");
    hhdm_offset = hhdm_req.response->offset;
}

struct limine_memmap_response *boot_memmap(void) { return memmap_req.response; }

struct limine_framebuffer *boot_framebuffer(void) {
    if (!fb_req.response || fb_req.response->framebuffer_count == 0) return NULL;
    return fb_req.response->framebuffers[0];
}

struct limine_executable_address_response *boot_kernel_address(void) { return kaddr_req.response; }

const char *boot_cmdline(void) {
    return cmdline_req.response && cmdline_req.response->cmdline ? cmdline_req.response->cmdline : "";
}

void *boot_rsdp(void) { return rsdp_req.response ? phys_to_virt(rsdp_req.response->address) : NULL; }

struct limine_file *boot_module(const char *suffix) {
    if (!module_req.response) return NULL;
    size_t sl = 0;
    while (suffix[sl]) sl++;
    for (uint64_t i = 0; i < module_req.response->module_count; i++) {
        struct limine_file *f = module_req.response->modules[i];
        const char *p = f->path;
        size_t pl = 0;
        while (p[pl]) pl++;
        if (pl >= sl) {
            size_t j = 0;
            while (j < sl && p[pl - sl + j] == suffix[j]) j++;
            if (j == sl) return f;
        }
    }
    return NULL;
}
