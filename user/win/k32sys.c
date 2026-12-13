/* kernel32: process, memory, time, environment, code pages, TLS, synchronization, modules. */
#include "win.h"

/* ---- process and errors ---- */
static DWORD g_error_mode;

WIN(void, ExitProcess, (UINT code)) { win_exit((int)code); }
WIN(void *, GetCurrentProcess, (void)) { return (void *)(intptr_t)-1; }
WIN(void *, GetCurrentThread, (void)) { return (void *)(intptr_t)-2; }
WIN(DWORD, GetCurrentProcessId, (void)) { return (DWORD)getpid(); }
WIN(DWORD, GetCurrentThreadId, (void)) { return (DWORD)getpid(); }
WIN(DWORD, GetProcessId, (HANDLE h)) { struct hobj *o = h_get(h); return o && o->kind == H_PROC ? (DWORD)o->pid : (DWORD)getpid(); }
WIN(DWORD, GetLastError, (void)) { return get_last_error(); }
WIN(void, SetLastError, (DWORD e)) { set_last_error(e); }
WIN(void, SetLastErrorEx, (DWORD e, DWORD t)) { (void)t; set_last_error(e); }
WIN(UINT, SetErrorMode, (UINT m)) { UINT old = g_error_mode; g_error_mode = m; return old; }
WIN(UINT, GetErrorMode, (void)) { return g_error_mode; }
WIN(BOOL, SetThreadErrorMode, (DWORD m, DWORD *old)) { if (old) *old = 0; (void)m; return TRUE; }
WIN(BOOL, IsDebuggerPresent, (void)) { return FALSE; }
WIN(BOOL, CheckRemoteDebuggerPresent, (HANDLE h, BOOL *out)) { (void)h; *out = FALSE; return TRUE; }
WIN(void, OutputDebugStringA, (const char *s)) { (void)s; }
WIN(void, OutputDebugStringW, (const WCHAR *s)) { (void)s; }
WIN(void, DebugBreak, (void)) { win_fatal("DebugBreak çağrıldı"); }
WIN(BOOL, IsWow64Process, (HANDLE h, BOOL *out)) { (void)h; *out = FALSE; return TRUE; }
WIN(BOOL, SetPriorityClass, (HANDLE h, DWORD c)) { (void)h; (void)c; return TRUE; }
WIN(BOOL, SetThreadPriority, (HANDLE h, int p)) { (void)h; (void)p; return TRUE; }
WIN(int, GetThreadPriority, (HANDLE h)) { (void)h; return 0; }
WIN(DWORD, GetCurrentProcessorNumber, (void)) { return 0; }
WIN(BOOL, GetProcessAffinityMask, (HANDLE h, ULONG_PTR *p, ULONG_PTR *s)) { (void)h; *p = *s = 1; return TRUE; }
WIN(ULONG_PTR, SetThreadAffinityMask, (HANDLE h, ULONG_PTR m)) { (void)h; (void)m; return 1; }
WIN(BOOL, SetProcessAffinityMask, (HANDLE h, ULONG_PTR m)) { (void)h; (void)m; return TRUE; }
WIN(void *, EncodePointer, (void *p)) { return p; }
WIN(void *, DecodePointer, (void *p)) { return p; }
WIN(void *, EncodeSystemPointer, (void *p)) { return p; }
WIN(void *, DecodeSystemPointer, (void *p)) { return p; }
WIN(BOOL, AreFileApisANSI, (void)) { return TRUE; }
WIN(void, SetFileApisToANSI, (void)) {}
WIN(void *, AddVectoredExceptionHandler, (ULONG_PTR first, void *h)) { (void)first; return h; }
WIN(DWORD, RemoveVectoredExceptionHandler, (void *h)) { (void)h; return 1; }
WIN(BOOL, FlushInstructionCache, (HANDLE h, void *a, ULONG_PTR n)) { (void)h; (void)a; (void)n; return TRUE; }
WIN(BOOL, IsBadReadPtr, (const void *p, ULONG_PTR n)) { (void)p; (void)n; return FALSE; }
WIN(BOOL, IsBadWritePtr, (void *p, ULONG_PTR n)) { (void)p; (void)n; return FALSE; }
WIN(int, MulDiv, (int a, int b, int c)) { return c ? (int)(((int64_t)a * b + (c / 2)) / c) : -1; }

/* Programs get a clean failure: there is no second thread of control to give them. */
WIN(HANDLE, CreateThread, (void *sa, ULONG_PTR stack, void *fn, void *arg, DWORD flags, DWORD *id)) {
    (void)sa; (void)stack; (void)fn; (void)arg; (void)flags;
    if (id) *id = 0;
    set_last_error(ERROR_NOT_SUPPORTED);
    return NULL;
}
WIN(void, ExitThread, (DWORD code)) { win_exit((int)code); }
WIN(DWORD, SuspendThread, (HANDLE h)) { (void)h; set_last_error(ERROR_NOT_SUPPORTED); return 0xFFFFFFFFu; }
WIN_ALIAS("ResumeThread", SuspendThread);
WIN(BOOL, GetThreadContext, (HANDLE h, void *ctx)) { (void)h; (void)ctx; set_last_error(ERROR_NOT_SUPPORTED); return FALSE; }
WIN_ALIAS("SetThreadContext", GetThreadContext);
WIN(BOOL, TerminateThread, (HANDLE h, DWORD code)) { (void)h; (void)code; set_last_error(ERROR_NOT_SUPPORTED); return FALSE; }
WIN(BOOL, GetExitCodeThread, (HANDLE h, DWORD *code)) { (void)h; *code = 259; return TRUE; }
WIN(HANDLE, OpenProcess, (DWORD access, BOOL inherit, DWORD pid)) { (void)access; (void)inherit; (void)pid; set_last_error(ERROR_ACCESS_DENIED); return NULL; }

/* ---- exceptions: the minimal pieces; seh.c does the real work ---- */
void *g_unhandled_filter;
WIN(void *, SetUnhandledExceptionFilter, (void *f)) { void *old = g_unhandled_filter; g_unhandled_filter = f; return old; }
WIN(LONG, UnhandledExceptionFilter, (void *info)) {
    (void)info;
    crt_flush_all();
    write(2, "winexe: işlenmeyen istisna\n", 28);
    return 1;     /* EXCEPTION_EXECUTE_HANDLER */
}

/* ---- heaps ---- */
#define HEAP_ZERO_MEMORY 8
static void *heap_alloc(size_t n, bool zero) {
    void *p = malloc(n ? n : 1);
    if (p && zero) memset(p, 0, n);
    if (!p) set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    return p;
}

WIN(HANDLE, HeapCreate, (DWORD opts, ULONG_PTR init, ULONG_PTR max)) { (void)opts; (void)init; (void)max; return calloc(1, 64); }
WIN(BOOL, HeapDestroy, (HANDLE h)) { free(h); return TRUE; }
WIN(void *, GetProcessHeap, (void)) { return *(void **)(*(uint8_t **)((uint8_t *)g_teb + 0x60) + 0x30); }
WIN(void *, HeapAlloc, (HANDLE h, DWORD flags, ULONG_PTR n)) { (void)h; return heap_alloc(n, flags & HEAP_ZERO_MEMORY); }
WIN(BOOL, HeapFree, (HANDLE h, DWORD flags, void *p)) { (void)h; (void)flags; free(p); return TRUE; }
WIN(void *, HeapReAlloc, (HANDLE h, DWORD flags, void *p, ULONG_PTR n)) {
    (void)h;
    size_t old = p ? malloc_usable_size(p) : 0;
    void *q = realloc(p, n ? n : 1);
    if (!q) { set_last_error(ERROR_NOT_ENOUGH_MEMORY); return NULL; }
    if ((flags & HEAP_ZERO_MEMORY) && n > old) memset((char *)q + old, 0, n - old);
    return q;
}
WIN(ULONG_PTR, HeapSize, (HANDLE h, DWORD flags, const void *p)) { (void)h; (void)flags; return p ? malloc_usable_size((void *)p) : (ULONG_PTR)-1; }
WIN(BOOL, HeapValidate, (HANDLE h, DWORD flags, const void *p)) { (void)h; (void)flags; (void)p; return TRUE; }
WIN(BOOL, HeapSetInformation, (HANDLE h, int c, void *i, ULONG_PTR n)) { (void)h; (void)c; (void)i; (void)n; return TRUE; }
WIN(BOOL, HeapQueryInformation, (HANDLE h, int c, void *i, ULONG_PTR n, ULONG_PTR *r)) { (void)h; (void)c; (void)i; (void)n; if (r) *r = 0; return TRUE; }
WIN(ULONG_PTR, HeapCompact, (HANDLE h, DWORD f)) { (void)h; (void)f; return 0; }
WIN(BOOL, HeapLock, (HANDLE h)) { (void)h; return TRUE; }
WIN(BOOL, HeapUnlock, (HANDLE h)) { (void)h; return TRUE; }

/* Local and Global memory are the same thing as heap memory here; a "handle" is the pointer. */
WIN(void *, LocalAlloc, (UINT flags, ULONG_PTR n)) { return heap_alloc(n, flags & 0x40); }
WIN(void *, LocalFree, (void *p)) { free(p); return NULL; }
WIN(void *, LocalReAlloc, (void *p, ULONG_PTR n, UINT flags)) { return w_HeapReAlloc(NULL, (flags & 0x40) ? HEAP_ZERO_MEMORY : 0, p, n); }
WIN(ULONG_PTR, LocalSize, (void *p)) { return malloc_usable_size(p); }
WIN(void *, LocalLock, (void *p)) { return p; }
WIN(BOOL, LocalUnlock, (void *p)) { (void)p; return FALSE; }
WIN(void *, GlobalAlloc, (UINT flags, ULONG_PTR n)) { return heap_alloc(n, flags & 0x40); }
WIN(void *, GlobalFree, (void *p)) { free(p); return NULL; }
WIN(void *, GlobalReAlloc, (void *p, ULONG_PTR n, UINT flags)) { return w_HeapReAlloc(NULL, (flags & 0x40) ? HEAP_ZERO_MEMORY : 0, p, n); }
WIN(ULONG_PTR, GlobalSize, (void *p)) { return malloc_usable_size(p); }
WIN(void *, GlobalLock, (void *p)) { return p; }
WIN(BOOL, GlobalUnlock, (void *p)) { (void)p; return FALSE; }

WIN(BOOL, GlobalMemoryStatusEx, (uint64_t *m)) {
    struct prizma_sysinfo si;
    sysinfo(&si);
    uint32_t used = si.mem_total ? (uint32_t)(100 - si.mem_free * 100 / si.mem_total) : 0;
    memset(m + 1, 0, 56);
    ((uint32_t *)m)[0] = 64;
    ((uint32_t *)m)[1] = used;
    m[1] = si.mem_total;
    m[2] = si.mem_free;
    m[3] = si.mem_total;
    m[4] = si.mem_free;
    m[5] = 0x7FFFFFFE0000ULL;
    m[6] = 0x7FFFFFFE0000ULL;
    return TRUE;
}

/* ---- virtual memory: page-aligned blocks on top of malloc. Nothing here can be executable. ---- */
#define MEM_COMMIT 0x1000
#define MEM_RESERVE 0x2000
#define MEM_DECOMMIT 0x4000
#define MEM_RELEASE 0x8000
struct vblock { uintptr_t base, size; void *raw; };
#define MAX_VBLOCKS 256
static struct vblock g_vblocks[MAX_VBLOCKS];

static struct vblock *vblock_of(uintptr_t a) {
    for (int i = 0; i < MAX_VBLOCKS; i++)
        if (g_vblocks[i].raw && a >= g_vblocks[i].base && a < g_vblocks[i].base + g_vblocks[i].size) return &g_vblocks[i];
    return NULL;
}

WIN(void *, VirtualAlloc, (void *addr, ULONG_PTR size, DWORD type, DWORD prot)) {
    if (addr) {                                      /* committing inside an earlier reservation */
        if (!vblock_of((uintptr_t)addr) || !(type & MEM_COMMIT)) { set_last_error(ERROR_INVALID_PARAMETER); return NULL; }
        return addr;
    }
    if (prot & 0xF0) { set_last_error(ERROR_NOT_SUPPORTED); return NULL; }   /* PAGE_EXECUTE_*: no executable heap on Prizma */
    if (!size || size > 256UL * 1024 * 1024) { set_last_error(size ? ERROR_NOT_ENOUGH_MEMORY : ERROR_INVALID_PARAMETER); return NULL; }
    struct vblock *b = NULL;
    for (int i = 0; i < MAX_VBLOCKS && !b; i++) if (!g_vblocks[i].raw) b = &g_vblocks[i];
    if (!b) { set_last_error(ERROR_NOT_ENOUGH_MEMORY); return NULL; }
    size = ALIGN_UP(size, PAGE);
    void *raw = calloc(1, size + PAGE);
    if (!raw) { set_last_error(ERROR_NOT_ENOUGH_MEMORY); return NULL; }
    *b = (struct vblock){ ALIGN_UP((uintptr_t)raw, PAGE), size, raw };
    return (void *)b->base;
}

WIN(BOOL, VirtualFree, (void *addr, ULONG_PTR size, DWORD type)) {
    struct vblock *b = vblock_of((uintptr_t)addr);
    if (!b) { set_last_error(ERROR_INVALID_PARAMETER); return FALSE; }
    if (type & MEM_RELEASE) {
        if ((uintptr_t)addr != b->base) { set_last_error(ERROR_INVALID_PARAMETER); return FALSE; }
        free(b->raw);
        b->raw = NULL;
    } else if (type & MEM_DECOMMIT) {
        uintptr_t end = size ? (uintptr_t)addr + size : b->base + b->size;
        if (end > b->base + b->size) end = b->base + b->size;
        memset(addr, 0, end - (uintptr_t)addr);
    }
    return TRUE;
}

WIN(BOOL, VirtualProtect, (void *addr, ULONG_PTR size, DWORD prot, DWORD *old)) { (void)addr; (void)size; (void)prot; if (old) *old = 4; return TRUE; }
WIN(BOOL, VirtualLock, (void *addr, ULONG_PTR size)) { (void)addr; (void)size; return TRUE; }
WIN(BOOL, VirtualUnlock, (void *addr, ULONG_PTR size)) { (void)addr; (void)size; return TRUE; }

/* MEMORY_BASIC_INFORMATION: the image reports as one executable block, everything else as
 * committed read/write pages. */
WIN(ULONG_PTR, VirtualQuery, (const void *addr, uint64_t *mbi, ULONG_PTR len)) {
    if (len < 48) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    uintptr_t a = (uintptr_t)addr & ~(PAGE - 1);
    uintptr_t base = a, alloc = a, size = PAGE;
    DWORD prot = 4, type = 0x20000;
    if (a >= (uintptr_t)g_image && a < (uintptr_t)g_image + g_image_size) {
        base = (uintptr_t)g_image;
        alloc = base;
        size = g_image_size;
        prot = 0x40;
        type = 0x1000000;
    } else {
        struct vblock *b = vblock_of(a);
        if (b) { base = alloc = b->base; size = b->size; }
    }
    memset(mbi, 0, 48);
    mbi[0] = base;
    mbi[1] = alloc;
    ((DWORD *)mbi)[4] = prot;
    mbi[3] = size;
    ((DWORD *)mbi)[8] = MEM_COMMIT;
    ((DWORD *)mbi)[9] = prot;
    ((DWORD *)mbi)[10] = type;
    return 48;
}

/* ---- time ---- */
static int64_t days_from_civil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

uint64_t filetime_now(void) {
    struct prizma_time t;
    wall_time(&t);
    int64_t days = days_from_civil(t.year, t.month, t.day);
    int64_t secs = days * 86400 + t.hour * 3600 + t.minute * 60 + t.second;
    uint64_t ms = (uint64_t)uptime() % 1000;
    return ((uint64_t)(secs + 11644473600LL)) * 10000000ULL + ms * 10000ULL;
}

static void filetime_to_systemtime(uint64_t ft, uint16_t *st) {
    uint64_t ms = ft / 10000 % 1000, secs = ft / 10000000;
    int64_t days = (int64_t)(secs / 86400) - 134774;   /* days since 1970 */
    uint32_t rem = (uint32_t)(secs % 86400);
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    unsigned d = doy - (153 * mp + 2) / 5 + 1;
    unsigned m = mp < 10 ? mp + 3 : mp - 9;
    st[0] = (uint16_t)(y + (m <= 2));
    st[1] = (uint16_t)m;
    st[2] = (uint16_t)((days + 4) % 7 < 0 ? (days + 4) % 7 + 7 : (days + 4) % 7);
    st[3] = (uint16_t)d;
    st[4] = (uint16_t)(rem / 3600);
    st[5] = (uint16_t)(rem % 3600 / 60);
    st[6] = (uint16_t)(rem % 60);
    st[7] = (uint16_t)ms;
}

WIN(void, GetSystemTime, (uint16_t *st)) { filetime_to_systemtime(filetime_now(), st); }
WIN_ALIAS("GetLocalTime", GetSystemTime);     /* the RTC runs on local time and there is no time zone database */
WIN(void, GetSystemTimeAsFileTime, (uint64_t *ft)) { *ft = filetime_now(); }
WIN_ALIAS("GetSystemTimePreciseAsFileTime", GetSystemTimeAsFileTime);
WIN(BOOL, FileTimeToSystemTime, (const uint64_t *ft, uint16_t *st)) { filetime_to_systemtime(*ft, st); return TRUE; }
WIN(BOOL, FileTimeToLocalFileTime, (const uint64_t *in, uint64_t *out)) { *out = *in; return TRUE; }
WIN(BOOL, LocalFileTimeToFileTime, (const uint64_t *in, uint64_t *out)) { *out = *in; return TRUE; }
WIN(BOOL, SystemTimeToFileTime, (const uint16_t *st, uint64_t *ft)) {
    if (st[1] < 1 || st[1] > 12 || st[3] < 1 || st[3] > 31) { set_last_error(ERROR_INVALID_PARAMETER); return FALSE; }
    int64_t secs = days_from_civil(st[0], st[1], st[3]) * 86400 + st[4] * 3600 + st[5] * 60 + st[6];
    *ft = ((uint64_t)(secs + 11644473600LL)) * 10000000ULL + (uint64_t)st[7] * 10000ULL;
    return TRUE;
}
WIN(DWORD, GetTimeZoneInformation, (void *tz)) { memset(tz, 0, 172); return 0; }
WIN(BOOL, SystemTimeToTzSpecificLocalTime, (const void *tz, const uint16_t *in, uint16_t *out)) { (void)tz; memcpy(out, in, 16); return TRUE; }
WIN(BOOL, TzSpecificLocalTimeToSystemTime, (const void *tz, const uint16_t *in, uint16_t *out)) { (void)tz; memcpy(out, in, 16); return TRUE; }
WIN(DWORD, GetTickCount, (void)) { return (DWORD)uptime(); }
WIN(ULONGLONG, GetTickCount64, (void)) { return (ULONGLONG)uptime(); }
WIN(BOOL, QueryPerformanceFrequency, (int64_t *f)) { *f = 1000000; return TRUE; }
WIN(BOOL, QueryPerformanceCounter, (int64_t *c)) { *c = uptime() * 1000; return TRUE; }
WIN(void, Sleep, (DWORD ms)) { if (ms) sleep(ms); else yield(); }
WIN(DWORD, SleepEx, (DWORD ms, BOOL alertable)) { (void)alertable; w_Sleep(ms); return 0; }
WIN(BOOL, SwitchToThread, (void)) { yield(); return TRUE; }
WIN(BOOL, GetProcessTimes, (HANDLE h, uint64_t *c, uint64_t *e, uint64_t *k, uint64_t *u)) { (void)h; *c = filetime_now(); *e = *k = 0; *u = (uint64_t)uptime() * 10000; return TRUE; }
WIN_ALIAS("GetThreadTimes", GetProcessTimes);

/* ---- system information ---- */
WIN(void, GetSystemInfo, (uint8_t *si)) {
    memset(si, 0, 48);
    *(uint16_t *)si = 9;                       /* PROCESSOR_ARCHITECTURE_AMD64 */
    *(DWORD *)(si + 4) = 4096;
    *(uint64_t *)(si + 8) = 0x10000;
    *(uint64_t *)(si + 16) = 0x7FFFFFFEFFFFULL;
    *(uint64_t *)(si + 24) = 1;
    *(DWORD *)(si + 32) = 1;
    *(DWORD *)(si + 36) = 8664;
    *(DWORD *)(si + 40) = 65536;
    *(uint16_t *)(si + 44) = 6;
}
WIN_ALIAS("GetNativeSystemInfo", GetSystemInfo);

WIN(DWORD, GetVersion, (void)) { return 10 | (0 << 8) | (19045u << 16); }

static BOOL version_ex(uint8_t *v, bool wide) {
    DWORD size = *(DWORD *)v;
    if (size < 20) { set_last_error(ERROR_INVALID_PARAMETER); return FALSE; }
    *(DWORD *)(v + 4) = 10;
    *(DWORD *)(v + 8) = 0;
    *(DWORD *)(v + 12) = 19045;
    *(DWORD *)(v + 16) = 2;
    size_t csd = wide ? 256 : 128;
    if (size >= 20 + csd + 4) {
        memset(v + 20, 0, csd);
        *(WORD *)(v + 20 + csd) = 0;         /* service pack */
        if (size >= 20 + csd + 12) { *(BYTE *)(v + 20 + csd + 4) = 0; *(BYTE *)(v + 20 + csd + 5) = 1; } /* wProductType: workstation */
    }
    return TRUE;
}
WIN(BOOL, GetVersionExA, (uint8_t *v)) { return version_ex(v, false); }
WIN(BOOL, GetVersionExW, (uint8_t *v)) { return version_ex(v, true); }
WIN(LONG, RtlGetVersion, (uint8_t *v)) { return version_ex(v, true) ? 0 : (LONG)0xC000000D; }

WIN(BOOL, IsProcessorFeaturePresent, (DWORD f)) { return f == 3 || f == 6 || f == 10 || f == 13 || f == 17; }
WIN(BOOL, GetComputerNameA, (char *buf, DWORD *n)) {
    if (*n < 7) { *n = 7; set_last_error(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    strcpy_n(buf, "PRIZMA");
    *n = 6;
    return TRUE;
}
WIN(BOOL, GetComputerNameW, (WCHAR *buf, DWORD *n)) {
    if (*n < 7) { *n = 7; set_last_error(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    u8_to_u16("PRIZMA", -1, buf, 7);
    *n = 6;
    return TRUE;
}
WIN(BOOL, GetUserNameA, (char *buf, DWORD *n)) {
    if (*n < 9) { *n = 9; set_last_error(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    strcpy_n(buf, "kullanici");
    *n = 10;
    return TRUE;
}
WIN(BOOL, GetUserNameW, (WCHAR *buf, DWORD *n)) {
    if (*n < 10) { *n = 10; set_last_error(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    u8_to_u16("kullanici", -1, buf, 10);
    *n = 10;
    return TRUE;
}
WIN(UINT, GetSystemDirectoryA, (char *b, UINT n)) { if (n < 16) return 16; strcpy_n(b, "S:\\Programlar"); return 12; }
WIN(UINT, GetWindowsDirectoryA, (char *b, UINT n)) { if (n < 4) return 4; strcpy_n(b, "S:\\"); return 3; }

/* ---- command line, startup info ---- */
WIN(char *, GetCommandLineA, (void)) { return g_cmdline; }
WIN(WCHAR *, GetCommandLineW, (void)) { return g_cmdlinew; }

WIN(void, GetStartupInfoA, (uint8_t *si)) { memset(si, 0, 104); *(DWORD *)si = 104; }
WIN_ALIAS("GetStartupInfoW", GetStartupInfoA);

/* ---- environment ---- */
char **g_environ;
static size_t g_env_n;

static bool env_name_eq(const char *entry, const char *name, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char a = entry[i], b = name[i];
        if (a >= 'a' && a <= 'z') a -= 32;
        if (b >= 'a' && b <= 'z') b -= 32;
        if (a != b) return false;
    }
    return entry[n] == '=';
}

static ptrdiff_t env_index(const char *name) {
    size_t n = strlen(name);
    for (size_t i = 0; i < g_env_n; i++) if (env_name_eq(g_environ[i], name, n)) return (ptrdiff_t)i;
    return -1;
}

const char *env_get(const char *name) {
    ptrdiff_t i = env_index(name);
    return i < 0 ? NULL : strchr(g_environ[i], '=') + 1;
}

int env_set(const char *name, const char *value) {
    if (!*name || strchr(name, '=')) return -1;
    ptrdiff_t i = env_index(name);
    if (!value) {
        if (i >= 0) { free(g_environ[i]); memmove(&g_environ[i], &g_environ[i + 1], (g_env_n - (size_t)i) * sizeof(char *)); g_env_n--; }
        return 0;
    }
    size_t n = strlen(name) + strlen(value) + 2;
    char *e = malloc(n);
    if (!e) return -1;
    snprintf(e, n, "%s=%s", name, value);
    if (i >= 0) { free(g_environ[i]); g_environ[i] = e; return 0; }
    char **grown = realloc(g_environ, (g_env_n + 2) * sizeof(char *));
    if (!grown) { free(e); return -1; }
    g_environ = grown;
    g_environ[g_env_n++] = e;
    g_environ[g_env_n] = NULL;
    return 0;
}

/* Windows programs expect the usual variables; the paths use our drive letters (C: Ev:, S: Sistem:, T: Geçici:). */
void env_init(void) {
    g_environ = calloc(1, sizeof(char *));
    env_set("OS", "Windows_NT");
    env_set("PATH", "S:\\Programlar");
    env_set("PATHEXT", ".EXE");
    env_set("TEMP", "T:\\");
    env_set("TMP", "T:\\");
    env_set("USERPROFILE", "C:\\");
    env_set("HOMEDRIVE", "C:");
    env_set("HOMEPATH", "\\");
    env_set("SystemDrive", "S:");
    env_set("SystemRoot", "S:\\");
    env_set("windir", "S:\\");
    env_set("COMPUTERNAME", "PRIZMA");
    env_set("USERNAME", "kullanici");
    env_set("NUMBER_OF_PROCESSORS", "1");
    env_set("PROCESSOR_ARCHITECTURE", "AMD64");
    env_set("COMSPEC", "S:\\Programlar\\sh");
}

static DWORD get_env_var(const char *name, char *buf, DWORD n) {
    const char *v = env_get(name);
    if (!v) { set_last_error(ERROR_ENVVAR_NOT_FOUND); return 0; }
    size_t l = strlen(v);
    if (l + 1 > n) return (DWORD)l + 1;
    memcpy(buf, v, l + 1);
    return (DWORD)l;
}

WIN(DWORD, GetEnvironmentVariableA, (const char *name, char *buf, DWORD n)) { return get_env_var(name, buf, n); }
WIN(DWORD, GetEnvironmentVariableW, (const WCHAR *w, WCHAR *buf, DWORD n)) {
    char *name = w_to_u8_dup(w);
    const char *v = env_get(name);
    free(name);
    if (!v) { set_last_error(ERROR_ENVVAR_NOT_FOUND); return 0; }
    size_t need = u8_to_u16(v, -1, NULL, 0);
    if (need > n) return (DWORD)need;
    u8_to_u16(v, -1, buf, n);
    return (DWORD)need - 1;
}
WIN(BOOL, SetEnvironmentVariableA, (const char *name, const char *value)) {
    if (env_set(name, value) < 0) { set_last_error(ERROR_INVALID_PARAMETER); return FALSE; }
    return TRUE;
}
WIN(BOOL, SetEnvironmentVariableW, (const WCHAR *name, const WCHAR *value)) {
    char *n = w_to_u8_dup(name), *v = value ? w_to_u8_dup(value) : NULL;
    BOOL r = w_SetEnvironmentVariableA(n, v);
    free(n);
    free(v);
    return r;
}

WIN(char *, GetEnvironmentStringsA, (void)) {
    size_t total = 1;
    for (size_t i = 0; i < g_env_n; i++) total += strlen(g_environ[i]) + 1;
    char *block = malloc(total + 1), *p = block;
    for (size_t i = 0; i < g_env_n; i++) { size_t l = strlen(g_environ[i]) + 1; memcpy(p, g_environ[i], l); p += l; }
    *p++ = 0;
    *p = 0;
    return block;
}
WIN(WCHAR *, GetEnvironmentStringsW, (void)) {
    size_t total = 2;
    for (size_t i = 0; i < g_env_n; i++) total += u8_to_u16(g_environ[i], -1, NULL, 0);
    WCHAR *block = malloc(total * 2 + 2), *p = block;
    for (size_t i = 0; i < g_env_n; i++) p += u8_to_u16(g_environ[i], -1, p, total);
    *p++ = 0;
    *p = 0;
    return block;
}
WIN(BOOL, FreeEnvironmentStringsA, (void *p)) { free(p); return TRUE; }
WIN_ALIAS("FreeEnvironmentStringsW", FreeEnvironmentStringsA);

static DWORD expand_env(const char *in, char *out, DWORD cap) {
    size_t o = 0;
    for (const char *p = in; *p;) {
        const char *end = *p == '%' ? strchr(p + 1, '%') : NULL;
        if (end && end > p + 1) {
            char name[128];
            size_t l = (size_t)(end - p - 1);
            if (l < sizeof(name)) {
                memcpy(name, p + 1, l);
                name[l] = 0;
                const char *v = env_get(name);
                if (v) {
                    for (const char *q = v; *q; q++, o++) if (o + 1 < cap) out[o] = *q;
                    p = end + 1;
                    continue;
                }
            }
        }
        if (o + 1 < cap) out[o] = *p;
        o++;
        p++;
    }
    if (o < cap) out[o] = 0;
    return (DWORD)o + 1;
}
WIN(DWORD, ExpandEnvironmentStringsA, (const char *in, char *out, DWORD n)) { return expand_env(in, out, n); }
WIN(DWORD, ExpandEnvironmentStringsW, (const WCHAR *in, WCHAR *out, DWORD n)) {
    char *a = w_to_u8_dup(in);
    char *tmp = malloc(strlen(a) * 8 + 1024);
    DWORD len = expand_env(a, tmp, (DWORD)(strlen(a) * 8 + 1024));
    size_t need = u8_to_u16(tmp, -1, NULL, 0);
    if (need <= n) u8_to_u16(tmp, -1, out, n);
    free(a);
    free(tmp);
    (void)len;
    return (DWORD)need;
}

/* ---- code pages: ANSI is UTF-8. Single-byte code pages are approximated. ---- */
WIN(UINT, GetACP, (void)) { return 65001; }
WIN_ALIAS("GetOEMCP", GetACP);
WIN(BOOL, IsValidCodePage, (UINT cp)) { return cp == 65001 || cp == 1252 || cp == 1254 || cp == 437 || cp == 850 || cp == 28591 || cp == 20127; }
WIN(BOOL, GetCPInfo, (UINT cp, uint8_t *info)) {
    memset(info, 0, 20);
    *(DWORD *)info = cp == 65001 ? 4 : 1;
    info[4] = '?';
    return TRUE;
}
WIN(BOOL, IsDBCSLeadByte, (BYTE b)) { (void)b; return FALSE; }
WIN(BOOL, IsDBCSLeadByteEx, (UINT cp, BYTE b)) { (void)cp; (void)b; return FALSE; }

static uint32_t sb_to_unicode(UINT cp, uint8_t b) {
    if (b < 0x80 || cp == 28591 || cp == 1252 || cp == 850 || cp == 437) return b;
    if (cp == 1254) {
        switch (b) {
        case 0xD0: return 0x11E; case 0xDD: return 0x130; case 0xDE: return 0x15E;
        case 0xF0: return 0x11F; case 0xFD: return 0x131; case 0xFE: return 0x15F;
        }
    }
    return b;
}

static int unicode_to_sb(UINT cp, uint32_t c) {
    if (c < 0x80) return (int)c;
    if (cp == 1254) {
        switch (c) {
        case 0x11E: return 0xD0; case 0x130: return 0xDD; case 0x15E: return 0xDE;
        case 0x11F: return 0xF0; case 0x131: return 0xFD; case 0x15F: return 0xFE;
        }
    }
    return c < 0x100 && cp != 20127 ? (int)c : -1;
}

static bool is_utf8_cp(UINT cp) { return cp == 65001 || cp == 0 || cp == 1 || cp == 2 || cp == 3 || cp == 42; }

WIN(int, MultiByteToWideChar, (UINT cp, DWORD flags, const char *src, int slen, WCHAR *dst, int dlen)) {
    (void)flags;
    if (!src || slen == 0 || dlen < 0) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    if (slen < 0) slen = (int)strlen(src) + 1;
    size_t need;
    if (is_utf8_cp(cp)) need = u8_to_u16(src, slen, NULL, 0);
    else need = (size_t)slen;
    if (dlen == 0) return (int)need;
    if ((size_t)dlen < need) { set_last_error(ERROR_INSUFFICIENT_BUFFER); return 0; }
    if (is_utf8_cp(cp)) u8_to_u16(src, slen, dst, (size_t)dlen);
    else for (int i = 0; i < slen; i++) dst[i] = (WCHAR)sb_to_unicode(cp, (uint8_t)src[i]);
    return (int)need;
}

WIN(int, WideCharToMultiByte, (UINT cp, DWORD flags, const WCHAR *src, int slen, char *dst, int dlen, const char *def, BOOL *used)) {
    (void)flags; (void)def;
    if (used) *used = FALSE;
    if (!src || slen == 0 || dlen < 0) { set_last_error(ERROR_INVALID_PARAMETER); return 0; }
    if (slen < 0) slen = (int)wlen(src) + 1;
    if (is_utf8_cp(cp)) {
        size_t need = u16_to_u8(src, slen, NULL, 0);
        if (dlen == 0) return (int)need;
        if ((size_t)dlen < need) { set_last_error(ERROR_INSUFFICIENT_BUFFER); return 0; }
        u16_to_u8(src, slen, dst, (size_t)dlen);
        return (int)need;
    }
    if (dlen == 0) return slen;
    if (dlen < slen) { set_last_error(ERROR_INSUFFICIENT_BUFFER); return 0; }
    for (int i = 0; i < slen; i++) {
        int b = unicode_to_sb(cp, src[i]);
        if (b < 0) { b = '?'; if (used) *used = TRUE; }
        dst[i] = (char)b;
    }
    return slen;
}

/* Case mapping: ASCII, Latin-1, Latin Extended-A (with the Turkish dotted and dotless i), Greek and Cyrillic basics. */
uint32_t w_upper(uint32_t c);
uint32_t w_lower(uint32_t c);
uint32_t w_upper(uint32_t c) {
    if (c < 0x80) return c >= 'a' && c <= 'z' ? c - 32 : c;
    if (c == 0xB5) return 0x39C;
    if (c >= 0xE0 && c <= 0xFE && c != 0xF7) return c - 32;
    if (c == 0xFF) return 0x178;
    if (c == 0x131) return 'I';
    if (c >= 0x100 && c <= 0x17F) {
        if (c == 0x138 || c == 0x149 || c == 0x17F) return c;
        if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) return c & 1 ? c : c - 1;
        return c & 1 ? c - 1 : c;
    }
    if (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) return c - 32;
    if (c >= 0x430 && c <= 0x44F) return c - 32;
    if (c >= 0x450 && c <= 0x45F) return c - 80;
    return c;
}
uint32_t w_lower(uint32_t c) {
    if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : c;
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;
    if (c == 0x178) return 0xFF;
    if (c == 0x130) return 'i';
    if (c >= 0x100 && c <= 0x17F) {
        if (c == 0x138 || c == 0x149 || c == 0x17F) return c;
        if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) return c & 1 ? c + 1 : c;
        return c & 1 ? c : c + 1;
    }
    if (c >= 0x391 && c <= 0x3A9) return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c >= 0x400 && c <= 0x40F) return c + 80;
    return c;
}

#define LCMAP_LOWERCASE 0x100
#define LCMAP_UPPERCASE 0x200
WIN(int, LCMapStringW, (DWORD loc, DWORD flags, const WCHAR *src, int slen, WCHAR *dst, int dlen)) {
    (void)loc;
    if (slen < 0) slen = (int)wlen(src) + 1;
    if (dlen == 0) return slen;
    if (dlen < slen) { set_last_error(ERROR_INSUFFICIENT_BUFFER); return 0; }
    for (int i = 0; i < slen; i++)
        dst[i] = (WCHAR)((flags & LCMAP_UPPERCASE) ? w_upper(src[i]) : (flags & LCMAP_LOWERCASE) ? w_lower(src[i]) : src[i]);
    return slen;
}
WIN(int, LCMapStringEx, (const WCHAR *loc, DWORD flags, const WCHAR *src, int slen, WCHAR *dst, int dlen, void *v, void *l, void *p)) {
    (void)loc; (void)v; (void)l; (void)p;
    return w_LCMapStringW(0, flags, src, slen, dst, dlen);
}
WIN(int, LCMapStringA, (DWORD loc, DWORD flags, const char *src, int slen, char *dst, int dlen)) {
    (void)loc;
    if (slen < 0) slen = (int)strlen(src) + 1;
    if (dlen == 0) return slen;
    if (dlen < slen) { set_last_error(ERROR_INSUFFICIENT_BUFFER); return 0; }
    for (int i = 0; i < slen; i++) {
        uint8_t c = (uint8_t)src[i];
        dst[i] = (char)(c < 0x80 ? ((flags & LCMAP_UPPERCASE) ? w_upper(c) : (flags & LCMAP_LOWERCASE) ? w_lower(c) : c) : c);
    }
    return slen;
}

#define NORM_IGNORECASE 1
static int compare_w(DWORD flags, const WCHAR *a, int al, const WCHAR *b, int bl) {
    if (al < 0) al = (int)wlen(a);
    if (bl < 0) bl = (int)wlen(b);
    int i = 0;
    for (; i < al && i < bl; i++) {
        uint32_t x = a[i], y = b[i];
        if (flags & NORM_IGNORECASE) { x = w_lower(x); y = w_lower(y); }
        if (x != y) return x < y ? 1 : 3;       /* CSTR_LESS_THAN, CSTR_GREATER_THAN */
    }
    return al == bl ? 2 : al < bl ? 1 : 3;      /* CSTR_EQUAL */
}
WIN(int, CompareStringW, (DWORD loc, DWORD flags, const WCHAR *a, int al, const WCHAR *b, int bl)) { (void)loc; return compare_w(flags, a, al, b, bl); }
WIN(int, CompareStringEx, (const WCHAR *loc, DWORD flags, const WCHAR *a, int al, const WCHAR *b, int bl, void *v, void *l, void *p)) { (void)loc; (void)v; (void)l; (void)p; return compare_w(flags, a, al, b, bl); }
WIN(int, CompareStringA, (DWORD loc, DWORD flags, const char *a, int al, const char *b, int bl)) {
    (void)loc;
    if (al < 0) al = (int)strlen(a);
    if (bl < 0) bl = (int)strlen(b);
    WCHAR *x = malloc((size_t)al * 2 + 2), *y = malloc((size_t)bl * 2 + 2);
    int xl = (int)u8_to_u16(a, al, x, (size_t)al + 1), yl = (int)u8_to_u16(b, bl, y, (size_t)bl + 1);
    int r = compare_w(flags, x, xl, y, yl);
    free(x);
    free(y);
    return r;
}

/* CT_CTYPE1 classification: C1_UPPER 1, LOWER 2, DIGIT 4, SPACE 8, PUNCT 0x10, CNTRL 0x20, BLANK 0x40, XDIGIT 0x80, ALPHA 0x100. */
static WORD ctype1(uint32_t c) {
    WORD r = 0;
    if (c < 0x20 || c == 0x7F) r |= 0x20;
    if (c == ' ' || (c >= 9 && c <= 13)) r |= 0x08;
    if (c == ' ' || c == '\t') r |= 0x40;
    if (c >= '0' && c <= '9') r |= 0x04 | 0x80;
    if ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) r |= 0x80;
    if (w_upper(c) == c && w_lower(c) != c) r |= 0x101;
    if (w_lower(c) == c && w_upper(c) != c) r |= 0x102;
    if (c == 0xDF || c == 0x131) r |= 0x102;
    if (c < 0x80 && !(r & (0x20 | 0x08 | 0x04 | 0x101 | 0x102)) && c > ' ') r |= 0x10;
    return r;
}
WIN(BOOL, GetStringTypeW, (DWORD type, const WCHAR *s, int n, WORD *out)) {
    (void)type;
    if (n < 0) n = (int)wlen(s) + 1;
    for (int i = 0; i < n; i++) out[i] = ctype1(s[i]);
    return TRUE;
}
WIN(BOOL, GetStringTypeExW, (DWORD loc, DWORD type, const WCHAR *s, int n, WORD *out)) { (void)loc; return w_GetStringTypeW(type, s, n, out); }
WIN(BOOL, GetStringTypeA, (DWORD loc, DWORD type, const char *s, int n, WORD *out)) {
    (void)loc; (void)type;
    if (n < 0) n = (int)strlen(s) + 1;
    for (int i = 0; i < n; i++) out[i] = ctype1((uint8_t)s[i]);
    return TRUE;
}

WIN(DWORD, GetUserDefaultLCID, (void)) { return 0x41F; }
WIN_ALIAS("GetSystemDefaultLCID", GetUserDefaultLCID);
WIN_ALIAS("GetThreadLocale", GetUserDefaultLCID);
WIN(WORD, GetUserDefaultUILanguage, (void)) { return 0x41F; }
WIN_ALIAS("GetSystemDefaultLangID", GetUserDefaultUILanguage);
WIN_ALIAS("GetUserDefaultLangID", GetUserDefaultUILanguage);
WIN(WORD, GetThreadUILanguage, (void)) { return 0x41F; }
WIN(int, GetUserDefaultLocaleName, (WCHAR *buf, int n)) { if (n < 6) return 0; u8_to_u16("tr-TR", -1, buf, 6); return 6; }
WIN_ALIAS("GetSystemDefaultLocaleName", GetUserDefaultLocaleName);
WIN(BOOL, SetThreadLocale, (DWORD l)) { (void)l; return TRUE; }
WIN(BOOL, IsValidLocale, (DWORD l, DWORD f)) { (void)l; (void)f; return TRUE; }

static const char *locale_text(DWORD type) {
    switch (type & 0xFFFF) {
    case 0x0E: return ".";            /* LOCALE_SDECIMAL */
    case 0x0F: return ",";            /* LOCALE_STHOUSAND */
    case 0x10: return "3;0";          /* LOCALE_SGROUPING */
    case 0x01: return "tr-TR";        /* LOCALE_ILANGUAGE-ish names */
    case 0x02: case 0x1002: return "Turkish";
    case 0x03: return "Turkish (Turkey)";
    case 0x14: return "TRY";
    case 0x05: return "₺";
    case 0x1B: return "TR";
    case 0x1004: return "65001";
    default: return "";
    }
}
WIN(int, GetLocaleInfoA, (DWORD loc, DWORD type, char *buf, int n)) {
    (void)loc;
    const char *t = locale_text(type);
    int l = (int)strlen(t) + 1;
    if (!n) return l;
    if (n < l) { set_last_error(ERROR_INSUFFICIENT_BUFFER); return 0; }
    memcpy(buf, t, (size_t)l);
    return l;
}
WIN(int, GetLocaleInfoW, (DWORD loc, DWORD type, WCHAR *buf, int n)) {
    (void)loc;
    const char *t = locale_text(type);
    int l = (int)u8_to_u16(t, -1, NULL, 0);
    if (!n) return l;
    if (n < l) { set_last_error(ERROR_INSUFFICIENT_BUFFER); return 0; }
    u8_to_u16(t, -1, buf, (size_t)n);
    return l;
}
WIN(int, GetLocaleInfoEx, (const WCHAR *name, DWORD type, WCHAR *buf, int n)) { (void)name; return w_GetLocaleInfoW(0, type, buf, n); }
WIN(int, GetNumberFormatA, (DWORD l, DWORD f, const char *v, const void *fmt, char *out, int n)) { (void)l; (void)f; (void)fmt; int c = (int)strlen(v) + 1; if (!n) return c; if (n < c) return 0; memcpy(out, v, (size_t)c); return c; }

WIN(int, LoadStringA, (void *m, UINT id, char *buf, int n)) { (void)m; (void)id; if (n > 0) buf[0] = 0; return 0; }

/* ---- error message text ---- */
static const char *message_for(DWORD e) {
    switch (e) {
    case 0: return "Bu işlem başarıyla tamamlandı.";
    case 2: return "Sistem belirtilen dosyayı bulamıyor.";
    case 3: return "Sistem belirtilen yolu bulamıyor.";
    case 5: return "Erişim engellendi.";
    case 6: return "Tutamak geçersiz.";
    case 8: return "Bu komutu işlemek için yeterli depolama alanı yok.";
    case 80: return "Dosya zaten var.";
    case 87: return "Parametre yanlış.";
    case 112: return "Diskte yeterli yer yok.";
    case 145: return "Dizin boş değil.";
    case 183: return "Zaten var olan bir dosya oluşturulamaz.";
    default: return NULL;
    }
}
static DWORD format_message(DWORD flags, DWORD id, bool wide, void *buf, DWORD size) {
    char text[96];
    const char *m = message_for(id);
    if (m) snprintf(text, sizeof(text), "%s\r\n", m);
    else snprintf(text, sizeof(text), "Windows hatası %u.\r\n", id);
    size_t bytes = strlen(text);
    size_t units = wide ? u8_to_u16(text, (ptrdiff_t)bytes + 1, NULL, 0) : bytes + 1;
    void *out = buf;
    if (flags & 0x100) {      /* FORMAT_MESSAGE_ALLOCATE_BUFFER: buf is a pointer to the result pointer */
        out = malloc(units * (wide ? 2 : 1));
        if (!out) { set_last_error(ERROR_NOT_ENOUGH_MEMORY); return 0; }
        *(void **)buf = out;
    } else if (size < units) { set_last_error(ERROR_INSUFFICIENT_BUFFER); return 0; }
    if (wide) u8_to_u16(text, (ptrdiff_t)bytes + 1, out, units);
    else memcpy(out, text, bytes + 1);
    return (DWORD)units - 1;
}
WIN(DWORD, FormatMessageA, (DWORD flags, const void *src, DWORD id, DWORD lang, char *buf, DWORD n, void *args)) { (void)src; (void)lang; (void)args; return format_message(flags, id, false, buf, n); }
WIN(DWORD, FormatMessageW, (DWORD flags, const void *src, DWORD id, DWORD lang, WCHAR *buf, DWORD n, void *args)) { (void)src; (void)lang; (void)args; return format_message(flags, id, true, buf, n); }

/* ---- lstr* ---- */
WIN(int, lstrlenA, (const char *s)) { return s ? (int)strlen(s) : 0; }
WIN(int, lstrlenW, (const WCHAR *s)) { return s ? (int)wlen(s) : 0; }
WIN(char *, lstrcpyA, (char *d, const char *s)) { strcpy_n(d, s); return d; }
WIN(char *, lstrcpynA, (char *d, const char *s, int n)) { if (n > 0) { strncpy(d, s, (size_t)n - 1); d[n - 1] = 0; } return d; }
WIN(char *, lstrcatA, (char *d, const char *s)) { strcpy_n(d + strlen(d), s); return d; }
WIN(int, lstrcmpA, (const char *a, const char *b)) { return strcmp(a, b); }
WIN(int, lstrcmpiA, (const char *a, const char *b)) {
    for (;; a++, b++) {
        int x = *(const uint8_t *)a, y = *(const uint8_t *)b;
        x = (int)w_lower((uint32_t)x); y = (int)w_lower((uint32_t)y);
        if (x != y) return x - y;
        if (!x) return 0;
    }
}

/* ---- thread local storage (TEB slots) and fiber local storage ---- */
static uint64_t g_tls_used;
WIN(DWORD, TlsAlloc, (void)) {
    for (int i = 0; i < 64; i++)
        if (!(g_tls_used & (1ULL << i))) { g_tls_used |= 1ULL << i; *(uint64_t *)((uint8_t *)g_teb + 0x1480 + i * 8) = 0; return (DWORD)i; }
    set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    return 0xFFFFFFFFu;
}
WIN(BOOL, TlsFree, (DWORD i)) { if (i >= 64 || !(g_tls_used & (1ULL << i))) { set_last_error(ERROR_INVALID_PARAMETER); return FALSE; } g_tls_used &= ~(1ULL << i); return TRUE; }
WIN(void *, TlsGetValue, (DWORD i)) { if (i >= 64) { set_last_error(ERROR_INVALID_PARAMETER); return NULL; } set_last_error(0); return *(void **)((uint8_t *)g_teb + 0x1480 + i * 8); }
WIN(BOOL, TlsSetValue, (DWORD i, void *v)) { if (i >= 64) { set_last_error(ERROR_INVALID_PARAMETER); return FALSE; } *(void **)((uint8_t *)g_teb + 0x1480 + i * 8) = v; return TRUE; }

#define FLS_MAX 128
static void *g_fls[FLS_MAX];
static bool g_fls_used[FLS_MAX];
WIN(DWORD, FlsAlloc, (void *cb)) {
    (void)cb;
    for (DWORD i = 0; i < FLS_MAX; i++) if (!g_fls_used[i]) { g_fls_used[i] = true; g_fls[i] = NULL; return i; }
    set_last_error(ERROR_NOT_ENOUGH_MEMORY);
    return 0xFFFFFFFFu;
}
WIN(BOOL, FlsFree, (DWORD i)) { if (i >= FLS_MAX || !g_fls_used[i]) { set_last_error(ERROR_INVALID_PARAMETER); return FALSE; } g_fls_used[i] = false; return TRUE; }
WIN(void *, FlsGetValue, (DWORD i)) { if (i >= FLS_MAX || !g_fls_used[i]) { set_last_error(ERROR_INVALID_PARAMETER); return NULL; } set_last_error(0); return g_fls[i]; }
WIN(BOOL, FlsSetValue, (DWORD i, void *v)) { if (i >= FLS_MAX || !g_fls_used[i]) { set_last_error(ERROR_INVALID_PARAMETER); return FALSE; } g_fls[i] = v; return TRUE; }

/* ---- synchronization: one thread only, so locks just count ---- */
WIN(void, InitializeCriticalSection, (int32_t *cs)) { memset(cs, 0, 40); cs[2] = -1; }
WIN(BOOL, InitializeCriticalSectionEx, (int32_t *cs, DWORD spin, DWORD flags)) { (void)spin; (void)flags; w_InitializeCriticalSection(cs); return TRUE; }
WIN(BOOL, InitializeCriticalSectionAndSpinCount, (int32_t *cs, DWORD spin)) { (void)spin; w_InitializeCriticalSection(cs); return TRUE; }
WIN(DWORD, SetCriticalSectionSpinCount, (int32_t *cs, DWORD spin)) { (void)cs; (void)spin; return 0; }
WIN(void, EnterCriticalSection, (int32_t *cs)) { cs[2]++; cs[3]++; }
WIN(BOOL, TryEnterCriticalSection, (int32_t *cs)) { cs[2]++; cs[3]++; return TRUE; }
WIN(void, LeaveCriticalSection, (int32_t *cs)) { cs[2]--; cs[3]--; }
WIN(void, DeleteCriticalSection, (int32_t *cs)) { (void)cs; }

WIN(void, InitializeSRWLock, (void **l)) { *l = NULL; }
WIN(void, AcquireSRWLockExclusive, (void **l)) { (void)l; }
WIN_ALIAS("AcquireSRWLockShared", AcquireSRWLockExclusive);
WIN_ALIAS("ReleaseSRWLockExclusive", AcquireSRWLockExclusive);
WIN_ALIAS("ReleaseSRWLockShared", AcquireSRWLockExclusive);
WIN(BYTE, TryAcquireSRWLockExclusive, (void **l)) { (void)l; return 1; }
WIN_ALIAS("TryAcquireSRWLockShared", TryAcquireSRWLockExclusive);
WIN(void, InitializeConditionVariable, (void **c)) { *c = NULL; }
WIN(void, WakeConditionVariable, (void **c)) { (void)c; }
WIN_ALIAS("WakeAllConditionVariable", WakeConditionVariable);
WIN(BOOL, SleepConditionVariableCS, (void **c, void *cs, DWORD ms)) { (void)c; (void)cs; (void)ms; set_last_error(1460); return FALSE; }
WIN_ALIAS("SleepConditionVariableSRW", SleepConditionVariableCS);

WIN(BOOL, InitOnceExecuteOnce, (uintptr_t *once, BOOL (MS *fn)(void *, void *, void **), void *param, void **ctx)) {
    if (*once & 2) return TRUE;
    if (!fn(once, param, ctx)) return FALSE;
    *once = 2;
    return TRUE;
}
WIN(BOOL, InitOnceBeginInitialize, (uintptr_t *once, DWORD flags, BOOL *pending, void **ctx)) {
    (void)flags; (void)ctx;
    *pending = !(*once & 2);
    return TRUE;
}
WIN(BOOL, InitOnceComplete, (uintptr_t *once, DWORD flags, void *ctx)) { (void)ctx; if (!(flags & 2)) *once = 2; return TRUE; }
WIN(void, InitOnceInitialize, (uintptr_t *once)) { *once = 0; }

WIN(LONG, InterlockedIncrement, (volatile LONG *p)) { return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST); }
WIN(LONG, InterlockedDecrement, (volatile LONG *p)) { return __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST); }
WIN(LONG, InterlockedExchange, (volatile LONG *p, LONG v)) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
WIN(LONG, InterlockedExchangeAdd, (volatile LONG *p, LONG v)) { return __atomic_fetch_add(p, v, __ATOMIC_SEQ_CST); }
WIN(LONG, InterlockedCompareExchange, (volatile LONG *p, LONG v, LONG cmp)) { __atomic_compare_exchange_n(p, &cmp, v, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); return cmp; }
WIN(LONGLONG, InterlockedIncrement64, (volatile LONGLONG *p)) { return __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST); }
WIN(LONGLONG, InterlockedDecrement64, (volatile LONGLONG *p)) { return __atomic_sub_fetch(p, 1, __ATOMIC_SEQ_CST); }
WIN(LONGLONG, InterlockedCompareExchange64, (volatile LONGLONG *p, LONGLONG v, LONGLONG cmp)) { __atomic_compare_exchange_n(p, &cmp, v, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); return cmp; }
WIN(void *, InterlockedCompareExchangePointer, (void *volatile *p, void *v, void *cmp)) { __atomic_compare_exchange_n(p, &cmp, v, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); return cmp; }
WIN(void *, InterlockedExchangePointer, (void *volatile *p, void *v)) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }

/* ---- modules: only the built-in DLLs can be loaded ---- */
static bool name_is(const char *a, const char *b) {
    for (;; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return false;
        if (!x) return true;
    }
}

static const char *const g_builtin_dlls[] = {
    "kernel32", "kernelbase", "ntdll", "msvcrt", "ucrtbase", "vcruntime140", "advapi32",
};
#define NBUILTIN (sizeof(g_builtin_dlls) / sizeof(g_builtin_dlls[0]))
static uint8_t g_fake_modules[NBUILTIN][64];

/* Returns the stand-in handle for a built-in DLL name ("kernel32", "KERNEL32.DLL", "api-ms-win-core-x"). */
static void *builtin_module(const char *name) {
    const char *base = strrchr(name, '\\');
    base = base ? base + 1 : name;
    char buf[64];
    size_t l = strlen(base);
    if (l >= sizeof(buf)) return NULL;
    memcpy(buf, base, l + 1);
    if (l > 4 && name_is(buf + l - 4, ".dll")) buf[l - 4] = 0;
    for (size_t i = 0; i < NBUILTIN; i++) {
        if (name_is(buf, g_builtin_dlls[i])) {
            g_fake_modules[i][0] = 'M'; g_fake_modules[i][1] = 'Z';
            return g_fake_modules[i];
        }
    }
    if (!strncmp(buf, "api-ms-win-", 11) || !strncmp(buf, "API-MS-WIN-", 11)) return builtin_module("kernel32");
    return NULL;
}

static void *module_by_name(const char *name) {
    if (!name) return g_image;
    void *m = builtin_module(name);
    if (!m) set_last_error(ERROR_MOD_NOT_FOUND);
    return m;
}

WIN(void *, GetModuleHandleA, (const char *name)) { return module_by_name(name); }
WIN(void *, GetModuleHandleW, (const WCHAR *w)) {
    if (!w) return g_image;
    char *n = w_to_u8_dup(w);
    void *m = module_by_name(n);
    free(n);
    return m;
}
WIN(BOOL, GetModuleHandleExW, (DWORD flags, const WCHAR *w, void **out)) {
    void *m;
    if (flags & 4) m = ((uintptr_t)w >= (uintptr_t)g_image && (uintptr_t)w < (uintptr_t)g_image + g_image_size) ? (void *)g_image : builtin_module("kernel32");
    else m = w_GetModuleHandleW(w);
    if (!m) return FALSE;
    *out = m;
    return TRUE;
}
WIN(BOOL, GetModuleHandleExA, (DWORD flags, const char *name, void **out)) {
    void *m = (flags & 4) ? ((uintptr_t)name >= (uintptr_t)g_image && (uintptr_t)name < (uintptr_t)g_image + g_image_size ? (void *)g_image : builtin_module("kernel32")) : module_by_name(name);
    if (!m) return FALSE;
    *out = m;
    return TRUE;
}
WIN(void *, LoadLibraryA, (const char *name)) { return module_by_name(name); }
WIN(void *, LoadLibraryW, (const WCHAR *w)) { return w_GetModuleHandleW(w); }
WIN(void *, LoadLibraryExA, (const char *name, HANDLE f, DWORD fl)) { (void)f; (void)fl; return module_by_name(name); }
WIN(void *, LoadLibraryExW, (const WCHAR *w, HANDLE f, DWORD fl)) { (void)f; (void)fl; return w_GetModuleHandleW(w); }
WIN(BOOL, FreeLibrary, (void *m)) { (void)m; return TRUE; }
WIN(void, FreeLibraryAndExitThread, (void *m, DWORD code)) { (void)m; win_exit((int)code); }
WIN(BOOL, DisableThreadLibraryCalls, (void *m)) { (void)m; return TRUE; }

WIN(void *, GetProcAddress, (void *mod, const char *name)) {
    if ((uintptr_t)name < 0x10000) { set_last_error(ERROR_PROC_NOT_FOUND); return NULL; }   /* ordinals are not used with our DLLs */
    if (mod == g_image) {
        /* the program's own export table (rarely present in an .exe) */
        const uint8_t *img = g_image;
        uint32_t pe = *(const uint32_t *)(img + 0x3C);
        uint32_t rva = *(const uint32_t *)(img + pe + 24 + 0x70), size = *(const uint32_t *)(img + pe + 24 + 0x74);
        if (rva && size >= 40 && rva + 40 <= g_image_size) {
            const uint32_t *d = (const uint32_t *)(img + rva);
            uint32_t nnames = d[6], funcs = d[7], names = d[8], ords = d[9];
            if (nnames < g_image_size / 4 && names + nnames * 4 <= g_image_size && ords + nnames * 2 <= g_image_size) {
                for (uint32_t i = 0; i < nnames; i++) {
                    uint32_t nrva = *(const uint32_t *)(img + names + i * 4);
                    if (nrva >= g_image_size || strcmp((const char *)img + nrva, name)) continue;
                    uint16_t ord = *(const uint16_t *)(img + ords + i * 2);
                    uint32_t f = *(const uint32_t *)(img + funcs + (uint32_t)ord * 4);
                    if (f < g_image_size && !(f >= rva && f < rva + size)) return (void *)(img + f);
                }
            }
        }
        set_last_error(ERROR_PROC_NOT_FOUND);
        return NULL;
    }
    void *f = win_find_export(name);
    if (!f) set_last_error(ERROR_PROC_NOT_FOUND);
    return f;
}
