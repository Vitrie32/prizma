#include <prizma/lib.h>

/* Minimal vsnprintf: %d %i %u %x %X %o %p %s %c %%, flags '-' '0', width, precision for %s,
 * length modifiers hh h l ll z. Always NUL-terminates when size > 0. Returns the full length. */

struct out { char *buf; size_t size, len; };

static void put(struct out *o, char c) {
    if (o->len + 1 < o->size) o->buf[o->len] = c;
    o->len++;
}

static void put_padded(struct out *o, const char *s, size_t n, int width, bool left, char pad) {
    int fill = width > (int)n ? width - (int)n : 0;
    if (!left) while (fill--) put(o, pad);
    for (size_t i = 0; i < n; i++) put(o, s[i]);
    if (left) while (fill-- > 0) put(o, ' ');
}

int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap) {
    struct out o = { buf, size, 0 };
    for (; *fmt; fmt++) {
        if (*fmt != '%') { put(&o, *fmt); continue; }
        fmt++;
        bool left = false; char pad = ' ';
        for (;; fmt++) {
            if (*fmt == '-') left = true;
            else if (*fmt == '0') pad = '0';
            else break;
        }
        int width = 0, prec = -1;
        if (*fmt == '*') { width = va_arg(ap, int); fmt++; }
        else while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        if (*fmt == '.') {
            fmt++; prec = 0;
            if (*fmt == '*') { prec = va_arg(ap, int); fmt++; }
            else while (*fmt >= '0' && *fmt <= '9') prec = prec * 10 + (*fmt++ - '0');
        }
        int lng = 0; /* -2 hh, -1 h, 0 int, 1 long, 2 long long/size_t */
        for (;; fmt++) {
            if (*fmt == 'l') lng++;
            else if (*fmt == 'z') lng = 2;
            else if (*fmt == 'h') lng--;
            else break;
        }
        char tmp[24];
        switch (*fmt) {
        case 'd': case 'i': {
            int64_t v = lng >= 1 ? va_arg(ap, int64_t) : va_arg(ap, int);
            if (lng == -1) v = (int16_t)v; else if (lng <= -2) v = (int8_t)v;
            bool neg = v < 0;
            uint64_t u = neg ? -(uint64_t)v : (uint64_t)v;
            int i = sizeof(tmp);
            do tmp[--i] = '0' + u % 10; while (u /= 10);
            if (neg) {
                if (pad == '0' && !left) { put(&o, '-'); width = width ? width - 1 : 0; }
                else tmp[--i] = '-';
            }
            put_padded(&o, tmp + i, sizeof(tmp) - i, width, left, pad);
            break;
        }
        case 'u': case 'x': case 'X': case 'o': case 'p': {
            uint64_t u;
            unsigned base = *fmt == 'u' ? 10 : *fmt == 'o' ? 8 : 16;
            if (*fmt == 'p') { u = (uint64_t)va_arg(ap, void *); put(&o, '0'); put(&o, 'x'); width = 16; pad = '0'; }
            else u = lng >= 1 ? va_arg(ap, uint64_t) : va_arg(ap, unsigned);
            if (*fmt != 'p') { if (lng == -1) u = (uint16_t)u; else if (lng <= -2) u = (uint8_t)u; }
            const char *digits = *fmt == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            int i = sizeof(tmp);
            do tmp[--i] = digits[u % base]; while (u /= base);
            put_padded(&o, tmp + i, sizeof(tmp) - i, width, left, pad);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s) s = "(null)";
            size_t n = 0;
            while (s[n] && (prec < 0 || (int)n < prec)) n++;
            put_padded(&o, s, n, width, left, ' ');
            break;
        }
        case 'c': tmp[0] = (char)va_arg(ap, int); put_padded(&o, tmp, 1, width, left, ' '); break;
        case '%': put(&o, '%'); break;
        case '\0': fmt--; break;
        default: put(&o, '%'); put(&o, *fmt); break;
        }
    }
    if (size) buf[o.len < size ? o.len : size - 1] = 0;
    return (int)o.len;
}

int snprintf(char *buf, size_t size, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return n;
}
