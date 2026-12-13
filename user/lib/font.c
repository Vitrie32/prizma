#include <gfx.h>
#include <prizma.h>
#include <stdlib.h>
#include <string.h>

struct __attribute__((packed)) glyph_record {
    uint32_t offset;
    int8_t left, top;
    uint8_t width, height, advance;
};
enum { GLYPHS = 95+96+6 };
static struct glyph_record *records;
static uint8_t *coverage;

/* The atlas is read-only data every GUI process needs. map_file shares one copy of its pages
 * between all of them; where the call is missing or refuses, it is read into private memory. */
uint8_t *atlas_load(const char *path, size_t max, size_t *size) {
    uint64_t mapped;
    intptr_t addr = map_file(path,&mapped);
    if (addr > 0) { *size = mapped; return (uint8_t *)addr; }
    struct prizma_stat st;
    if (stat(path,&st) || st.size > max) return NULL;
    int fd = open(path);
    if (fd < 0) return NULL;
    uint8_t *data = malloc(st.size);
    size_t n = 0;
    while (data && n < st.size) {
        int64_t got = read(fd,data+n,st.size-n);
        if (got <= 0) break;
        n += got;
    }
    close(fd);
    if (n != st.size) { free(data); return NULL; }
    *size = n;
    return data;
}

bool fonts_load(void) {
    if (records) return true;
    size_t n, header = 4+FONT_COUNT*GLYPHS*sizeof(*records);
    uint8_t *data = atlas_load("Sistem:/Yazı Tipleri/ui.pzf",1024*1024,&n);
    if (!data) return false;
    if (n < header || memcmp(data,"PZF1",4)) return false;
    struct glyph_record *g = (void *)(data+4);
    for (int i = 0; i < FONT_COUNT*GLYPHS; i++)
        if ((uint64_t)g[i].offset+g[i].width*g[i].height > n-header) return false;
    records = g;
    coverage = data+header;
    return true;
}

uint32_t utf8_next(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    unsigned c = *p;
    if (!c) return 0;
    ++*s;
    if (c < 128) return c;
    int n = c >= 0xc2 && c <= 0xdf ? 1 : c >= 0xe0 && c <= 0xef ? 2 :
            c >= 0xf0 && c <= 0xf4 ? 3 : 0;
    if (!n) return 0xfffd;
    unsigned v = c & (0x7f >> (n+1));
    for (int i = 1; i <= n; i++) {
        if ((p[i]&0xc0) != 0x80) return 0xfffd;
        v = (v<<6) | (p[i]&63);
    }
    *s += n;
    if ((n == 2 && v < 0x800) || (n == 3 && v < 0x10000) ||
        (v >= 0xd800 && v <= 0xdfff) || v > 0x10ffff) return 0xfffd;
    return v;
}

void utf8_pop(char *s) {
    size_t n = strlen(s);
    if (!n) return;
    do { n--; } while (n && ((unsigned char)s[n]&0xc0) == 0x80);
    s[n] = 0;
}

static const struct glyph_record *lookup(Font f, uint32_t cp) {
    static const uint16_t extra[] = {0x11e,0x11f,0x130,0x131,0x15e,0x15f};
    int index = '?'-32;
    if (cp >= 32 && cp <= 126) index = cp-32;
    else if (cp >= 160 && cp <= 255) index = 95+cp-160;
    else for (int i = 0; i < 6; i++) if (cp == extra[i]) index = 191+i;
    return records+f*GLYPHS+index;
}

int glyph(Canvas c, int x, int baseline, Font f, Color color, uint32_t cp) {
    const struct glyph_record *g = lookup(f,cp);
    alpha_mask(c,BOX(x+g->left,baseline+g->top,g->width,g->height),
               coverage+g->offset,g->width,color);
    return g->advance;
}

void text(Canvas c, int x, int baseline, Font f, Color color, const char *s) {
    if (baseline+10 < c.clip.y || baseline-32 >= c.clip.y+c.clip.h) return;
    while (*s && x < c.clip.x+c.clip.w) x += glyph(c,x,baseline,f,color,utf8_next(&s));
}

int text_width(Font f, const char *s) {
    int width = 0;
    while (*s) width += lookup(f,utf8_next(&s))->advance;
    return width;
}
