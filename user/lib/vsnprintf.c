/* vsnprintf and snprintf for user programs: the kernel's formatter (kernel/src/lib/printf.c,
 * built here under the name __vsnprintf_basic) handles the integer, string and pointer
 * conversions; this file adds %f %e %g (with flags - + space # 0, width and precision) and the
 * '+' / ' ' flags for %d. The kernel keeps its own float-free copy. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int __vsnprintf_basic(char *buf, size_t size, const char *fmt, va_list ap);
int __snprintf_basic(char *buf, size_t size, const char *fmt, ...);

struct sink { char *buf; size_t size, len; };

static void emit(struct sink *s, const char *p, size_t n) {
    for (size_t i = 0; i < n; i++, s->len++)
        if (s->len + 1 < s->size) s->buf[s->len] = p[i];
}

static void emit_fill(struct sink *s, char c, int n) {
    while (n-- > 0) emit(s, &c, 1);
}

/* sign (0 or one char), body, then padding as flags ask: zeros go between sign and body. */
static void emit_padded(struct sink *s, char sign, const char *body, size_t n, int width, bool left, bool zero) {
    int fill = width - (int)n - (sign ? 1 : 0);
    if (!left && !zero) emit_fill(s, ' ', fill);
    if (sign) emit(s, &sign, 1);
    if (!left && zero) emit_fill(s, '0', fill);
    emit(s, body, n);
    if (left) emit_fill(s, ' ', fill);
}

/* ---- exact decimal expansion of a double ---- */

/* Big numbers in base 1e9, least significant limb first. Doubles need at most 85 limbs. */
#define LIMB_BASE 1000000000u
#define MAX_LIMBS 96
#define MAX_DIGITS (MAX_LIMBS * 9)
#define MAX_PREC 1000

static int mul_small(uint32_t *limbs, int n, uint32_t factor) {
    uint64_t carry = 0;
    for (int i = 0; i < n; i++) {
        uint64_t v = (uint64_t)limbs[i] * factor + carry;
        limbs[i] = (uint32_t)(v % LIMB_BASE);
        carry = v / LIMB_BASE;
    }
    while (carry) { limbs[n++] = (uint32_t)(carry % LIMB_BASE); carry /= LIMB_BASE; }
    return n;
}

/* x > 0 and finite. Writes the exact digits of x (no leading zeros) and sets *point so that
 * x = 0.DIGITS * 10^point. Returns the digit count. */
static int exact_digits(double x, char *digs, int *point) {
    uint64_t bits;
    memcpy(&bits, &x, sizeof(bits));
    int e = (int)(bits >> 52 & 0x7ff);
    uint64_t mant = bits & ((1ULL << 52) - 1);
    if (e) mant |= 1ULL << 52; else e = 1;
    e -= 1075;

    uint32_t limbs[MAX_LIMBS];
    int n = 0;
    for (uint64_t m = mant; m; m /= LIMB_BASE) limbs[n++] = (uint32_t)(m % LIMB_BASE);
    int scale = 0; /* the value is the integer in limbs divided by 10^scale */
    if (e >= 0) {
        for (; e > 0; e -= e > 29 ? 29 : e) n = mul_small(limbs, n, 1u << (e > 29 ? 29 : e));
    } else {
        scale = -e;
        for (int k = scale; k > 0;) {
            int step = k > 13 ? 13 : k;
            uint32_t f = 1;
            while (step--) f *= 5, k--;
            n = mul_small(limbs, n, f);
        }
    }

    int nd = 0;
    char text[MAX_DIGITS + 1];
    int len = 0;
    len += __snprintf_basic(text + len, sizeof(text) - len, "%u", limbs[n - 1]);
    for (int i = n - 2; i >= 0; i--) len += __snprintf_basic(text + len, sizeof(text) - len, "%09u", limbs[i]);
    *point = len - scale;
    for (nd = len; nd > 1 && text[nd - 1] == '0'; nd--) {}
    memcpy(digs, text, nd);
    return nd;
}

/* Keep `keep` significant digits, rounding half to even on the exact value. May leave nd == 0
 * (the value rounded to zero). */
static void round_digits(char *digs, int *nd, int *point, int keep) {
    if (keep >= *nd) return;
    if (keep < 0) { *nd = 0; return; }
    int d = digs[keep] - '0';
    bool rest = false;
    for (int i = keep + 1; i < *nd; i++) rest |= digs[i] != '0';
    bool up = d > 5 || (d == 5 && (rest || (keep > 0 && (digs[keep - 1] - '0') % 2)));
    *nd = keep;
    if (up) {
        int i = keep - 1;
        while (i >= 0 && digs[i] == '9') i--;
        if (i < 0) { digs[0] = '1'; *nd = 1; (*point)++; }
        else { digs[i]++; *nd = i + 1; }
    }
    while (*nd > 0 && digs[*nd - 1] == '0') (*nd)--;
}

/* ---- conversions ---- */

static char digit_at(const char *digs, int nd, int i) { return i >= 0 && i < nd ? digs[i] : '0'; }

static size_t format_fixed(char *out, char *digs, int nd, int point, int prec, bool alt) {
    round_digits(digs, &nd, &point, point + prec);
    size_t n = 0;
    if (nd == 0 || point <= 0) out[n++] = '0';
    else for (int i = 0; i < point; i++) out[n++] = digit_at(digs, nd, i);
    if (prec > 0 || alt) out[n++] = '.';
    for (int i = 0; i < prec; i++) out[n++] = nd ? digit_at(digs, nd, point + i) : '0';
    return n;
}

static size_t format_exp(char *out, char *digs, int nd, int point, int prec, bool alt, char e_char) {
    round_digits(digs, &nd, &point, prec + 1);
    int exp = nd ? point - 1 : 0;
    size_t n = 0;
    out[n++] = digit_at(digs, nd, 0);
    if (prec > 0 || alt) out[n++] = '.';
    for (int i = 1; i <= prec; i++) out[n++] = digit_at(digs, nd, i);
    out[n++] = e_char;
    out[n++] = exp < 0 ? '-' : '+';
    if (exp < 0) exp = -exp;
    if (exp >= 100) out[n++] = '0' + exp / 100;
    out[n++] = '0' + exp / 10 % 10;
    out[n++] = '0' + exp % 10;
    return n;
}

static void format_float(struct sink *s, double v, char conv, int width, int prec, bool left, bool zero,
                         bool plus, bool space, bool alt) {
    char sign = signbit(v) ? '-' : plus ? '+' : space ? ' ' : 0;
    bool upper = conv == 'F' || conv == 'E' || conv == 'G';
    if (isnan(v) || isinf(v)) {
        const char *text = isnan(v) ? (upper ? "NAN" : "nan") : (upper ? "INF" : "inf");
        emit_padded(s, isnan(v) ? (plus ? '+' : space ? ' ' : 0) : sign, text, 3, width, left, false);
        return;
    }
    if (prec < 0) prec = 6;
    if (prec > MAX_PREC) prec = MAX_PREC;
    char digs[MAX_DIGITS + 1], out[MAX_DIGITS + MAX_PREC + 16];
    int nd = 0, point = 0;
    if (v != 0) nd = exact_digits(fabs(v), digs, &point);
    char kind = conv | 0x20;
    size_t n;
    if (kind == 'g') {
        int p = prec == 0 ? 1 : prec;
        char probe[MAX_DIGITS + 1];
        int pnd = nd, ppoint = point;
        memcpy(probe, digs, nd);
        round_digits(probe, &pnd, &ppoint, p);
        int x = pnd ? ppoint - 1 : 0;
        if (x < -4 || x >= p) {
            n = format_exp(out, digs, nd, point, p - 1, alt, upper ? 'E' : 'e');
            if (!alt) { /* drop trailing zeros of the mantissa */
                size_t e = 0;
                while (out[e] != 'e' && out[e] != 'E') e++;
                size_t m = e;
                while (m > 0 && out[m - 1] == '0') m--;
                if (m > 0 && out[m - 1] == '.') m--;
                memmove(out + m, out + e, n - e);
                n -= e - m;
            }
        } else {
            n = format_fixed(out, digs, nd, point, p - 1 - x, alt);
            if (!alt && memchr(out, '.', n)) {
                while (out[n - 1] == '0') n--;
                if (out[n - 1] == '.') n--;
            }
        }
    } else if (kind == 'e') {
        n = format_exp(out, digs, nd, point, prec, alt, upper ? 'E' : 'e');
    } else {
        n = format_fixed(out, digs, nd, point, prec, alt);
    }
    emit_padded(s, sign, out, n, width, left, zero);
}

/* ---- the formatter ---- */

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap) {
    struct sink s = { buf, size, 0 };
    while (*fmt) {
        if (*fmt != '%') {
            const char *run = fmt;
            while (*fmt && *fmt != '%') fmt++;
            emit(&s, run, (size_t)(fmt - run));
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
        if (*fmt == '*') {
            width = va_arg(ap, int);
            if (width < 0) { left = true; width = -width; }
            fmt++;
        } else while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        if (*fmt == '.') {
            fmt++;
            prec = 0;
            if (*fmt == '*') { prec = va_arg(ap, int); fmt++; }
            else while (*fmt >= '0' && *fmt <= '9') prec = prec * 10 + (*fmt++ - '0');
        }
        char length[3] = "";
        int nlen = 0, lng = 0;
        for (; (*fmt == 'l' || *fmt == 'h' || *fmt == 'z' || *fmt == 'j' || *fmt == 't' || *fmt == 'L') && nlen < 2; fmt++) {
            if (*fmt != 'L') length[nlen++] = *fmt == 'j' || *fmt == 't' ? 'z' : *fmt;
            if (*fmt == 'l' || *fmt == 'z' || *fmt == 'j' || *fmt == 't') lng = 1;
        }
        char conv = *fmt;
        if (!conv) { emit(&s, start, (size_t)(fmt - start)); break; }
        fmt++;

        switch (conv) {
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
            format_float(&s, va_arg(ap, double), conv, width, prec, left, zero, plus, space, alt);
            continue;
        case '%':
            emit(&s, "%", 1);
            continue;
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'p': case 's': case 'c':
            break;
        default:
            emit(&s, start, (size_t)(fmt - start));
            continue;
        }

        /* Hand one conversion to the basic formatter, with '*' already resolved. The argument
         * travels as one 64-bit value: the basic formatter reads the low half for plain int. */
        uint64_t arg;
        if (conv == 'd' || conv == 'i') arg = lng ? (uint64_t)va_arg(ap, int64_t) : (uint64_t)(int64_t)va_arg(ap, int);
        else if (conv == 's' || conv == 'p') arg = (uintptr_t)va_arg(ap, void *);
        else if (conv == 'c') arg = (uint64_t)va_arg(ap, int);
        else arg = lng ? va_arg(ap, uint64_t) : va_arg(ap, unsigned);

        char piece[40], out[64], *text = out, *heap = NULL;
        int p = 0;
        piece[p++] = '%';
        if ((plus || space) && (conv == 'd' || conv == 'i')) {
            /* The basic formatter has no '+' or ' ': print the magnitude and pad here. */
            int64_t v = lng ? (int64_t)arg : (int32_t)arg;
            char sign = v < 0 ? '-' : plus ? '+' : ' ';
            int n = __snprintf_basic(out, sizeof(out), "%lu", v < 0 ? -(uint64_t)v : (uint64_t)v);
            emit_padded(&s, sign, out, (size_t)n, width, left, zero);
            continue;
        }
        if (left) piece[p++] = '-';
        if (zero) piece[p++] = '0';
        if (width) p += __snprintf_basic(piece + p, sizeof(piece) - p, "%d", width);
        if (prec >= 0) p += __snprintf_basic(piece + p, sizeof(piece) - p, ".%d", prec);
        for (int i = 0; i < nlen; i++) piece[p++] = length[i];
        piece[p++] = conv;
        piece[p] = 0;
        int n = __snprintf_basic(out, sizeof(out), piece, arg);
        if (n >= (int)sizeof(out)) {
            heap = malloc((size_t)n + 1);
            if (heap) {
                __snprintf_basic(heap, (size_t)n + 1, piece, arg);
                text = heap;
            } else n = (int)sizeof(out) - 1;
        }
        emit(&s, text, (size_t)n);
        free(heap);
    }
    if (size) buf[s.len < size ? s.len : size - 1] = 0;
    return (int)s.len;
}

int snprintf(char *buf, size_t size, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}
