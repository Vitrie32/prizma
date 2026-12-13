#include <gfx.h>
#include <string.h>

Rect intersection(Rect a, Rect b) {
    int x = max_i(a.x,b.x), y = max_i(a.y,b.y);
    return BOX(x,y,max_i(0,min_i(a.x+a.w,b.x+b.w)-x),
                   max_i(0,min_i(a.y+a.h,b.y+b.h)-y));
}

bool contains(Rect r, int x, int y) {
    return x >= r.x && y >= r.y && x < r.x+r.w && y < r.y+r.h;
}

Canvas canvas(Color *pixels, int w, int h, int stride) {
    return (Canvas){pixels,w,h,stride,BOX(0,0,w,h)};
}

Canvas clipped(Canvas c, Rect r) {
    c.clip = intersection(c.clip,r);
    return c;
}

void fill(Canvas c, Rect r, Color color) {
    r = intersection(r,c.clip);
    if (!r.w) return;
    for (int y = r.y; y < r.y+r.h; y++) {
        Color *row = c.pixels + y*c.stride + r.x;
        for (int x = 0; x < r.w; x++) row[x] = color;
    }
}

static Color blend(Color bg, Color fg, unsigned a) {
    if (!a) return bg;
    if (a == 255) return fg;
    unsigned b = 256-a;
    return ((((fg & 0xff00ff)*a + (bg & 0xff00ff)*b) >> 8) & 0xff00ff)
           | ((((fg & 0xff00)*a + (bg & 0xff00)*b) >> 8) & 0xff00);
}

/* Sample only the corner squares. Straight edges and the interior are spans. */
void rounded(Canvas c, Rect r, int radius, Color inside, Color stroke) {
    int k = clamp_i(radius,0,min_i(r.w,r.h)/2);
    Rect area = intersection(r,c.clip);
    for (int y = area.y; y < area.y+area.h; y++) {
        int edge = min_i(y-r.y,r.y+r.h-1-y);
        int inset = edge < k ? k : 1;
        fill(c,BOX(r.x+inset,y,r.w-2*inset,1),edge ? inside : stroke);
        for (int side = 0; side < 2; side++) {
            for (int i = 0; i < inset; i++) {
                int x = side ? r.x+r.w-1-i : r.x+i;
                if (x < area.x || x >= area.x+area.w) continue;
                Color *p = c.pixels+y*c.stride+x;
                if (edge >= k) { *p = stroke; continue; }
                int outer = 0, inner = 0;
                for (int sy = 1; sy < 8; sy += 2)
                    for (int sx = 1; sx < 8; sx += 2) {
                        int dx = (k-i)*8-sx, dy = (k-edge)*8-sy;
                        int d = dx*dx+dy*dy;
                        outer += d <= 64*k*k;
                        inner += d <= 64*(k-1)*(k-1);
                    }
                if (outer) *p = blend(*p,blend(stroke,inside,255*inner/outer),255*outer/16);
            }
        }
    }
}

void line(Canvas c, int x, int y, int end_x, int end_y, Color color) {
    int dx = max_i(x-end_x,end_x-x), dy = -max_i(y-end_y,end_y-y);
    int sx = x < end_x ? 1 : -1, sy = y < end_y ? 1 : -1, err = dx+dy;
    for (;;) {
        if (contains(c.clip,x,y)) c.pixels[y*c.stride+x] = color;
        if (x == end_x && y == end_y) break;
        int twice = err*2;
        if (twice >= dy) { err += dy; x += sx; }
        if (twice <= dx) { err += dx; y += sy; }
    }
}

void blit(Canvas c, int x, int y, Canvas src, Rect region) {
    Rect s = intersection(region,src.clip);
    Rect d = intersection(BOX(x+s.x-region.x,y+s.y-region.y,s.w,s.h),c.clip);
    if (!d.w) return;
    for (int j = 0; j < d.h; j++)
        memcpy(c.pixels+(d.y+j)*c.stride+d.x,
               src.pixels+(region.y+d.y-y+j)*src.stride+(region.x+d.x-x),
               (size_t)d.w*sizeof(Color));
}

void alpha_mask(Canvas c, Rect r, const uint8_t *alpha, int stride, Color color) {
    Rect area = intersection(c.clip,r);
    for (int y = area.y; y < area.y+area.h; y++)
        for (int x = area.x; x < area.x+area.w; x++) {
            Color *p = c.pixels+y*c.stride+x;
            *p = blend(*p,color,alpha[(y-r.y)*stride+x-r.x]);
        }
}

void blit_argb(Canvas c, int x, int y, int w, int h, const uint32_t *pixels) {
    Rect area = intersection(c.clip,BOX(x,y,w,h));
    for (int py = area.y; py < area.y+area.h; py++)
        for (int px = area.x; px < area.x+area.w; px++) {
            uint32_t s = pixels[(py-y)*w+px-x];
            if (s >> 24) {
                Color *d = c.pixels+py*c.stride+px;
                *d = blend(*d,s & 0xffffff,s >> 24);
            }
        }
}
