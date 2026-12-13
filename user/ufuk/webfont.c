/* Browser text: the web.pzf atlas holds several faces and sizes of Noto Sans and DejaVu Sans Mono.
 * Advances are kept in 1/16 px so a line of small text keeps its true width. */
#include "ufuk.h"
#include "util.h"
#include <prizma.h>

struct __attribute__((packed)) rec { uint32_t offset; int8_t left, top; uint8_t w, h; uint16_t adv; };
struct fontinfo { uint8_t face, size, ascent, descent; };

/* The atlas points into the file itself (mapped and shared with every other browser process). */
static struct {
    int nfonts, nglyphs;
    const uint32_t *cps;
    const struct fontinfo *fonts;
    const struct rec *records;
    const uint8_t *masks;
} F;

bool webfont_load(void) {
    if (F.records) return true;
    size_t n;
    const uint8_t *data = atlas_load("Sistem:/Yazı Tipleri/web.pzf", 4 * 1024 * 1024, &n);
    if (!data || n < 16 || memcmp(data, "PZW2", 4)) return false;
    uint32_t nfonts, nglyphs, mask_len;
    memcpy(&nfonts, data + 4, 4);
    memcpy(&nglyphs, data + 8, 4);
    memcpy(&mask_len, data + 12, 4);
    size_t head = 16 + (size_t)nglyphs * 4 + (size_t)nfonts * sizeof(struct fontinfo);
    size_t table = (size_t)nfonts * nglyphs * sizeof(struct rec);
    if (!nfonts || !nglyphs || nfonts > 256 || nglyphs > 4096 || head + table + mask_len != n) return false;
    const struct rec *records = (const struct rec *)(data + head);
    /* Offsets come from a file: check them once instead of on every glyph. */
    for (size_t i = 0; i < (size_t)nfonts * nglyphs; i++)
        if ((uint64_t)records[i].offset + (uint32_t)records[i].w * records[i].h > mask_len) return false;
    F.nfonts = (int)nfonts;
    F.nglyphs = (int)nglyphs;
    F.cps = (const uint32_t *)(data + 16);
    F.fonts = (const struct fontinfo *)(data + 16 + (size_t)nglyphs * 4);
    F.masks = data + head + table;
    F.records = records;
    return true;
}

int webfont_pick(int face, float px) {
    int best = -1;
    float best_d = 1e9f;
    for (int i = 0; i < F.nfonts; i++) {
        if (F.fonts[i].face != face) continue;
        float d = (float)F.fonts[i].size - px;
        if (d < 0) d = -d * 1.05f; /* on a tie prefer the larger size: it reads better than a cramped one */
        if (d < best_d) { best_d = d; best = i; }
    }
    return best;
}
int webfont_ascent(int f) { return f < 0 ? 12 : F.fonts[f].ascent; }
int webfont_descent(int f) { return f < 0 ? 4 : F.fonts[f].descent; }
int webfont_size(int f) { return f < 0 ? 16 : F.fonts[f].size; }

/* Index of the glyph for cp: -1 draws nothing, unknown characters become '?'. */
static int glyph_index(uint32_t cp) {
    if (cp >= 32 && cp <= 126) return (int)cp - 32;
    if (cp < 32 || cp == 0xad || (cp >= 0x200b && cp <= 0x200f) || cp == 0xfeff || cp == 0x2028) return -1;
    int lo = 95, hi = F.nglyphs - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (F.cps[mid] == cp) return mid;
        if (F.cps[mid] < cp) lo = mid + 1; else hi = mid - 1;
    }
    return '?' - 32;
}

int webfont_advance(int f, uint32_t cp) {
    if (f < 0 || !F.records) return 8 * 16;
    int g = glyph_index(cp);
    return g < 0 ? 0 : F.records[f * F.nglyphs + g].adv;
}

int webfont_width16(int f, const char *s, size_t n) {
    const char *end = s + n;
    int sum = 0;
    while (s < end) {
        uint32_t cp = utf8_next(&s);
        if (!cp) break;
        sum += webfont_advance(f, cp);
    }
    return sum;
}

int webfont_width(int f, const char *s, size_t n) { return (webfont_width16(f, s, n) + 15) >> 4; }

int webfont_draw(Canvas c, int x, int baseline, int f, Color color, const char *s, size_t n) {
    if (f < 0 || !F.records) return 0;
    const char *end = s + n;
    int acc = 0;
    while (s < end) {
        uint32_t cp = utf8_next(&s);
        if (!cp) break;
        int g = glyph_index(cp);
        if (g < 0) continue;
        const struct rec *r = &F.records[f * F.nglyphs + g];
        int px = x + ((acc + 8) >> 4);
        if (r->w && px - 40 < c.clip.x + c.clip.w && px + 64 > c.clip.x)
            alpha_mask(c, BOX(px + r->left, baseline + r->top, r->w, r->h), F.masks + r->offset, r->w, color);
        acc += r->adv;
    }
    return (acc + 15) >> 4;
}
