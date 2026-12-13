#include "pack.h"
#include <stdlib.h>
#include <string.h>

/* Interface pixels are mostly flat colour and a few shades of anti-aliasing, so each tile is a
 * palette plus run lengths. A tile starts with its palette size n (1..PALETTE) and n colours of
 * three bytes; then one token per run: an index below 128 is a single pixel, 0x80|index is a run
 * whose length minus 3 follows as a little-endian base-128 number (top bit = more bytes).
 * Tiles with more colours than a palette holds (photos, gradients) are n = 0 and raw 24-bit pixels. */
enum { TILE = 32, PALETTE = 128, RUN_MIN = 3, TILE_MAX = 1 + 3 * TILE * TILE };

typedef struct { uint8_t index[TILE * TILE]; Color colors[PALETTE]; uint8_t slot[256]; int count; } Palette;

static unsigned hash(Color c) { return (c * 0x9e3779b1u) >> 24; }

/* Fills pal with the tile's colours; false if there are too many. */
static bool indexed(Palette *pal, Canvas src, Rect t) {
    memset(pal->slot, 0, sizeof(pal->slot));
    pal->count = 0;
    Color last = 0;
    int last_index = -1, n = 0;
    for (int y = 0; y < t.h; y++) {
        const Color *row = src.pixels + (t.y + y) * src.stride + t.x;
        for (int x = 0; x < t.w; x++) {
            Color c = row[x] & 0xffffff;
            if (last_index < 0 || c != last) {
                unsigned s = hash(c);
                while (pal->slot[s] && pal->colors[pal->slot[s] - 1] != c) s = (s + 1) & 255;
                if (!pal->slot[s]) {
                    if (pal->count == PALETTE) return false;
                    pal->colors[pal->count++] = c;
                    pal->slot[s] = (uint8_t)pal->count;
                }
                last = c;
                last_index = pal->slot[s] - 1;
            }
            pal->index[n++] = (uint8_t)last_index;
        }
    }
    return true;
}

static uint8_t *put_color(uint8_t *out, Color c) {
    *out++ = (uint8_t)c; *out++ = (uint8_t)(c >> 8); *out++ = (uint8_t)(c >> 16);
    return out;
}

/* Writes one tile to out (TILE_MAX bytes are enough) and returns its length. */
static size_t encode(uint8_t *out, Palette *pal, Canvas src, Rect t) {
    uint8_t *start = out;
    if (!indexed(pal, src, t)) {
        *out++ = 0;
        for (int y = 0; y < t.h; y++)
            for (int x = 0; x < t.w; x++) out = put_color(out, src.pixels[(t.y + y) * src.stride + t.x + x]);
        return out - start;
    }
    *out++ = (uint8_t)pal->count;
    for (int i = 0; i < pal->count; i++) out = put_color(out, pal->colors[i]);
    int total = t.w * t.h;
    for (int i = 0; i < total;) {
        int run = 1;
        while (i + run < total && pal->index[i + run] == pal->index[i]) run++;
        if (run < RUN_MIN) { *out++ = pal->index[i]; i++; continue; }
        *out++ = 0x80 | pal->index[i];
        for (unsigned v = run - RUN_MIN;; v >>= 7) {
            *out++ = (uint8_t)(v & 127) | (v > 127 ? 0x80 : 0);
            if (v <= 127) break;
        }
        i += run;
    }
    return out - start;
}

static Rect tile_rect(int w, int h, int tx, int ty) {
    return BOX(tx * TILE, ty * TILE, min_i(TILE, w - tx * TILE), min_i(TILE, h - ty * TILE));
}

bool pack_image(Packed *p, Canvas src) {
    int columns = (src.w + TILE - 1) / TILE, rows = (src.h + TILE - 1) / TILE, tiles = columns * rows;
    static Palette pal;
    uint8_t out[TILE_MAX];
    /* Two passes, so the result is one exactly sized block: the heap never gives memory back. */
    size_t size = 0;
    for (int i = 0; i < tiles; i++)
        size += encode(out, &pal, src, tile_rect(src.w, src.h, i % columns, i / columns));
    size_t head = (size_t)(tiles + 1) * sizeof(uint32_t);
    if (head + size > UINT32_MAX) return false;
    uint32_t *offset = malloc(head + size);
    if (!offset) return false;
    uint8_t *data = (uint8_t *)offset + head;
    size_t at = 0;
    for (int i = 0; i < tiles; i++) {
        offset[i] = (uint32_t)at;
        at += encode(data + at, &pal, src, tile_rect(src.w, src.h, i % columns, i / columns));
    }
    offset[tiles] = (uint32_t)at;
    *p = (Packed){src.w, src.h, columns, (uint32_t)(head + size), offset, data};
    return true;
}

void pack_free(Packed *p) {
    free((void *)p->offset);
    *p = (Packed){0};
}

static void decode(Color *out, const uint8_t *in, int count) {
    int n = *in++;
    if (!n) {
        for (int i = 0; i < count; i++, in += 3) out[i] = in[0] | in[1] << 8 | in[2] << 16;
        return;
    }
    Color colors[PALETTE];
    for (int i = 0; i < n; i++, in += 3) colors[i] = in[0] | in[1] << 8 | in[2] << 16;
    for (int i = 0; i < count;) {
        int token = *in++, run = 1;
        if (token & 0x80) {
            unsigned v = 0;
            for (int shift = 0;; shift += 7) {
                v |= (*in & 127u) << shift;
                if (!(*in++ & 0x80)) break;
            }
            run = (int)v + RUN_MIN;
        }
        for (Color c = colors[token & 127]; run--; ) out[i++] = c;
    }
}

void pack_blit(Canvas c, int x, int y, const Packed *p, Rect region) {
    Rect s = intersection(region, BOX(0, 0, p->w, p->h));
    Rect d = intersection(BOX(x + s.x - region.x, y + s.y - region.y, s.w, s.h), c.clip);
    if (!d.w || !d.h) return;
    Rect want = BOX(region.x + d.x - x, region.y + d.y - y, d.w, d.h); /* in image pixels */
    Color tile[TILE * TILE];
    for (int ty = want.y / TILE; ty <= (want.y + want.h - 1) / TILE; ty++)
        for (int tx = want.x / TILE; tx <= (want.x + want.w - 1) / TILE; tx++) {
            Rect t = tile_rect(p->w, p->h, tx, ty);
            decode(tile, p->data + p->offset[ty * p->columns + tx], t.w * t.h);
            Rect part = intersection(t, want);
            for (int j = 0; j < part.h; j++)
                memcpy(c.pixels + (d.y + part.y - want.y + j) * c.stride + d.x + part.x - want.x,
                       tile + (part.y - t.y + j) * t.w + part.x - t.x, (size_t)part.w * sizeof(Color));
        }
}
