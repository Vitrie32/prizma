/* UTF-8 <-> UTF-16 conversion. Windows programs see UTF-16; Prizma speaks UTF-8. */
#include "win.h"

size_t wlen(const WCHAR *w) {
    size_t n = 0;
    while (w[n]) n++;
    return n;
}

/* Converts wl UTF-16 units (-1: up to and including the terminating NUL). Returns the bytes
 * the full result needs; writes at most cap of them. Unpaired surrogates become U+FFFD. */
size_t u16_to_u8(const WCHAR *w, ptrdiff_t wl, char *out, size_t cap) {
    if (wl < 0) wl = (ptrdiff_t)wlen(w) + 1;
    size_t n = 0;
    for (ptrdiff_t i = 0; i < wl; i++) {
        uint32_t c = w[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < wl && w[i + 1] >= 0xDC00 && w[i + 1] < 0xE000) {
            c = 0x10000 + ((c - 0xD800) << 10) + (w[i + 1] - 0xDC00);
            i++;
        } else if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;
        uint8_t b[4];
        size_t k;
        if (c < 0x80) { b[0] = (uint8_t)c; k = 1; }
        else if (c < 0x800) { b[0] = 0xC0 | c >> 6; b[1] = 0x80 | (c & 63); k = 2; }
        else if (c < 0x10000) { b[0] = 0xE0 | c >> 12; b[1] = 0x80 | (c >> 6 & 63); b[2] = 0x80 | (c & 63); k = 3; }
        else { b[0] = 0xF0 | c >> 18; b[1] = 0x80 | (c >> 12 & 63); b[2] = 0x80 | (c >> 6 & 63); b[3] = 0x80 | (c & 63); k = 4; }
        for (size_t j = 0; j < k; j++, n++) if (out && n < cap) out[n] = (char)b[j];
    }
    return n;
}

size_t u8_to_u16(const char *s, ptrdiff_t sl, WCHAR *out, size_t cap) {
    if (sl < 0) sl = (ptrdiff_t)strlen(s) + 1;
    size_t n = 0;
    for (ptrdiff_t i = 0; i < sl;) {
        uint32_t c = (uint8_t)s[i];
        int extra = c < 0x80 ? 0 : c < 0xC2 ? -1 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : c < 0xF5 ? 3 : -1;
        if (extra <= 0) {
            i++;
            if (extra < 0) c = 0xFFFD;
        } else {
            c &= 0x3F >> extra;
            int k = 1;
            for (; k <= extra && i + k < sl; k++) {
                if (((uint8_t)s[i + k] & 0xC0) != 0x80) break;
                c = c << 6 | ((uint8_t)s[i + k] & 63);
            }
            if (k <= extra) c = 0xFFFD;     /* truncated or malformed: drop what was read */
            i += k;
        }
        if (c >= 0x10000) {
            c -= 0x10000;
            if (out && n < cap) out[n] = (WCHAR)(0xD800 + (c >> 10));
            n++;
            c = 0xDC00 + (c & 0x3FF);
        }
        if (out && n < cap) out[n] = (WCHAR)c;
        n++;
    }
    return n;
}

char *w_to_u8_dup(const WCHAR *w) {
    size_t n = u16_to_u8(w, -1, NULL, 0);
    char *p = malloc(n);
    if (p) u16_to_u8(w, -1, p, n);
    return p;
}

WCHAR *u8_to_w_dup(const char *s) {
    size_t n = u8_to_u16(s, -1, NULL, 0);
    WCHAR *p = malloc(n * 2);
    if (p) u8_to_u16(s, -1, p, n);
    return p;
}
