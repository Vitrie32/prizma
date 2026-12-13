/* Structured exception handling for x64 Windows programs: the table-driven unwinder behind C++
 * exceptions (MinGW's libgcc) and __try/__except, written from the public documentation of the
 * x64 unwind data format. Software exceptions only (RaiseException, throw): hardware faults
 * such as a null pointer access still end the program, because the kernel does not deliver them. */
#include "win.h"

/* ---- structures (Microsoft x64 layout) ---- */
struct runtime_function { uint32_t begin, end, unwind; };

struct dispatcher_ctx {
    uint64_t control_pc, image_base;
    struct runtime_function *function;
    uint64_t establisher, target_ip;
    uint8_t *context;
    void *language_handler, *handler_data, *history;
    uint32_t scope_index, fill;
};

typedef int (MS *exception_routine)(uint8_t *record, uint64_t frame, uint8_t *context, struct dispatcher_ctx *dc);

#define CONTEXT_SIZE 0x4D0
#define REC_SIZE 152
#define FLAG_NONCONTINUABLE 1
#define FLAG_UNWINDING 2
#define FLAG_EXIT_UNWIND 4
#define FLAG_TARGET_UNWIND 0x20
#define UNW_FLAG_EHANDLER 1
#define UNW_FLAG_UHANDLER 2
#define UNW_FLAG_CHAININFO 4

#define REG(c, n) (*(uint64_t *)((c) + 0x78 + (n) * 8))
#define RSP(c) REG(c, 4)
#define RIP(c) (*(uint64_t *)((c) + 0xF8))
#define XMM(c, n) ((c) + 0x1A0 + (n) * 16)

extern char winx_capture_context[], winx_restore_context[], winx_raise_exception[], winx_unwind_ex[];
WIN_ASM("RtlCaptureContext", winx_capture_context);
WIN_ASM("RtlRestoreContext", winx_restore_context);
WIN_ASM("RaiseException", winx_raise_exception);
WIN_ASM("RtlUnwindEx", winx_unwind_ex);

void *g_exception_dir;
uint32_t g_exception_dir_size;

/* ---- function tables ---- */
struct dyn_table { struct runtime_function *funcs; uint32_t count; uint64_t base; };
static struct dyn_table g_dyn[8];

static struct runtime_function *search_table(struct runtime_function *t, uint32_t n, uint32_t rva) {
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (rva < t[mid].begin) hi = mid;
        else if (rva >= t[mid].end) lo = mid + 1;
        else return &t[mid];
    }
    return NULL;
}

WIN(struct runtime_function *, RtlLookupFunctionEntry, (uint64_t pc, uint64_t *base, void *history)) {
    (void)history;
    if (pc >= (uint64_t)g_image && pc < (uint64_t)g_image + g_image_size) {
        *base = (uint64_t)g_image;
        if (!g_exception_dir) return NULL;
        return search_table(g_exception_dir, g_exception_dir_size / 12, (uint32_t)(pc - *base));
    }
    for (int i = 0; i < 8; i++) {
        struct dyn_table *d = &g_dyn[i];
        if (d->funcs && pc >= d->base) {
            struct runtime_function *f = search_table(d->funcs, d->count, (uint32_t)(pc - d->base));
            if (f) { *base = d->base; return f; }
        }
    }
    *base = 0;
    return NULL;
}

WIN(BOOL, RtlAddFunctionTable, (struct runtime_function *funcs, DWORD count, uint64_t base)) {
    for (int i = 0; i < 8; i++)
        if (!g_dyn[i].funcs) { g_dyn[i] = (struct dyn_table){ funcs, count, base }; return TRUE; }
    return FALSE;
}
WIN(BOOL, RtlDeleteFunctionTable, (struct runtime_function *funcs)) {
    for (int i = 0; i < 8; i++) if (g_dyn[i].funcs == funcs) g_dyn[i].funcs = NULL;
    return TRUE;
}

/* ---- unwinding one frame ---- */
static void apply_codes(const uint8_t *info, uint64_t fn_offset, bool whole, uint8_t *ctx) {
    uint32_t ncodes = info[2];
    uint32_t prolog = info[1];
    uint32_t frame_reg = info[3] & 15, frame_off = (uint32_t)(info[3] >> 4) * 16;
    const uint8_t *codes = info + 4;
    bool full = whole || fn_offset >= prolog;
    for (uint32_t i = 0; i < ncodes;) {
        uint8_t off = codes[i * 2], op = codes[i * 2 + 1] & 15, reg = codes[i * 2 + 1] >> 4;
        uint32_t slots = 1;
        uint64_t arg = 0;
        switch (op) {
        case 1: slots = reg ? 3 : 2; break;                         /* ALLOC_LARGE */
        case 4: case 8: slots = 2; break;                           /* SAVE_NONVOL, SAVE_XMM128 */
        case 5: case 9: slots = 3; break;                           /* far variants */
        default: break;
        }
        if (op == 1) arg = reg ? *(const uint32_t *)(codes + (i + 1) * 2) : (uint64_t)*(const uint16_t *)(codes + (i + 1) * 2) * 8;
        else if (op == 4 || op == 8) arg = *(const uint16_t *)(codes + (i + 1) * 2);
        else if (op == 5 || op == 9) arg = *(const uint32_t *)(codes + (i + 1) * 2);
        i += slots;
        if (!full && off > fn_offset) continue;                     /* that prolog instruction has not run yet */
        switch (op) {
        case 0: REG(ctx, reg) = *(uint64_t *)RSP(ctx); RSP(ctx) += 8; break;       /* PUSH_NONVOL */
        case 1: RSP(ctx) += arg; break;                                               /* ALLOC_LARGE */
        case 2: RSP(ctx) += (uint64_t)reg * 8 + 8; break;                             /* ALLOC_SMALL */
        case 3: RSP(ctx) = REG(ctx, frame_reg) - frame_off; break;                    /* SET_FPREG */
        case 4: REG(ctx, reg) = *(uint64_t *)(RSP(ctx) + arg * 8); break;             /* SAVE_NONVOL */
        case 5: REG(ctx, reg) = *(uint64_t *)(RSP(ctx) + arg); break;                 /* SAVE_NONVOL_FAR */
        case 8: memcpy(XMM(ctx, reg), (void *)(RSP(ctx) + arg * 16), 16); break;      /* SAVE_XMM128 */
        case 9: memcpy(XMM(ctx, reg), (void *)(RSP(ctx) + arg), 16); break;           /* SAVE_XMM128_FAR */
        case 10: RSP(ctx) += reg ? 0x30 : 0x28; break;                                /* PUSH_MACHFRAME: approximate */
        default: break;
        }
    }
}

WIN(exception_routine, RtlVirtualUnwind, (DWORD type, uint64_t base, uint64_t pc, struct runtime_function *fe, uint8_t *ctx, void **hdata, uint64_t *frame, void *ptrs)) {
    (void)ptrs;
    if (!fe) {                                        /* a leaf function: nothing but the return address on the stack */
        *frame = RSP(ctx);
        RIP(ctx) = *(uint64_t *)RSP(ctx);
        RSP(ctx) += 8;
        return NULL;
    }
    const uint8_t *info = (const uint8_t *)(base + fe->unwind);
    uint32_t flags = info[0] >> 3;
    uint32_t frame_reg = info[3] & 15, frame_off = (uint32_t)(info[3] >> 4) * 16;
    uint64_t fn_offset = pc - (base + fe->begin);
    *frame = frame_reg ? REG(ctx, frame_reg) - frame_off : RSP(ctx);
    apply_codes(info, fn_offset, false, ctx);
    /* Chained unwind info (a function split in pieces): the parent's prolog has fully run. */
    const uint8_t *cur = info;
    while (cur[0] >> 3 & UNW_FLAG_CHAININFO) {
        uint32_t n = (cur[2] + 1u) & ~1u;
        const struct runtime_function *parent = (const struct runtime_function *)(cur + 4 + n * 2);
        cur = (const uint8_t *)(base + parent->unwind);
        apply_codes(cur, 0, true, ctx);
        flags = cur[0] >> 3;
    }
    RIP(ctx) = *(uint64_t *)RSP(ctx);
    RSP(ctx) += 8;
    if ((flags & type) && !(flags & UNW_FLAG_CHAININFO)) {
        uint32_t n = (cur[2] + 1u) & ~1u;
        const uint8_t *h = cur + 4 + n * 2;
        *hdata = (void *)(h + 4);
        return (exception_routine)(base + *(const uint32_t *)h);
    }
    return NULL;
}

/* Host code (our own RtlUnwindEx and RaiseException, which have no unwind data) sits between the
 * frames of a program whenever a handler raises or unwinds again. Each entry records the caller's
 * registers, so the walker can step over the host frames: a frame whose stack pointer lies in a
 * bridge's range continues from the bridge's saved context. */
struct bridge { uint64_t lo, hi; const uint8_t *context; };
static struct bridge g_bridges[32];
static int g_nbridges;

static void bridge_push(const uint8_t *entry) {
    if (g_nbridges < 32) g_bridges[g_nbridges++] = (struct bridge){ RSP(entry) - 0x10000, RSP(entry), entry };
}
/* Control is about to continue at a frame whose stack pointer is sp: bridges made by calls below it are gone. */
static void bridge_prune(uint64_t sp) {
    int n = 0;
    for (int i = 0; i < g_nbridges; i++) if (g_bridges[i].hi > sp) g_bridges[n++] = g_bridges[i];
    g_nbridges = n;
}
static bool bridge_hop(uint8_t *cur) {
    uint64_t sp = RSP(cur);
    const struct bridge *best = NULL;
    for (int i = 0; i < g_nbridges; i++)
        if (sp >= g_bridges[i].lo && sp < g_bridges[i].hi && (!best || g_bridges[i].hi < best->hi)) best = &g_bridges[i];
    if (!best) return false;
    memcpy(cur, best->context, CONTEXT_SIZE);
    return true;
}

/* Stack addresses a sane frame can have. */
static bool stack_ok(uint64_t sp) { return sp >= 0x00007ff800000000ULL && sp < 0x00007ffffffff000ULL && !(sp & 7); }

/* ---- unwinding to a frame (the second phase of an exception) ---- */
void MS seh_unwind_ex(uint64_t target_frame, uint64_t target_ip, uint8_t *rec, uint64_t retval, uint8_t *orig_ctx, void *history, const uint8_t *entry);
void MS seh_unwind_ex(uint64_t target_frame, uint64_t target_ip, uint8_t *rec, uint64_t retval, uint8_t *orig_ctx, void *history, const uint8_t *entry) {
    if (entry) bridge_push(entry);
    uint8_t local_rec[REC_SIZE];
    if (!rec) {
        memset(local_rec, 0, sizeof(local_rec));
        *(uint32_t *)local_rec = 0xC0000027;       /* STATUS_UNWIND */
        rec = local_rec;
    }
    uint32_t *flags = (uint32_t *)(rec + 4);
    *flags |= FLAG_UNWINDING | (target_frame ? 0 : FLAG_EXIT_UNWIND);
    uint8_t cur[CONTEXT_SIZE], next[CONTEXT_SIZE];
    if (orig_ctx) memcpy(cur, orig_ctx, CONTEXT_SIZE);
    else { memset(cur, 0, CONTEXT_SIZE); win_fatal("RtlUnwindEx: bağlam yok"); }
    for (int depth = 0; depth < 10000; depth++) {
        uint64_t pc = RIP(cur), base = 0, frame = 0;
        if (!stack_ok(RSP(cur))) win_fatal("istisna: yığın çözülemedi");
        struct runtime_function *fe = w_RtlLookupFunctionEntry(pc, &base, NULL);
        if (!fe && bridge_hop(cur)) continue;
        memcpy(next, cur, CONTEXT_SIZE);
        void *hdata = NULL;
        exception_routine handler = w_RtlVirtualUnwind(UNW_FLAG_UHANDLER, base, pc, fe, next, &hdata, &frame, NULL);
        if (target_frame && frame > target_frame) win_fatal("istisna: geçersiz çözme hedefi");
        if (handler) {
            struct dispatcher_ctx dc = { pc, base, fe, frame, target_ip, cur, handler, hdata, history, 0, 0 };
            if (frame == target_frame) *flags |= FLAG_TARGET_UNWIND;
            handler(rec, frame, cur, &dc);
            *flags &= ~(uint32_t)(FLAG_TARGET_UNWIND | 0x40);
        }
        if (frame == target_frame) {
            REG(cur, 0) = retval;
            RIP(cur) = target_ip;
            bridge_prune(RSP(cur));
            ((void (MS *)(uint8_t *, uint8_t *))winx_restore_context)(cur, rec);
        }
        memcpy(cur, next, CONTEXT_SIZE);
    }
    win_fatal("istisna: çözme hedefine ulaşılamadı");
}

/* ---- raising ---- */
struct exception_pointers { uint8_t *record, *context; };

static void unhandled(uint8_t *rec, uint8_t *ctx) {
    uint32_t code = *(uint32_t *)rec;
    void *filter = g_unhandled_filter;
    struct exception_pointers ep = { rec, ctx };
    if (filter) {
        int r = ((int (MS *)(struct exception_pointers *))filter)(&ep);
        if (r == -1 && !(*(uint32_t *)(rec + 4) & FLAG_NONCONTINUABLE)) return;   /* EXCEPTION_CONTINUE_EXECUTION */
    }
    char msg[80];
    int n = snprintf(msg, sizeof(msg), "işlenmeyen istisna 0x%08X\n", code);
    crt_flush_all();
    write(2, "winexe: ", 8);
    write(2, msg, (size_t)n);
    win_exit((int)code);
}

/* Called from RaiseException with the caller's registers in ctx. The first phase: walk the frames,
 * asking each handler whether it takes the exception. A handler that does starts the second phase
 * itself by calling RtlUnwindEx, which does not return. */
void MS seh_raise(DWORD code, DWORD flags, DWORD nargs, const uint64_t *args, uint8_t *ctx);
void MS seh_raise(DWORD code, DWORD flags, DWORD nargs, const uint64_t *args, uint8_t *ctx) {
    uint8_t rec[REC_SIZE];
    memset(rec, 0, sizeof(rec));
    *(uint32_t *)rec = code;
    *(uint32_t *)(rec + 4) = flags & 1;
    *(uint64_t *)(rec + 16) = RIP(ctx);
    if (nargs > 15) nargs = 15;
    *(uint32_t *)(rec + 24) = nargs;
    for (DWORD i = 0; i < nargs && args; i++) *(uint64_t *)(rec + 32 + i * 8) = args[i];

    uint8_t cur[CONTEXT_SIZE], next[CONTEXT_SIZE];
    memcpy(cur, ctx, CONTEXT_SIZE);
    bridge_push(ctx);
    int bridges_before = g_nbridges - 1;
    for (int depth = 0; depth < 10000; depth++) {
        uint64_t pc = RIP(cur), base = 0, frame = 0;
        if (!pc || !stack_ok(RSP(cur))) break;
        struct runtime_function *fe = w_RtlLookupFunctionEntry(pc, &base, NULL);
        if (!fe && bridge_hop(cur)) continue;
        memcpy(next, cur, CONTEXT_SIZE);
        void *hdata = NULL;
        exception_routine handler = w_RtlVirtualUnwind(UNW_FLAG_EHANDLER, base, pc, fe, next, &hdata, &frame, NULL);
        if (handler) {
            struct dispatcher_ctx dc = { pc, base, fe, frame, 0, cur, handler, hdata, NULL, 0, 0 };
            /* A handler is given the context of the exception itself; dc.context is the frame's. */
            int r = handler(rec, frame, ctx, &dc);
            if (r == 0) {                                   /* ExceptionContinueExecution */
                if (flags & FLAG_NONCONTINUABLE) win_fatal("istisna: devam edilemeyen istisnaya devam edilmek istendi");
                g_nbridges = bridges_before;
                return;
            }
        }
        memcpy(cur, next, CONTEXT_SIZE);
    }
    g_nbridges = bridges_before;
    unhandled(rec, ctx);
}

/* ---- C language-specific handler: __try / __except / __finally ---- */
WIN(int, __C_specific_handler, (uint8_t *rec, uint64_t frame, uint8_t *ctx, struct dispatcher_ctx *dc)) {
    const uint32_t *tbl = dc->handler_data;
    uint32_t count = tbl[0];
    const uint32_t *scopes = tbl + 1;
    uint64_t base = dc->image_base, rva = dc->control_pc - base;
    uint32_t flags = *(uint32_t *)(rec + 4);
    if (flags & (FLAG_UNWINDING | FLAG_EXIT_UNWIND)) {
        for (uint32_t i = dc->scope_index; i < count; i++) {
            const uint32_t *s = scopes + i * 4;
            if (rva < s[0] || rva >= s[1]) continue;
            if (s[3]) {                                      /* an __except scope: the target of this unwind stops here */
                if ((flags & FLAG_TARGET_UNWIND) && dc->target_ip == base + s[3]) return 1;
                continue;
            }
            dc->scope_index = i + 1;
            ((void (MS *)(int, uint64_t))(base + s[2]))(1, frame);   /* the __finally block, abnormal termination */
        }
        return 1;
    }
    struct exception_pointers ep = { rec, ctx };
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t *s = scopes + i * 4;
        if (rva < s[0] || rva >= s[1] || !s[3]) continue;
        int r = s[2] == 1 ? 1 : ((int (MS *)(struct exception_pointers *, uint64_t))(base + s[2]))(&ep, frame);
        if (r < 0) return 0;                                 /* EXCEPTION_CONTINUE_EXECUTION */
        if (r > 0) seh_unwind_ex(frame, base + s[3], rec, 0, ctx, dc->history, NULL);
    }
    return 1;                                                /* ExceptionContinueSearch */
}
