/* The printf and scanf engines of the C runtime, with Microsoft's conventions: %s/%S/%ls/%hs
 * pick narrow or wide strings, I64/I32/I size prefixes, and wide format strings. All text that
 * passes through is UTF-8; wide strings are converted at the edges. */
#include "win.h"

static void emit(sink_t *o, const char *s, size_t n) {
    if (n && o->put(o->ctx, s, n)) o->failed = true;
    o->count += n;
}

static void pad(sink_t *o, char c, int n) {
    char buf[32];
    memset(buf, c, sizeof(buf));
    while (n > 0) { int k = n < (int)sizeof(buf) ? n : (int)sizeof(buf); emit(o, buf, (size_t)k); n -= k; }
}

static size_t utf8_chars(const char *s, size_t n) {
    size_t c = 0;
    for (size_t i = 0; i < n; i++) if (((uint8_t)s[i] & 0xC0) != 0x80) c++;
    return c;
}

/* Bytes of the first `chars` characters of s (at most n bytes). */
static size_t utf8_prefix(const char *s, size_t n, size_t chars) {
    size_t i = 0;
    while (i < n && chars) {
        i++;
        while (i < n && ((uint8_t)s[i] & 0xC0) == 0x80) i++;
        chars--;
    }
    return i;
}

static void emit_field(sink_t *o, const char *s, size_t n, int width, bool left) {
    int len = (int)utf8_chars(s, n);
    if (!left) pad(o, ' ', width - len);
    emit(o, s, n);
    if (left) pad(o, ' ', width - len);
}

/* Integer with sign/prefix/precision/width handling. */
static void emit_int(sink_t *o, uint64_t v, bool neg, int base, bool upper, int width, int prec,
                     bool left, bool zero, bool plus, bool space, bool alt, bool is_signed) {
    char digits[72];
    int nd = 0;
    const char *set = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    uint64_t u = v;
    while (u) { digits[nd++] = set[u % (unsigned)base]; u /= (unsigned)base; }
    if (prec < 0) prec = 1;
    char prefix[3];
    int np = 0;
    if (is_signed) { if (neg) prefix[np++] = '-'; else if (plus) prefix[np++] = '+'; else if (space) prefix[np++] = ' '; }
    if (alt && base == 16 && v) { prefix[np++] = '0'; prefix[np++] = upper ? 'X' : 'x'; }
    int zeros = prec > nd ? prec - nd : 0;
    if (alt && base == 8 && v == 0 && prec == 0) zeros = 1;
    else if (alt && base == 8 && zeros == 0 && nd && digits[nd - 1] != '0') zeros = 1;
    int len = np + zeros + nd;
    bool use_zero_pad = zero && !left;
    if (!left && !use_zero_pad) pad(o, ' ', width - len);
    emit(o, prefix, (size_t)np);
    if (use_zero_pad) pad(o, '0', width - len);
    pad(o, '0', zeros);
    char rev[72];
    for (int i = 0; i < nd; i++) rev[i] = digits[nd - 1 - i];
    emit(o, rev, (size_t)nd);
    if (left) pad(o, ' ', width - len);
}

static void emit_float(sink_t *o, double v, char conv, int width, int prec, bool left, bool zero, bool plus, bool space, bool alt) {
    char spec[24];
    int p = 0;
    spec[p++] = '%';
    if (left) spec[p++] = '-';
    if (zero) spec[p++] = '0';
    if (plus) spec[p++] = '+';
    if (space) spec[p++] = ' ';
    if (alt) spec[p++] = '#';
    p += snprintf(spec + p, sizeof(spec) - (size_t)p, "%d", width);
    if (prec >= 0) p += snprintf(spec + p, sizeof(spec) - (size_t)p, ".%d", prec);
    spec[p++] = conv == 'a' || conv == 'A' ? (conv == 'a' ? 'g' : 'G') : conv;   /* no hex floats in our libc */
    spec[p] = 0;
    char small[128];
    int n = snprintf(small, sizeof(small), spec, v);
    if (n < (int)sizeof(small)) { emit(o, small, (size_t)n); return; }
    char *big = malloc((size_t)n + 1);
    if (!big) return;
    snprintf(big, (size_t)n + 1, spec, v);
    emit(o, big, (size_t)n);
    free(big);
}

int fmt_engine(sink_t *o, const char *fmt, bool wfmt, ms_va_list ap) {
    while (*fmt) {
        if (*fmt != '%') {
            const char *run = fmt;
            while (*fmt && *fmt != '%') fmt++;
            emit(o, run, (size_t)(fmt - run));
            continue;
        }
        const char *start = fmt++;
        bool left = false, zero = false, plus = false, space = false, alt = false;
        for (;; fmt++) {
            if (*fmt == '-') left = true;
            else if (*fmt == '0') zero = true;
            else if (*fmt == '+') plus = true;
            else if (*fmt == ' ') space = true;
            else if (*fmt == '#') alt = true;
            else break;
        }
        int width = 0, prec = -1;
        if (*fmt == '*') { width = va_arg(ap, int); if (width < 0) { left = true; width = -width; } fmt++; }
        else while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        if (*fmt == '.') {
            fmt++;
            prec = 0;
            if (*fmt == '*') { prec = va_arg(ap, int); fmt++; }
            else while (*fmt >= '0' && *fmt <= '9') prec = prec * 10 + (*fmt++ - '0');
        }
        /* size: 1 = char (hh), 2 = short, 4 = int (default), 8 = long long / pointer sized; wide marks %ls style */
        int size = 4;
        bool wide_arg = false, narrow_arg = false;
        for (;; fmt++) {
            if (*fmt == 'h') { if (size == 2) size = 1; else size = 2; narrow_arg = true; }
            else if (*fmt == 'l') { if (fmt[1] == 'l') { size = 8; fmt++; } wide_arg = true; }
            else if (*fmt == 'L') size = 8;
            else if (*fmt == 'w') wide_arg = true;
            else if (*fmt == 'z' || *fmt == 'j' || *fmt == 't') size = 8;
            else if (*fmt == 'I') {
                if (fmt[1] == '6' && fmt[2] == '4') { size = 8; fmt += 2; }
                else if (fmt[1] == '3' && fmt[2] == '2') { size = 4; fmt += 2; }
                else size = 8;
            } else break;
        }
        char conv = *fmt;
        if (!conv) { emit(o, start, (size_t)(fmt - start)); break; }
        fmt++;
        switch (conv) {
        case '%': emit(o, "%", 1); break;
        case 'd': case 'i': {
            int64_t v = size == 8 ? va_arg(ap, int64_t) : size == 2 ? (int16_t)va_arg(ap, int) : size == 1 ? (int8_t)va_arg(ap, int) : va_arg(ap, int);
            emit_int(o, v < 0 ? -(uint64_t)v : (uint64_t)v, v < 0, 10, false, width, prec, left, zero && prec < 0, plus, space, false, true);
            break;
        }
        case 'u': case 'x': case 'X': case 'o': {
            uint64_t v = size == 8 ? va_arg(ap, uint64_t) : size == 2 ? (uint16_t)va_arg(ap, unsigned) : size == 1 ? (uint8_t)va_arg(ap, unsigned) : va_arg(ap, unsigned);
            emit_int(o, v, false, conv == 'u' ? 10 : conv == 'o' ? 8 : 16, conv == 'X', width, prec, left, zero && prec < 0, false, false, alt, false);
            break;
        }
        case 'p': {
            uint64_t v = (uint64_t)(uintptr_t)va_arg(ap, void *);
            emit_int(o, v, false, 16, true, width, prec < 0 ? 16 : prec, left, false, false, false, false, false);
            break;
        }
        case 'c': case 'C': {
            bool wide = (conv == 'C') != wfmt;
            if (wide_arg) wide = true;
            if (narrow_arg) wide = false;
            uint32_t c = (uint32_t)va_arg(ap, int);
            char buf[4];
            size_t n;
            if (wide) { WCHAR w = (WCHAR)c; n = u16_to_u8(&w, 1, buf, 4); }
            else { buf[0] = (char)c; n = 1; }
            emit_field(o, buf, n, width, left);
            break;
        }
        case 's': case 'S': {
            bool wide = (conv == 'S') != wfmt;
            if (wide_arg) wide = true;
            if (narrow_arg) wide = false;
            const void *arg = va_arg(ap, const void *);
            char *tmp = NULL;
            const char *s;
            size_t n;
            if (!arg) { s = "(null)"; n = 6; }
            else if (wide) {
                const WCHAR *w = arg;
                size_t wl = 0;
                while ((prec < 0 || (int)wl < prec) && w[wl]) wl++;
                n = u16_to_u8(w, (ptrdiff_t)wl, NULL, 0);
                tmp = malloc(n + 1);
                if (tmp) u16_to_u8(w, (ptrdiff_t)wl, tmp, n);
                else n = 0;
                s = tmp;
            } else {
                s = arg;
                n = strlen(s);
                if (prec >= 0) n = utf8_prefix(s, n, (size_t)prec);
            }
            emit_field(o, s ? s : "", n, width, left);
            free(tmp);
            break;
        }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': case 'a': case 'A':
            emit_float(o, va_arg(ap, double), conv, width, prec, left, zero, plus, space, alt);
            break;
        case 'n': {
            int *p = va_arg(ap, int *);
            if (p) *p = (int)o->count;
            break;
        }
        default:
            emit(o, start, (size_t)(fmt - start));
        }
    }
    return o->failed ? -1 : (int)o->count;
}

/* ---- scanf ---- */
struct scan_src { int (*get)(void *); void (*unget)(void *, int); void *ctx; };

static bool is_space(int c) { return c == ' ' || (c >= 9 && c <= 13); }
static int digit_val(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return 99;
}

int scan_engine(int (*get)(void *), void (*unget)(void *, int), void *ctx, const char *fmt, ms_va_list ap) {
    int assigned = 0, consumed = 0;
    bool any_input_failure = false;
    int c;
#define GET() (c = get(ctx), consumed += c >= 0, c)
#define UNGET() do { if (c >= 0) { unget(ctx, c); consumed--; } } while (0)
    for (; *fmt; fmt++) {
        if (is_space(*fmt)) {
            do { GET(); } while (c >= 0 && is_space(c));
            UNGET();
            continue;
        }
        if (*fmt != '%') {
            GET();
            if (c != (uint8_t)*fmt) { UNGET(); goto done; }
            continue;
        }
        fmt++;
        bool suppress = false;
        if (*fmt == '*') { suppress = true; fmt++; }
        int width = 0;
        while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        int size = 4;
        bool wide_target = false;
        for (;; fmt++) {
            if (*fmt == 'h') size = size == 2 ? 1 : 2;
            else if (*fmt == 'l') { if (fmt[1] == 'l') { size = 8; fmt++; } else { size = 4; wide_target = true; } }
            else if (*fmt == 'L') size = 8;
            else if (*fmt == 'z' || *fmt == 'j' || *fmt == 't') size = 8;
            else if (*fmt == 'I' && fmt[1] == '6' && fmt[2] == '4') { size = 8; fmt += 2; }
            else if (*fmt == 'I') size = 8;
            else break;
        }
        char conv = *fmt;
        if (!conv) break;
        if (conv == '%') { do { GET(); } while (c >= 0 && is_space(c)); if (c != '%') { UNGET(); goto done; } continue; }
        if (conv == 'n') { if (!suppress) { int *p = va_arg(ap, int *); *p = consumed; } continue; }
        if (conv != 'c' && conv != '[') { do { GET(); } while (c >= 0 && is_space(c)); UNGET(); }
        if (width == 0) width = 0x7FFFFFFF;

        if (conv == 'd' || conv == 'i' || conv == 'u' || conv == 'o' || conv == 'x' || conv == 'X' || conv == 'p') {
            int base = conv == 'o' ? 8 : (conv == 'x' || conv == 'X' || conv == 'p') ? 16 : conv == 'i' ? 0 : 10;
            bool neg = false;
            int n = 0;
            uint64_t v = 0;
            bool got = false;
            GET();
            if ((c == '-' || c == '+') && n < width) { neg = c == '-'; n++; GET(); }
            if (c == '0' && n < width && (base == 0 || base == 16)) {
                n++;
                GET();
                if ((c == 'x' || c == 'X') && n < width) { base = 16; n++; GET(); }
                else { if (base == 0) base = 8; got = true; }
            }
            if (base == 0) base = 10;
            while (c >= 0 && n < width && digit_val(c) < base) { v = v * (unsigned)base + (unsigned)digit_val(c); got = true; n++; GET(); }
            UNGET();
            if (!got) { if (consumed == 0 && c < 0) any_input_failure = true; goto done; }
            if (neg) v = -v;
            if (!suppress) {
                void *p = va_arg(ap, void *);
                if (conv == 'p') *(uint64_t *)p = v;
                else if (size == 8) *(uint64_t *)p = v;
                else if (size == 2) *(uint16_t *)p = (uint16_t)v;
                else if (size == 1) *(uint8_t *)p = (uint8_t)v;
                else *(uint32_t *)p = (uint32_t)v;
                assigned++;
            }
        } else if (conv == 'f' || conv == 'e' || conv == 'g' || conv == 'E' || conv == 'G' || conv == 'a' || conv == 'A') {
            char buf[512];
            int n = 0;
            bool seen_digit = false, seen_dot = false, seen_exp = false;
            GET();
            while (c >= 0 && n < width && n < (int)sizeof(buf) - 1) {
                if ((c == '+' || c == '-') && (n == 0 || buf[n - 1] == 'e' || buf[n - 1] == 'E')) buf[n++] = (char)c;
                else if (c >= '0' && c <= '9') { seen_digit = true; buf[n++] = (char)c; }
                else if (c == '.' && !seen_dot && !seen_exp) { seen_dot = true; buf[n++] = '.'; }
                else if ((c == 'e' || c == 'E') && seen_digit && !seen_exp) { seen_exp = true; buf[n++] = (char)c; }
                else if (!seen_digit && (c == 'i' || c == 'I' || c == 'n' || c == 'N' || c == 'a' || c == 'A' || c == 'f' || c == 'F' || c == 't' || c == 'T' || c == 'y' || c == 'Y')) { buf[n++] = (char)c; seen_digit = true; }
                else break;
                GET();
            }
            UNGET();
            buf[n] = 0;
            if (!seen_digit) { if (n == 0 && c < 0) any_input_failure = true; goto done; }
            double d = crt_strtod(buf, NULL);
            if (!suppress) {
                void *p = va_arg(ap, void *);
                if (size == 8 || wide_target) *(double *)p = d; else *(float *)p = (float)d;
                assigned++;
            }
        } else if (conv == 's') {
            int n = 0;
            char *dst = suppress ? NULL : va_arg(ap, char *);
            WCHAR *wdst = (wide_target && dst) ? (WCHAR *)dst : NULL;
            GET();
            if (c < 0) { any_input_failure = true; goto done; }
            while (c >= 0 && !is_space(c) && n < width) {
                if (wdst) { char ch = (char)c; u8_to_u16(&ch, 1, wdst + n, 1); }   /* ASCII only */
                else if (dst) dst[n] = (char)c;
                n++;
                GET();
            }
            UNGET();
            if (wdst) wdst[n] = 0; else if (dst) dst[n] = 0;
            if (!suppress) assigned++;
        } else if (conv == 'c') {
            int n = width == 0x7FFFFFFF ? 1 : width;
            char *dst = suppress ? NULL : va_arg(ap, char *);
            for (int i = 0; i < n; i++) {
                GET();
                if (c < 0) { if (i == 0) any_input_failure = true; goto done; }
                if (dst) dst[i] = (char)c;
            }
            if (!suppress) assigned++;
        } else if (conv == '[') {
            fmt++;
            bool invert = *fmt == '^';
            if (invert) fmt++;
            const char *set = fmt;
            if (*fmt == ']') fmt++;
            while (*fmt && *fmt != ']') fmt++;
            size_t setlen = (size_t)(fmt - set);
            char *dst = suppress ? NULL : va_arg(ap, char *);
            int n = 0;
            GET();
            while (c >= 0 && n < width) {
                bool in = false;
                for (size_t i = 0; i < setlen; i++) {
                    if (i + 2 < setlen && set[i + 1] == '-') { if (c >= (uint8_t)set[i] && c <= (uint8_t)set[i + 2]) in = true; i += 2; }
                    else if (c == (uint8_t)set[i]) in = true;
                }
                if (in == invert) break;
                if (dst) dst[n] = (char)c;
                n++;
                GET();
            }
            UNGET();
            if (!n) { if (c < 0 && assigned == 0) any_input_failure = true; goto done; }
            if (dst) dst[n] = 0;
            if (!suppress) assigned++;
        } else goto done;
    }
done:
    if (assigned == 0 && any_input_failure) return -1;
    return assigned;
#undef GET
#undef UNGET
}
