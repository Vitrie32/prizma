/* Images: PNG, JPEG and GIF (first frame) through stb_image, scaled with a box filter when shrinking
 * and bilinear when growing. The scaled copy is cached on the Image until the layout size changes. */
#include "ufuk.h"
#include "util.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_FAILURE_STRINGS
#define STBI_NO_THREAD_LOCALS
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_GIF
#define STBI_ASSERT(x) ((void)0)
#define STBI_MALLOC(sz) malloc(sz)
#define STBI_REALLOC(p, sz) realloc(p, sz)
#define STBI_FREE(p) free(p)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-value"
#include "third_party/stb_image.h"
#pragma GCC diagnostic pop

enum { MAX_PIXELS = 24 * 1000 * 1000, KEEP_WIDTH = 1600 };

static uint32_t *scale(const uint32_t *src, int sw, int sh, int dw, int dh) {
    uint32_t *dst = malloc((size_t)dw * dh * 4);
    if (!dst) return NULL;
    if (dw <= sw && dh <= sh) {
        for (int y = 0; y < dh; y++) {
            int y0 = (int)((int64_t)y * sh / dh), y1 = (int)(((int64_t)(y + 1) * sh + dh - 1) / dh);
            if (y1 <= y0) y1 = y0 + 1;
            for (int x = 0; x < dw; x++) {
                int x0 = (int)((int64_t)x * sw / dw), x1 = (int)(((int64_t)(x + 1) * sw + dw - 1) / dw);
                if (x1 <= x0) x1 = x0 + 1;
                uint32_t a = 0, r = 0, g = 0, b = 0, n = 0;
                for (int yy = y0; yy < y1 && yy < sh; yy++)
                    for (int xx = x0; xx < x1 && xx < sw; xx++) {
                        uint32_t p = src[(size_t)yy * sw + xx], pa = p >> 24;
                        a += pa; r += (p >> 16 & 255) * pa; g += (p >> 8 & 255) * pa; b += (p & 255) * pa; n++;
                    }
                if (!n || !a) { dst[(size_t)y * dw + x] = 0; continue; }
                dst[(size_t)y * dw + x] = (a / n) << 24 | (r / a) << 16 | (g / a) << 8 | (b / a);
            }
        }
        return dst;
    }
    for (int y = 0; y < dh; y++) {
        int fy = dh > 1 ? (int)((int64_t)y * (sh - 1) * 256 / (dh - 1)) : 0;
        int y0 = fy >> 8, y1 = y0 + 1 < sh ? y0 + 1 : y0, wy = fy & 255;
        for (int x = 0; x < dw; x++) {
            int fx = dw > 1 ? (int)((int64_t)x * (sw - 1) * 256 / (dw - 1)) : 0;
            int x0 = fx >> 8, x1 = x0 + 1 < sw ? x0 + 1 : x0, wx = fx & 255;
            uint32_t out = 0;
            for (int shift = 0; shift < 32; shift += 8) {
                uint32_t p00 = src[(size_t)y0 * sw + x0] >> shift & 255, p10 = src[(size_t)y0 * sw + x1] >> shift & 255;
                uint32_t p01 = src[(size_t)y1 * sw + x0] >> shift & 255, p11 = src[(size_t)y1 * sw + x1] >> shift & 255;
                uint32_t top = p00 * (256 - (uint32_t)wx) + p10 * (uint32_t)wx, bot = p01 * (256 - (uint32_t)wx) + p11 * (uint32_t)wx;
                out |= ((top * (256 - (uint32_t)wy) + bot * (uint32_t)wy) >> 16) << shift;
            }
            dst[(size_t)y * dw + x] = out;
        }
    }
    return dst;
}

bool image_decode(Image *img, const void *data, size_t len) {
    int w, h, comp;
    if (svg_decode(img, data, len)) return true;
    if (len > 0x7fffffff || !stbi_info_from_memory(data, (int)len, &w, &h, &comp) || w <= 0 || h <= 0 ||
        (int64_t)w * h > MAX_PIXELS) return false;
    uint8_t *rgba = stbi_load_from_memory(data, (int)len, &w, &h, &comp, 4);
    if (!rgba) return false;
    uint32_t *px = (uint32_t *)rgba;
    for (size_t i = 0, n = (size_t)w * h; i < n; i++) {
        uint32_t p = px[i]; /* bytes R G B A -> 0xAARRGGBB */
        px[i] = (p & 0xff00ff00u) | (p & 0xff) << 16 | (p >> 16 & 0xff);
    }
    if (w > KEEP_WIDTH) { /* keep big photos at a size the page can use */
        int nh = (int)((int64_t)h * KEEP_WIDTH / w);
        if (nh < 1) nh = 1;
        uint32_t *small = scale(px, w, h, KEEP_WIDTH, nh);
        if (small) { free(px); px = small; w = KEEP_WIDTH; h = nh; }
    }
    free(img->px);
    free(img->scaled);
    img->scaled = NULL;
    img->px = px;
    img->w = w;
    img->h = h;
    img->nw = img->nh = 0;
    return true;
}

void image_free(Image *img) {
    if (!img) return;
    free(img->url); free(img->px); free(img->scaled); free(img);
}

void image_draw(Canvas c, Image *img, Rect dest) {
    if (!img->px || dest.w <= 0 || dest.h <= 0 || dest.w > 4096 || dest.h > 8192) return;
    if (!intersection(c.clip, dest).w) return;
    const uint32_t *pixels = img->px;
    if (dest.w != img->w || dest.h != img->h) {
        if (!img->scaled || img->sw != dest.w || img->sh != dest.h) {
            free(img->scaled);
            img->scaled = scale(img->px, img->w, img->h, dest.w, dest.h);
            img->sw = dest.w;
            img->sh = dest.h;
        }
        if (!img->scaled) return;
        pixels = img->scaled;
    }
    blit_argb(c, dest.x, dest.y, dest.w, dest.h, pixels);
}
