/* PE32+ loader and process setup: maps the image, resolves imports against our own tables,
 * builds the TEB/PEB the C runtimes read, runs TLS callbacks and the entry point. */
#include "win.h"

#define STR2(x) #x
#define STR(x) STR2(x)
/* The kernel gives executable memory only to ELF segments (heap and stack are NX, there is no
 * mprotect), so the image lives in a fixed RWX window of winexe's own ELF at the usual PE
 * preferred base. winexe.ld places this section at PEWIN_BASE. */
#define PEWIN_SIZE (6UL * 1024 * 1024)
__asm__(".section .pewin,\"awx\",@nobits\n.skip " STR(6 * 1024 * 1024) "\n.section .pewin_top,\"aw\",@progbits\n.byte 0\n.previous");
#define pewin_base ((uint8_t *)PEWIN_BASE)   /* the window is 5 GB from the code: no PC-relative reference may reach it */

struct teb *g_teb;
uint8_t *g_image;
uint32_t g_image_size;
const char *g_exe_path;
int g_argc;
char **g_argv;
bool g_verbose;
char *g_cmdline;
WCHAR *g_cmdlinew;
char *g_image_path_win;

extern const struct winexport __winexports_start[], __winexports_end[];

/* ---- little-endian field access with bounds checks ---- */
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return rd16(p) | (uint32_t)rd16(p + 2) << 16; }
static uint64_t rd64(const uint8_t *p) { return rd32(p) | (uint64_t)rd32(p + 4) << 32; }

void win_fatal(const char *msg) {
    write(2, "winexe: ", 8);
    write(2, msg, strlen(msg));
    write(2, "\n", 1);
    exit(3);
}

/* ---- TEB / PEB ---- */
struct teb { uint8_t raw[0x2000]; };
#define TEB_U64(off) (*(uint64_t *)(g_teb->raw + (off)))

void set_last_error(DWORD e) { *(DWORD *)(g_teb->raw + 0x68) = e; }
DWORD get_last_error(void) { return *(DWORD *)(g_teb->raw + 0x68); }

static void put_ustr(uint8_t *at, const WCHAR *w) {
    size_t n = w ? wlen(w) : 0;
    *(uint16_t *)at = (uint16_t)(n * 2);
    *(uint16_t *)(at + 2) = (uint16_t)(n * 2 + 2);
    *(const WCHAR **)(at + 8) = w;
}

static void list_init(uint8_t *head) { *(uint64_t *)head = *(uint64_t *)(head + 8) = (uint64_t)head; }
static void list_add(uint8_t *head, uint8_t *entry) {
    *(uint64_t *)entry = (uint64_t)head;
    *(uint64_t *)(entry + 8) = *(uint64_t *)(head + 8);
    *(uint64_t *)(*(uint64_t *)(head + 8)) = (uint64_t)entry;
    *(uint64_t *)(head + 8) = (uint64_t)entry;
}

static uint64_t g_tls_array[8];

static void build_teb_peb(uint32_t entry_rva) {
    g_teb = calloc(1, sizeof(struct teb) + 16);
    uint8_t *peb = calloc(1, 0x800);
    uint8_t *params = calloc(1, 0x400);
    uint8_t *ldr = calloc(1, 0x80);
    uint8_t *ent = calloc(1, 0x100);
    if (!g_teb || !peb || !params || !ldr || !ent) win_fatal("bellek yetmedi");
    uint64_t top = 0x00007ffffffff000UL, low = top - 8UL * 1024 * 1024;
    TEB_U64(0x08) = top;                 /* NtTib.StackBase */
    TEB_U64(0x10) = low + 0x10000;       /* NtTib.StackLimit: a guard gap above the lowest page */
    TEB_U64(0x30) = (uint64_t)g_teb;     /* NtTib.Self */
    TEB_U64(0x40) = (uint64_t)getpid();  /* ClientId */
    TEB_U64(0x48) = (uint64_t)getpid();
    TEB_U64(0x58) = (uint64_t)g_tls_array;
    TEB_U64(0x60) = (uint64_t)peb;
    TEB_U64(0x1478) = low;               /* DeallocationStack */

    /* PEB */
    peb[2] = 0;                          /* BeingDebugged */
    *(uint64_t *)(peb + 0x10) = (uint64_t)g_image;
    *(uint64_t *)(peb + 0x18) = (uint64_t)ldr;
    *(uint64_t *)(peb + 0x20) = (uint64_t)params;
    *(uint64_t *)(peb + 0x30) = (uint64_t)calloc(1, 64);   /* ProcessHeap: an opaque heap object */
    *(uint32_t *)(peb + 0xB8) = 1;       /* NumberOfProcessors */
    *(uint32_t *)(peb + 0x118) = 10;     /* OSMajorVersion */
    *(uint32_t *)(peb + 0x11C) = 0;
    *(uint16_t *)(peb + 0x120) = 19045;  /* OSBuildNumber */
    *(uint32_t *)(peb + 0x124) = 2;      /* VER_PLATFORM_WIN32_NT */

    /* The loader list holds the program itself, which is what runtimes look for. */
    *(uint32_t *)ldr = 0x58;
    ldr[4] = 1;
    list_init(ldr + 0x10);
    list_init(ldr + 0x20);
    list_init(ldr + 0x30);
    *(uint64_t *)(ent + 0x30) = (uint64_t)g_image;
    *(uint64_t *)(ent + 0x38) = (uint64_t)g_image + entry_rva;
    *(uint32_t *)(ent + 0x40) = g_image_size;
    WCHAR *full = u8_to_w_dup(g_image_path_win);
    const char *base = strrchr(g_image_path_win, '\\');
    WCHAR *name = u8_to_w_dup(base ? base + 1 : g_image_path_win);
    put_ustr(ent + 0x48, full);
    put_ustr(ent + 0x58, name);
    list_add(ldr + 0x10, ent);
    list_add(ldr + 0x20, ent + 0x10);
    list_add(ldr + 0x30, ent + 0x20);

    /* RTL_USER_PROCESS_PARAMETERS */
    *(uint32_t *)(params) = 0x400;
    *(uint32_t *)(params + 4) = 0x400;
    *(uint64_t *)(params + 0x20) = (uint64_t)h_for_fd(0);
    *(uint64_t *)(params + 0x28) = (uint64_t)h_for_fd(1);
    *(uint64_t *)(params + 0x30) = (uint64_t)h_for_fd(2);
    char cwd[PRIZMA_PATH_MAX];
    win_getcwd(cwd, sizeof(cwd));
    put_ustr(params + 0x38, u8_to_w_dup(cwd));
    put_ustr(params + 0x60, full);
    put_ustr(params + 0x70, g_cmdlinew);

    if (set_gsbase((uint64_t)g_teb) < 0) win_fatal("GS taban adresi ayarlanamadı");
}

/* ---- imports ---- */
void *win_find_export(const char *name) {
    for (const struct winexport *e = __winexports_start; e < __winexports_end; e++)
        if (!strcmp(e->name, name)) return e->addr;
    return NULL;
}

/* Reached through a generated stub the first time a missing function is called. */
static void MS missing_import(const char *what) {
    char msg[160];
    snprintf(msg, sizeof(msg), "eksik fonksiyon %s", what);
    crt_flush_all();
    win_fatal(msg);
}

static uint8_t *g_stub_next, *g_stub_end;

static void *make_stub(const char *dll, const char *name) {
    char *what = malloc(strlen(dll) + strlen(name) + 2);
    if (!what) win_fatal("bellek yetmedi");
    snprintf(what, strlen(dll) + strlen(name) + 2, "%s!%s", dll, name);
    if (g_stub_next + 32 > g_stub_end) win_fatal("eksik fonksiyon saplamaları için yer kalmadı");
    uint8_t *s = g_stub_next;
    g_stub_next += 32;
    s[0] = 0x48; s[1] = 0xB9; *(uint64_t *)(s + 2) = (uint64_t)what;               /* mov rcx, what */
    s[10] = 0x48; s[11] = 0xB8; *(uint64_t *)(s + 12) = (uint64_t)missing_import;  /* mov rax, handler */
    s[20] = 0xFF; s[21] = 0xE0;                                                    /* jmp rax */
    return s;
}

static int g_missing;

static uint64_t resolve_import(const char *dll, const char *name, uint16_t ordinal, bool by_name) {
    void *addr = by_name ? win_find_export(name) : NULL;
    if (addr) return (uint64_t)addr;
    char ord[16];
    if (!by_name) { snprintf(ord, sizeof(ord), "#%u", ordinal); name = ord; }
    g_missing++;
    if (g_verbose) { write(2, "winexe: eksik: ", 15); write(2, dll, strlen(dll)); write(2, "!", 1); write(2, name, strlen(name)); write(2, "\n", 1); }
    return (uint64_t)make_stub(dll, name);
}

/* An RVA range check that cannot overflow. */
static bool in_image(uint32_t rva, uint64_t len) { return rva <= g_image_size && len <= g_image_size - rva; }

/* Returns a NUL-terminated string inside the image, or NULL if it runs off the end. */
static const char *image_str(uint32_t rva) {
    if (!in_image(rva, 1)) return NULL;
    for (uint32_t i = rva; i < g_image_size; i++) if (!g_image[i]) return (const char *)g_image + rva;
    return NULL;
}

static bool bind_thunks(const char *dll, uint32_t int_rva, uint32_t iat_rva) {
    for (uint32_t i = 0;; i++) {
        if (!in_image(int_rva + i * 8, 8) || !in_image(iat_rva + i * 8, 8)) return false;
        uint64_t t = rd64(g_image + int_rva + i * 8);
        if (!t) return true;
        uint64_t addr;
        if (t >> 63) addr = resolve_import(dll, NULL, (uint16_t)t, false);
        else {
            if (t > 0xFFFFFFFFu || !in_image((uint32_t)t, 2)) return false;
            const char *name = image_str((uint32_t)t + 2);
            if (!name) return false;
            addr = resolve_import(dll, name, 0, true);
        }
        *(uint64_t *)(g_image + iat_rva + i * 8) = addr;
    }
}

static bool resolve_imports(uint32_t rva, uint32_t size, uint32_t delay_rva) {
    for (uint32_t d = rva; size && in_image(d, 20); d += 20) {
        const uint8_t *desc = g_image + d;
        if (!rd32(desc + 12)) break;
        const char *dll = image_str(rd32(desc + 12));
        uint32_t first = rd32(desc), iat = rd32(desc + 16);
        if (!dll || !iat || !bind_thunks(dll, first ? first : iat, iat)) return false;
    }
    /* Delay-load descriptors are bound at once: there is no delay-load helper to call later. */
    for (uint32_t d = delay_rva; delay_rva && in_image(d, 32); d += 32) {
        const uint8_t *desc = g_image + d;
        if (!rd32(desc + 4)) break;
        if (!(rd32(desc) & 1)) return false;      /* only RVA-based descriptors */
        const char *dll = image_str(rd32(desc + 4));
        if (!dll || !bind_thunks(dll, rd32(desc + 16), rd32(desc + 12))) return false;
    }
    return true;
}

static bool apply_relocs(uint32_t rva, uint32_t size, uint64_t delta) {
    uint32_t off = 0;
    while (off + 8 <= size) {
        if (!in_image(rva + off, 8)) return false;
        uint32_t page = rd32(g_image + rva + off), blk = rd32(g_image + rva + off + 4);
        if (blk < 8 || blk > size - off || !in_image(rva + off, blk)) return false;
        for (uint32_t i = 8; i + 2 <= blk; i += 2) {
            uint16_t e = rd16(g_image + rva + off + i);
            uint32_t at = page + (e & 0xFFF);
            switch (e >> 12) {
            case 0: break;
            case 10:
                if (!in_image(at, 8)) return false;
                *(uint64_t *)(g_image + at) += delta;
                break;
            case 3:
                if (!in_image(at, 4)) return false;
                *(uint32_t *)(g_image + at) += (uint32_t)delta;
                break;
            case 1: case 2:
                if (!in_image(at, 2)) return false;
                *(uint16_t *)(g_image + at) += (uint16_t)((e >> 12) == 1 ? delta >> 16 : delta);
                break;
            default: return false;
            }
        }
        off += blk;
    }
    return true;
}

static bool g_tls_set;

/* Static TLS: a per-thread block holding the initialized template; slot 0 of the TLS array. */
static bool setup_tls(uint32_t rva, uint32_t size) {
    if (size < 40) return true;
    if (!in_image(rva, 40)) return false;
    const uint8_t *d = g_image + rva;
    uint64_t start = rd64(d), end = rd64(d + 8), index = rd64(d + 16);
    uint32_t zero = rd32(d + 32);
    uint64_t lo = (uint64_t)g_image, hi = lo + g_image_size;
    if (start < lo || end < start || end > hi || index < lo || index + 4 > hi) return false;
    uint64_t total = end - start + zero;
    if (total > 16UL * 1024 * 1024) return false;
    uint8_t *block = calloc(1, total + 64);
    if (!block) return false;
    block = (uint8_t *)(((uintptr_t)block + 63) & ~63UL);
    memcpy(block, (void *)start, end - start);
    g_tls_array[0] = (uint64_t)block;
    *(uint32_t *)index = 0;
    g_tls_set = true;
    return true;
}

static void run_tls_callbacks(uint32_t rva, uint32_t size) {
    if (!g_tls_set || size < 40) return;
    uint64_t cbs = rd64(g_image + rva + 24);
    uint64_t lo = (uint64_t)g_image, hi = lo + g_image_size;
    if (cbs < lo || cbs + 8 > hi) return;
    for (uint64_t *p = (uint64_t *)cbs; (uint64_t)(p + 1) <= hi && *p; p++) {
        if (*p < lo || *p >= hi) break;
        ((void(MS *)(void *, DWORD, void *))*p)(g_image, 1, NULL);   /* DLL_PROCESS_ATTACH */
    }
}

/* Reads the whole file; returns NULL and sets *err to a Turkish message. */
static uint8_t *read_file(const char *path, size_t *size, const char **err) {
    int fd = open(path);
    if (fd < 0) {
        static char msg[PRIZMA_PATH_MAX + 80];
        snprintf(msg, sizeof(msg), "%s açılamadı: %s", path, strerror_tr(fd));
        *err = msg;
        return NULL;
    }
    int64_t n = seek(fd, 0, PRIZMA_SEEK_END);
    if (n < 64 || n > 64 * 1024 * 1024) { close(fd); *err = "geçerli bir Windows programı değil"; return NULL; }
    seek(fd, 0, PRIZMA_SEEK_SET);
    uint8_t *buf = malloc((size_t)n);
    if (!buf) { close(fd); *err = "bellek yetmedi"; return NULL; }
    size_t got = 0;
    while (got < (size_t)n) {
        int64_t r = read(fd, buf + got, (size_t)n - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    if (got != (size_t)n) { free(buf); *err = "dosya okunamadı"; return NULL; }
    *size = got;
    return buf;
}

/* Validates the headers, maps the image into the window and applies relocations and imports.
 * Returns the entry point RVA, or 0 after printing why the program cannot run. */
static uint32_t load_image(const char *path, uint32_t *tls_rva, uint32_t *tls_size) {
    const char *err = NULL;
    size_t size;
    uint8_t *f = read_file(path, &size, &err);
    if (!f) win_fatal(err);
    if (rd16(f) != 0x5A4D) win_fatal("geçerli bir Windows programı değil (MZ başlığı yok)");
    uint32_t pe = rd32(f + 0x3C);
    if (pe > size || size - pe < 24 || rd32(f + pe) != 0x4550) win_fatal("geçerli bir Windows programı değil (PE başlığı yok)");
    const uint8_t *fh = f + pe + 4;
    uint16_t machine = rd16(fh), nsec = rd16(fh + 2), optsize = rd16(fh + 16), chars = rd16(fh + 18);
    if (machine == 0x14c) win_fatal("bu 32 bit (x86) bir Windows programı; yalnızca 64 bit programlar çalışır");
    if (machine == 0xAA64 || machine == 0x1C4 || machine == 0x1C0) win_fatal("bu bir ARM programı; yalnızca x86-64 programlar çalışır");
    if (machine != 0x8664) win_fatal("desteklenmeyen işlemci türü");
    if (chars & 0x2000) win_fatal("bu bir DLL, doğrudan çalıştırılamaz");
    if (!(chars & 0x0002)) win_fatal("çalıştırılabilir bir program değil");
    size_t opt_at = pe + 24;
    if (optsize < 0x70 || opt_at > size || size - opt_at < optsize) win_fatal("PE başlığı bozuk");
    const uint8_t *oh = f + opt_at;
    if (rd16(oh) == 0x10B) win_fatal("bu 32 bit (PE32) bir Windows programı; yalnızca 64 bit programlar çalışır");
    if (rd16(oh) != 0x20B) win_fatal("PE isteğe bağlı başlığı tanınmadı");
    uint32_t entry = rd32(oh + 16), image_size = rd32(oh + 56), hdr_size = rd32(oh + 60);
    uint64_t pref = rd64(oh + 24);
    uint32_t nrva = rd32(oh + 108);
    if (nrva > 16 || optsize < 0x70 + nrva * 8) win_fatal("PE veri dizinleri bozuk");
    uint32_t dir_rva[16] = {0}, dir_size[16] = {0};
    for (uint32_t i = 0; i < nrva; i++) { dir_rva[i] = rd32(oh + 0x70 + i * 8); dir_size[i] = rd32(oh + 0x74 + i * 8); }
    if (dir_rva[14]) win_fatal("bu bir .NET programı (CLR); .NET desteklenmiyor");
    if (nsec == 0 || nsec > 96) win_fatal("PE bölüm tablosu bozuk");
    size_t sec_at = opt_at + optsize;
    if (sec_at > size || size - sec_at < (size_t)nsec * 40) win_fatal("PE bölüm tablosu dosyadan taşıyor");

    uint32_t reserve = 64 * 1024;   /* room behind the image for missing-import stubs */
    if (image_size < 0x1000 || hdr_size > image_size || hdr_size > size) win_fatal("PE boyut bilgileri bozuk");
    uint64_t window = PEWIN_SIZE;
    if (image_size > window - reserve) win_fatal("program belleğe sığmıyor (görüntü çok büyük)");

    g_image = pewin_base;
    g_image_size = ALIGN_UP(image_size, PAGE);
    memcpy(g_image, f, hdr_size);
    for (uint16_t i = 0; i < nsec; i++) {
        const uint8_t *s = f + sec_at + i * 40;
        uint32_t vsize = rd32(s + 8), va = rd32(s + 12), rawsz = rd32(s + 16), rawoff = rd32(s + 20);
        uint32_t copy = rawsz;
        if (vsize && vsize < copy) copy = vsize;
        if (!copy) continue;
        if (va > image_size || copy > image_size - va || rawoff > size || copy > size - rawoff)
            win_fatal("PE bölümü dosyanın ya da görüntünün dışına taşıyor");
        memcpy(g_image + va, f + rawoff, copy);
    }
    free(f);
    if (entry >= image_size) win_fatal("giriş noktası görüntünün dışında");

    if (pref != (uint64_t)g_image) {
        if (!dir_rva[5] || !dir_size[5]) win_fatal("program sabit adreste ve yeniden konumlandırma bilgisi yok");
        if (!apply_relocs(dir_rva[5], dir_size[5], (uint64_t)g_image - pref)) win_fatal("yeniden konumlandırma tablosu bozuk");
    }
    g_stub_next = g_image + g_image_size;
    g_stub_end = pewin_base + PEWIN_SIZE;
    if (!resolve_imports(dir_rva[1], dir_size[1], dir_rva[13])) win_fatal("içe aktarma tablosu bozuk");
    if (dir_rva[3] && in_image(dir_rva[3], dir_size[3])) { g_exception_dir = g_image + dir_rva[3]; g_exception_dir_size = dir_size[3]; }
    *tls_rva = dir_rva[9];
    *tls_size = dir_size[9];
    if (dir_rva[9] && !setup_tls(dir_rva[9], dir_size[9])) win_fatal("TLS tablosu bozuk");
    return entry;
}

/* ---- command line ---- */
static char *quote_arg(const char *a) {
    size_t n = strlen(a), cap = n * 2 + 3;
    char *out = malloc(cap), *o = out;
    bool quote = !n || strpbrk(a, " \t\"");
    if (quote) *o++ = '"';
    for (const char *p = a; *p; p++) {
        size_t bs = 0;
        while (*p == '\\') { bs++; p++; }
        if (!*p) { for (size_t i = 0; i < bs * (quote ? 2 : 1); i++) *o++ = '\\'; break; }
        if (*p == '"') { for (size_t i = 0; i < bs * 2 + 1; i++) *o++ = '\\'; *o++ = '"'; }
        else { for (size_t i = 0; i < bs; i++) *o++ = '\\'; *o++ = *p; }
    }
    if (quote) *o++ = '"';
    *o = 0;
    return out;
}

static void build_cmdline(void) {
    size_t cap = 1;
    char *parts[64];
    for (int i = 0; i < g_argc && i < 64; i++) { parts[i] = quote_arg(g_argv[i]); cap += strlen(parts[i]) + 1; }
    g_cmdline = malloc(cap);
    g_cmdline[0] = 0;
    for (int i = 0; i < g_argc && i < 64; i++) {
        if (i) strcat_n(g_cmdline, " ", cap);
        strcat_n(g_cmdline, parts[i], cap);
        free(parts[i]);
    }
    g_cmdlinew = u8_to_w_dup(g_cmdline);
}

int main(int argc, char **argv) {
    int a = 1;
    if (a < argc && !strcmp(argv[a], "-v")) { g_verbose = true; a++; }
    if (a >= argc) {
        static const char usage[] = "kullanım: winexe [-v] program.exe [argümanlar]\nWindows x64 konsol programlarını çalıştırır; -v eksik fonksiyonları listeler.\n";
        write(1, usage, sizeof(usage) - 1);
        return 1;
    }
    char abs[PRIZMA_PATH_MAX];
    const char *path = argv[a];
    /* The kernel starts us with its own canonical path, "/Sistem/Programlar/x.exe": turn a leading
     * volume name back into the "Sistem:/Programlar/x.exe" form that every system call accepts. */
    if (path[0] == '/') {
        const char *slash = strchr(path + 1, '/');
        size_t vlen = slash ? (size_t)(slash - path - 1) : strlen(path + 1);
        char probe[PRIZMA_NAME_MAX + 4];
        struct prizma_stat st;
        if (vlen && vlen < PRIZMA_NAME_MAX) {
            snprintf(probe, sizeof(probe), "%.*s:/", (int)vlen, path + 1);
            if (stat(probe, &st) == 0) {
                snprintf(abs, sizeof(abs), "%.*s:%s", (int)vlen, path + 1, slash ? slash : "/");
                path = abs;
            }
        }
    }
    if (!strchr(path, ':') && path[0] != '/') {      /* relative to the working directory */
        int64_t n = getcwd(abs, sizeof(abs));
        if (n > 0) {
            size_t l = strlen(abs);
            snprintf(abs + l, sizeof(abs) - l, "%s%s", abs[l - 1] == '/' ? "" : "/", path);
            path = abs;
        }
    }
    g_exe_path = strdup_n(path);
    char win[PRIZMA_PATH_MAX];
    path_prizma_to_win(g_exe_path, win, sizeof(win));
    g_image_path_win = strdup_n(win);

    g_argc = argc - a;
    g_argv = calloc((size_t)g_argc + 1, sizeof(char *));
    g_argv[0] = g_image_path_win;
    for (int i = 1; i < g_argc; i++) g_argv[i] = argv[a + i];
    build_cmdline();
    env_init();

    uint32_t tls_rva, tls_size;
    uint32_t entry = load_image(g_exe_path, &tls_rva, &tls_size);
    if (g_missing && g_verbose) {
        char msg[64];
        int n = snprintf(msg, sizeof(msg), "winexe: %d eksik fonksiyon\n", g_missing);
        write(2, msg, (size_t)n);
    }
    build_teb_peb(entry);
    run_tls_callbacks(tls_rva, tls_size);
    int code = ((int(MS *)(void *))(g_image + entry))((void *)(uintptr_t)rd64((const uint8_t *)g_teb + 0x60));
    win_exit(code);
}
