#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef uint32_t Color;
typedef struct { int x, y, w, h; } Rect;
typedef struct { Color *pixels; int w, h, stride; Rect clip; } Canvas;
typedef enum { SMALL, BODY, TITLE, BOLD, HEADING, MONO, FONT_COUNT } Font;
#define BOX(x,y,w,h) ((Rect){(x),(y),(w),(h)})
#define WHITE 0xffffff
#define SURFACE 0xf5f5f5
#define SELECTED 0xebebeb
#define STROKE 0xd1d1d1
#define INK 0x1a1a1a
#define MUTED 0x424242
#define ACCENT 0x0f6cbd

static inline int min_i(int a, int b) { return a < b ? a : b; }
static inline int max_i(int a, int b) { return a > b ? a : b; }
static inline int clamp_i(int a, int lo, int hi) { return max_i(lo,min_i(a,hi)); }
Rect intersection(Rect a, Rect b);
bool contains(Rect r, int x, int y);
Canvas canvas(Color *pixels, int w, int h, int stride);
Canvas clipped(Canvas c, Rect r);
void fill(Canvas c, Rect r, Color color);
void rounded(Canvas c, Rect r, int radius, Color inside, Color stroke);
void line(Canvas c, int x, int y, int end_x, int end_y, Color color);
void blit(Canvas c, int x, int y, Canvas src, Rect region);
void alpha_mask(Canvas c, Rect r, const uint8_t *alpha, int stride, Color color);
/* Draws a w x h image of 0xAARRGGBB pixels (straight alpha) at x, y. */
void blit_argb(Canvas c, int x, int y, int w, int h, const uint32_t *pixels);
/* Read-only contents of a font atlas file (up to max bytes): shared between processes where the
 * kernel can map it, otherwise read into private memory. Never freed. NULL on failure. */
uint8_t *atlas_load(const char *path, size_t max, size_t *size);
bool fonts_load(void);
int glyph(Canvas c, int x, int baseline, Font font, Color color, uint32_t cp);
void text(Canvas c, int x, int baseline, Font font, Color color, const char *s);
int text_width(Font font, const char *s);
uint32_t utf8_next(const char **s);
void utf8_pop(char *s);
