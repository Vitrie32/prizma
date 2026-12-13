/* Inline SVG: paths, basic shapes, groups, transforms, fill and stroke with plain colors.
 * Shapes are flattened to polylines in device space and filled with a supersampled scanline
 * rasterizer; there are no gradients, clips, masks, text or <use>. */
#include "ufuk.h"
#include "util.h"
#include <math.h>
#define fabsf(x) ((float)fabs(x))
#define sqrtf(x) ((float)sqrt(x))
#define sinf(x) ((float)sin(x))
#define cosf(x) ((float)cos(x))
#define tanf(x) ((float)tan(x))
#define atan2f(y, x) ((float)atan2(y, x))
#define floorf(x) ((float)floor(x))
#define ceilf(x) ((float)ceil(x))

enum { MAX_PTS = 20000, MAX_SUB = 512, SS = 4, MAX_SIDE = 2048 };

typedef struct { float a, b, c, d, e, f; } Mat;
typedef struct { float x, y; } Pt;
typedef struct {
    Pt *p; int n;
    int *start; int nsub;               /* index of the first point of each subpath */
    bool *closed;
    bool overflow;
} Poly;

typedef struct {
    Canvas c;
    Rect r;                             /* device rectangle of the svg viewport */
    uint8_t *cov;                       /* r.w * r.h coverage of the shape being drawn */
    float *row;
    uint32_t color;                     /* currentColor */
    int budget;
} Ctx;

static Mat mat_mul(Mat m, Mat n) { /* m applied after n */
    return (Mat){m.a * n.a + m.c * n.b, m.b * n.a + m.d * n.b, m.a * n.c + m.c * n.d, m.b * n.c + m.d * n.d,
                 m.a * n.e + m.c * n.f + m.e, m.b * n.e + m.d * n.f + m.f};
}
static Pt mat_pt(Mat m, float x, float y) { return (Pt){m.a * x + m.c * y + m.e, m.b * x + m.d * y + m.f}; }

/* ---------------------------------------------------------------- number parsing */

static bool num(const char **sp, float *out) {
    const char *s = *sp;
    while (uf_space(*s) || *s == ',') s++;
    const char *b = s;
    bool neg = false;
    if (*s == '+' || *s == '-') { neg = *s == '-'; s++; }
    float v = 0;
    int digits = 0;
    while (uf_digit(*s)) { v = v * 10 + (float)(*s - '0'); s++; digits++; }
    if (*s == '.') {
        s++;
        float scale = 0.1f;
        while (uf_digit(*s)) { v += (float)(*s - '0') * scale; scale *= 0.1f; s++; digits++; }
    }
    if (!digits) { *sp = b; return false; }
    if ((*s == 'e' || *s == 'E') && (uf_digit(s[1]) || ((s[1] == '-' || s[1] == '+') && uf_digit(s[2])))) {
        s++;
        bool eneg = false;
        if (*s == '+' || *s == '-') { eneg = *s == '-'; s++; }
        int e = 0;
        while (uf_digit(*s)) { e = e * 10 + (*s - '0'); s++; if (e > 40) e = 40; }
        while (e--) v = eneg ? v / 10 : v * 10;
    }
    *out = neg ? -v : v;
    *sp = s;
    return true;
}

static float attr_num(const Node *n, const char *name, float def) {
    const char *v = dom_get_attr(n, name);
    float f;
    if (!v) return def;
    const char *s = v;
    if (!num(&s, &f)) return def;
    if (*s == '%') return def;
    return f;
}

void svg_viewbox(const Node *svg, float *w, float *h) {
    *w = *h = 0;
    const char *v = dom_get_attr(svg, "viewBox");
    if (!v) v = dom_get_attr(svg, "viewbox");
    if (v) {
        float x, y, vw, vh;
        const char *s = v;
        if (num(&s, &x) && num(&s, &y) && num(&s, &vw) && num(&s, &vh) && vw > 0 && vh > 0) { *w = vw; *h = vh; return; }
    }
    float aw = attr_num(svg, "width", 0), ah = attr_num(svg, "height", 0);
    if (aw > 0 && ah > 0) { *w = aw; *h = ah; }
}

/* ---------------------------------------------------------------- polygons */

static void poly_free(Poly *p) { free(p->p); free(p->start); free(p->closed); memset(p, 0, sizeof(*p)); }

static bool poly_begin(Poly *p, Pt a) {
    if (p->nsub >= MAX_SUB || p->n >= MAX_PTS) { p->overflow = true; return false; }
    int *st = realloc(p->start, sizeof(int) * (size_t)(p->nsub + 1));
    bool *cl = realloc(p->closed, sizeof(bool) * (size_t)(p->nsub + 1));
    if (!st || !cl) { if (st) p->start = st; if (cl) p->closed = cl; p->overflow = true; return false; }
    p->start = st; p->closed = cl;
    p->start[p->nsub] = p->n;
    p->closed[p->nsub] = false;
    p->nsub++;
    Pt *np = realloc(p->p, sizeof(Pt) * (size_t)(p->n + 1));
    if (!np) { p->nsub--; p->overflow = true; return false; }
    p->p = np;
    p->p[p->n++] = a;
    return true;
}
static void poly_line(Poly *p, Pt a) {
    if (p->overflow || !p->nsub || p->n >= MAX_PTS) { p->overflow = true; return; }
    Pt *np = realloc(p->p, sizeof(Pt) * (size_t)(p->n + 1));
    if (!np) { p->overflow = true; return; }
    p->p = np;
    p->p[p->n++] = a;
}

static void cubic(Poly *p, Mat m, Pt p0, Pt p1, Pt p2, Pt p3) {
    Pt a = mat_pt(m, p0.x, p0.y), b = mat_pt(m, p1.x, p1.y), c = mat_pt(m, p2.x, p2.y), d = mat_pt(m, p3.x, p3.y);
    float len = fabsf(b.x - a.x) + fabsf(b.y - a.y) + fabsf(c.x - b.x) + fabsf(c.y - b.y) + fabsf(d.x - c.x) + fabsf(d.y - c.y);
    int steps = (int)(len / 3) + 4;
    if (steps > 40) steps = 40;
    for (int i = 1; i <= steps; i++) {
        float t = (float)i / (float)steps, u = 1 - t;
        float w0 = u * u * u, w1 = 3 * u * u * t, w2 = 3 * u * t * t, w3 = t * t * t;
        poly_line(p, (Pt){w0 * a.x + w1 * b.x + w2 * c.x + w3 * d.x, w0 * a.y + w1 * b.y + w2 * c.y + w3 * d.y});
    }
}

/* SVG elliptical arc to cubic segments (endpoint parameterisation, SVG 1.1 appendix F.6). */
static void arc(Poly *p, Mat m, Pt from, float rx, float ry, float rot, bool large, bool sweep, Pt to) {
    if (rx == 0 || ry == 0 || (from.x == to.x && from.y == to.y)) { poly_line(p, mat_pt(m, to.x, to.y)); return; }
    rx = fabsf(rx); ry = fabsf(ry);
    float phi = rot * (float)M_PI / 180, cp = cosf(phi), sp = sinf(phi);
    float dx = (from.x - to.x) / 2, dy = (from.y - to.y) / 2;
    float x1 = cp * dx + sp * dy, y1 = -sp * dx + cp * dy;
    float lam = x1 * x1 / (rx * rx) + y1 * y1 / (ry * ry);
    if (lam > 1) { float s = sqrtf(lam); rx *= s; ry *= s; }
    float num_ = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
    float den = rx * rx * y1 * y1 + ry * ry * x1 * x1;
    float co = den == 0 ? 0 : sqrtf(num_ / den > 0 ? num_ / den : 0);
    if (large == sweep) co = -co;
    float cxp = co * rx * y1 / ry, cyp = -co * ry * x1 / rx;
    float cx = cp * cxp - sp * cyp + (from.x + to.x) / 2, cy = sp * cxp + cp * cyp + (from.y + to.y) / 2;
    float th1 = atan2f((y1 - cyp) / ry, (x1 - cxp) / rx);
    float th2 = atan2f((-y1 - cyp) / ry, (-x1 - cxp) / rx);
    float dth = th2 - th1;
    if (sweep && dth < 0) dth += 2 * (float)M_PI;
    else if (!sweep && dth > 0) dth -= 2 * (float)M_PI;
    int segs = (int)(fabsf(dth) / ((float)M_PI / 2)) + 1;
    float step = dth / (float)segs;
    float k = 4.0f / 3.0f * tanf(step / 4);
    Pt cur = from;
    for (int i = 0; i < segs; i++) {
        float a1 = th1 + step * (float)i, a2 = a1 + step;
        float c1 = cosf(a1), s1 = sinf(a1), c2 = cosf(a2), s2 = sinf(a2);
        Pt q1 = {c1 - k * s1, s1 + k * c1}, q2 = {c2 + k * s2, s2 - k * c2}, q3 = {c2, s2};
        Pt e[3] = {q1, q2, q3}, r[3];
        for (int j = 0; j < 3; j++) {
            float ex = e[j].x * rx, ey = e[j].y * ry;
            r[j] = (Pt){cp * ex - sp * ey + cx, sp * ex + cp * ey + cy};
        }
        if (i == segs - 1) r[2] = to;
        cubic(p, m, cur, r[0], r[1], r[2]);
        cur = r[2];
    }
}

static void path_build(Poly *poly, Mat m, const char *d) {
    Pt cur = {0, 0}, start = {0, 0}, lastc = {0, 0};
    char cmd = 0, prev = 0;
    const char *s = d;
    bool have = false;
    for (int guard = 0; guard < 40000; guard++) {
        while (uf_space(*s) || *s == ',') s++;
        if (!*s) break;
        if (uf_alpha(*s)) { cmd = *s++; if (cmd == 'z' || cmd == 'Z') {
            if (poly->nsub && have) poly->closed[poly->nsub - 1] = true;
            cur = start; prev = 'z'; have = false;
            continue;
        } }
        else if (!cmd) break;
        bool rel = cmd >= 'a';
        char C = (char)(cmd & ~32);
        float v[7];
        int need = C == 'M' || C == 'L' || C == 'T' ? 2 : C == 'H' || C == 'V' ? 1 : C == 'C' ? 6 : C == 'S' || C == 'Q' ? 4 : C == 'A' ? 7 : 0;
        if (!need) break;
        for (int i = 0; i < need; i++) {
            if (C == 'A' && (i == 3 || i == 4)) { /* flags may be glued to what follows */
                while (uf_space(*s) || *s == ',') s++;
                if (*s != '0' && *s != '1') return;
                v[i] = (float)(*s++ - '0');
            } else if (!num(&s, &v[i])) return;
        }
        float ox = rel ? cur.x : 0, oy = rel ? cur.y : 0;
        switch (C) {
        case 'M':
            cur = (Pt){v[0] + ox, v[1] + oy}; start = cur;
            poly_begin(poly, mat_pt(m, cur.x, cur.y)); have = true;
            cmd = rel ? 'l' : 'L'; /* further pairs are implicit line-tos */
            lastc = cur;
            break;
        case 'L': case 'H': case 'V': {
            Pt t = C == 'L' ? (Pt){v[0] + ox, v[1] + oy} : C == 'H' ? (Pt){v[0] + ox, cur.y} : (Pt){cur.x, v[0] + oy};
            if (!have) { poly_begin(poly, mat_pt(m, cur.x, cur.y)); have = true; start = cur; }
            poly_line(poly, mat_pt(m, t.x, t.y));
            cur = t; lastc = cur;
            break;
        }
        case 'C': case 'S': {
            Pt p1, p2, p3;
            if (C == 'C') { p1 = (Pt){v[0] + ox, v[1] + oy}; p2 = (Pt){v[2] + ox, v[3] + oy}; p3 = (Pt){v[4] + ox, v[5] + oy}; }
            else {
                p1 = (prev == 'C' || prev == 'S') ? (Pt){2 * cur.x - lastc.x, 2 * cur.y - lastc.y} : cur;
                p2 = (Pt){v[0] + ox, v[1] + oy}; p3 = (Pt){v[2] + ox, v[3] + oy};
            }
            if (!have) { poly_begin(poly, mat_pt(m, cur.x, cur.y)); have = true; start = cur; }
            cubic(poly, m, cur, p1, p2, p3);
            lastc = p2; cur = p3;
            break;
        }
        case 'Q': case 'T': {
            Pt q1, q2;
            if (C == 'Q') { q1 = (Pt){v[0] + ox, v[1] + oy}; q2 = (Pt){v[2] + ox, v[3] + oy}; }
            else { q1 = (prev == 'Q' || prev == 'T') ? (Pt){2 * cur.x - lastc.x, 2 * cur.y - lastc.y} : cur; q2 = (Pt){v[0] + ox, v[1] + oy}; }
            Pt c1 = {cur.x + 2.0f / 3 * (q1.x - cur.x), cur.y + 2.0f / 3 * (q1.y - cur.y)};
            Pt c2 = {q2.x + 2.0f / 3 * (q1.x - q2.x), q2.y + 2.0f / 3 * (q1.y - q2.y)};
            if (!have) { poly_begin(poly, mat_pt(m, cur.x, cur.y)); have = true; start = cur; }
            cubic(poly, m, cur, c1, c2, q2);
            lastc = q1; cur = q2;
            break;
        }
        case 'A': {
            Pt t = {v[5] + ox, v[6] + oy};
            if (!have) { poly_begin(poly, mat_pt(m, cur.x, cur.y)); have = true; start = cur; }
            arc(poly, m, cur, v[0], v[1], v[2], v[3] != 0, v[4] != 0, t);
            cur = t; lastc = cur;
            break;
        }
        }
        prev = C;
        if (poly->overflow) return;
    }
}

/* ---------------------------------------------------------------- rasterizer */

typedef struct { float x; int dir; } Cross;
static int cross_cmp(const void *a, const void *b) {
    float d = ((const Cross *)a)->x - ((const Cross *)b)->x;
    return d < 0 ? -1 : d > 0;
}

/* Fills the polygons (every subpath closed implicitly) into ctx->cov, which covers rect r. */
static void rasterize(Ctx *ctx, const Poly *poly, bool evenodd, int opacity) {
    int W = ctx->r.w, H = ctx->r.h;
    float ox = (float)ctx->r.x, oy = (float)ctx->r.y;
    size_t cap = 0;
    for (int s = 0; s < poly->nsub; s++) {
        int e = s + 1 < poly->nsub ? poly->start[s + 1] : poly->n;
        cap += (size_t)(e - poly->start[s]) + 1;
    }
    Cross *xs = malloc(sizeof(Cross) * (cap ? cap : 1));
    if (!xs) return;
    float miny = 1e9f, maxy = -1e9f;
    for (int i = 0; i < poly->n; i++) {
        if (poly->p[i].y < miny) miny = poly->p[i].y;
        if (poly->p[i].y > maxy) maxy = poly->p[i].y;
    }
    int y0 = (int)floorf(miny - oy), y1 = (int)ceilf(maxy - oy);
    if (y0 < 0) y0 = 0;
    if (y1 > H) y1 = H;
    for (int y = y0; y < y1; y++) {
        float *row = ctx->row;
        for (int x = 0; x < W; x++) row[x] = 0;
        bool any = false;
        for (int ss = 0; ss < SS; ss++) {
            float sy = oy + (float)y + ((float)ss + 0.5f) / SS;
            int nx = 0;
            for (int s = 0; s < poly->nsub; s++) {
                int b = poly->start[s], e = s + 1 < poly->nsub ? poly->start[s + 1] : poly->n;
                for (int i = b; i < e; i++) {
                    Pt a = poly->p[i], c = poly->p[i + 1 < e ? i + 1 : b];
                    if (a.y == c.y) continue;
                    int dir = 1;
                    if (a.y > c.y) { Pt t = a; a = c; c = t; dir = -1; }
                    if (sy < a.y || sy >= c.y) continue;
                    if ((size_t)nx >= cap) continue;
                    xs[nx].x = a.x + (sy - a.y) * (c.x - a.x) / (c.y - a.y) - ox;
                    xs[nx].dir = dir;
                    nx++;
                }
            }
            if (nx < 2) continue;
            qsort(xs, (size_t)nx, sizeof(Cross), cross_cmp);
            int wind = 0;
            for (int i = 0; i + 1 < nx; i++) {
                wind += evenodd ? 1 : xs[i].dir;
                bool inside = evenodd ? (wind & 1) : wind != 0;
                if (!inside) continue;
                float xa = xs[i].x, xb = xs[i + 1].x;
                if (xb <= 0 || xa >= (float)W) continue;
                if (xa < 0) xa = 0;
                if (xb > (float)W) xb = (float)W;
                int ia = (int)xa, ib = (int)xb;
                any = true;
                if (ia == ib) { row[ia] += (xb - xa) / SS; continue; }
                row[ia] += ((float)(ia + 1) - xa) / SS;
                for (int x = ia + 1; x < ib; x++) row[x] += 1.0f / SS;
                if (ib < W) row[ib] += (xb - (float)ib) / SS;
            }
        }
        if (!any) continue;
        uint8_t *dst = ctx->cov + (size_t)y * (size_t)W;
        for (int x = 0; x < W; x++) {
            float c = row[x] > 1 ? 1 : row[x];
            int a = (int)(c * (float)opacity + 0.5f);
            if (a > dst[x]) dst[x] = (uint8_t)(a > 255 ? 255 : a);
        }
    }
    free(xs);
}

static void flush(Ctx *ctx, uint32_t color) {
    alpha_mask(ctx->c, ctx->r, ctx->cov, ctx->r.w, color & 0xffffff);
    memset(ctx->cov, 0, (size_t)ctx->r.w * (size_t)ctx->r.h);
}

/* Stroke outline: one quad per segment plus a round join (an octagon) where the width allows it. */
static void stroke_poly(const Poly *src, float w, Poly *out) {
    float hw = w / 2;
    for (int s = 0; s < src->nsub; s++) {
        int b = src->start[s], e = s + 1 < src->nsub ? src->start[s + 1] : src->n;
        int segs = e - b - 1 + (src->closed[s] && e - b > 2 ? 1 : 0);
        for (int i = 0; i < segs; i++) {
            Pt a = src->p[b + i], c = src->p[b + (i + 1 < e - b ? i + 1 : 0)];
            float dx = c.x - a.x, dy = c.y - a.y, len = sqrtf(dx * dx + dy * dy);
            if (len < 0.001f) continue;
            float nx = -dy / len * hw, ny = dx / len * hw;
            if (!poly_begin(out, (Pt){a.x + nx, a.y + ny})) return;
            poly_line(out, (Pt){c.x + nx, c.y + ny});
            poly_line(out, (Pt){c.x - nx, c.y - ny});
            poly_line(out, (Pt){a.x - nx, a.y - ny});
            if (hw > 0.8f) {
                Pt j = c;
                if (!poly_begin(out, (Pt){j.x + hw, j.y})) return;
                for (int k = 1; k < 8; k++) {
                    float t = (float)k * (float)M_PI / 4;
                    poly_line(out, (Pt){j.x + hw * cosf(t), j.y - hw * sinf(t)}); /* same winding as the quads */
                }
            }
        }
    }
}

/* ---------------------------------------------------------------- tree walk */

typedef struct { uint8_t fill_kind, stroke_kind; uint32_t fill, stroke; float stroke_w, scale; } Paint;

static Mat parse_transform(const char *t) {
    Mat m = {1, 0, 0, 1, 0, 0};
    if (!t) return m;
    const char *s = t;
    for (int guard = 0; guard < 16; guard++) {
        while (uf_space(*s) || *s == ',') s++;
        if (!*s) break;
        const char *nm = s;
        while (uf_alpha(*s)) s++;
        size_t nl = (size_t)(s - nm);
        while (uf_space(*s)) s++;
        if (*s != '(') break;
        s++;
        float v[6] = {0};
        int n = 0;
        while (n < 6 && num(&s, &v[n])) n++;
        while (*s && *s != ')') s++;
        if (*s == ')') s++;
        Mat o = {1, 0, 0, 1, 0, 0};
        if (nl == 9 && !strncmp(nm, "translate", 9)) { o.e = v[0]; o.f = n > 1 ? v[1] : 0; }
        else if (nl == 5 && !strncmp(nm, "scale", 5)) { o.a = v[0]; o.d = n > 1 ? v[1] : v[0]; }
        else if (nl == 6 && !strncmp(nm, "matrix", 6) && n == 6) o = (Mat){v[0], v[1], v[2], v[3], v[4], v[5]};
        else if (nl == 6 && !strncmp(nm, "rotate", 6)) {
            float r = v[0] * (float)M_PI / 180, cr = cosf(r), sr = sinf(r);
            o = (Mat){cr, sr, -sr, cr, 0, 0};
            if (n == 3) { o.e = v[1] - cr * v[1] + sr * v[2]; o.f = v[2] - sr * v[1] - cr * v[2]; }
        }
        m = mat_mul(m, o);
    }
    return m;
}

static void draw_poly(Ctx *ctx, const Paint *pt, Poly *poly, const Node *n, bool closed_shape) {
    if (poly->overflow || !poly->n) return;
    if (closed_shape) for (int i = 0; i < poly->nsub; i++) poly->closed[i] = true;
    float opacity = attr_num(n, "opacity", 1) * 255;
    float fo = attr_num(n, "fill-opacity", 1), so = attr_num(n, "stroke-opacity", 1);
    if (pt->fill_kind == PK_COLOR || pt->fill_kind == PK_UNSET) {
        uint32_t col = pt->fill_kind == PK_UNSET ? 0 : pt->fill;
        const char *fr = dom_get_attr(n, "fill-rule");
        rasterize(ctx, poly, fr && !strcmp(fr, "evenodd"), (int)(opacity * fo));
        flush(ctx, col);
    }
    if (pt->stroke_kind == PK_COLOR && pt->stroke_w > 0) {
        Poly o = {0};
        stroke_poly(poly, pt->stroke_w * pt->scale, &o);
        rasterize(ctx, &o, false, (int)(opacity * so));
        flush(ctx, pt->stroke);
        poly_free(&o);
    }
}

static void walk(Ctx *ctx, const Node *n, Mat m, Paint pt, int depth) {
    if (depth > 24 || ctx->budget-- <= 0) return;
    for (const Node *c = n->first_child; c; c = c->next) {
        if (c->type != NODE_ELEMENT || !c->name) continue;
        const char *nm = c->name;
        if (c->style && c->style->display == DSP_NONE) continue;
        if (!strcmp(nm, "defs") || !strcmp(nm, "clippath") || !strcmp(nm, "mask") || !strcmp(nm, "title") || !strcmp(nm, "desc") ||
            !strcmp(nm, "symbol") || !strcmp(nm, "lineargradient") || !strcmp(nm, "radialgradient") || !strcmp(nm, "pattern") ||
            !strcmp(nm, "filter") || !strcmp(nm, "marker") || !strcmp(nm, "style") || !strcmp(nm, "script") || !strcmp(nm, "text"))
            continue;
        const char *dv = dom_get_attr(c, "visibility");
        if (dv && !strcmp(dv, "hidden")) continue;
        Mat cm = mat_mul(m, parse_transform(dom_get_attr(c, "transform")));
        Paint cp = pt;
        if (c->style) {
            if (c->style->fill_kind != PK_UNSET) { cp.fill_kind = c->style->fill_kind; cp.fill = c->style->fill; }
            if (c->style->stroke_kind != PK_UNSET) { cp.stroke_kind = c->style->stroke_kind; cp.stroke = c->style->stroke; }
            if (c->style->stroke_w > 0) cp.stroke_w = c->style->stroke_w;
        }
        if (!strcmp(nm, "g") || !strcmp(nm, "a") || !strcmp(nm, "switch")) { walk(ctx, c, cm, cp, depth + 1); continue; }
        Poly poly = {0};
        bool closed = true;
        if (!strcmp(nm, "path")) {
            const char *d = dom_get_attr(c, "d");
            if (d) path_build(&poly, cm, d);
            closed = false;
        } else if (!strcmp(nm, "rect")) {
            float x = attr_num(c, "x", 0), y = attr_num(c, "y", 0), w = attr_num(c, "width", 0), h = attr_num(c, "height", 0);
            float rx = attr_num(c, "rx", -1), ry = attr_num(c, "ry", -1);
            if (rx < 0 && ry >= 0) rx = ry;
            if (ry < 0 && rx >= 0) ry = rx;
            if (rx < 0) rx = ry = 0;
            if (rx > w / 2) rx = w / 2;
            if (ry > h / 2) ry = h / 2;
            if (w > 0 && h > 0) {
                if (rx <= 0) {
                    poly_begin(&poly, mat_pt(cm, x, y));
                    poly_line(&poly, mat_pt(cm, x + w, y)); poly_line(&poly, mat_pt(cm, x + w, y + h)); poly_line(&poly, mat_pt(cm, x, y + h));
                } else {
                    poly_begin(&poly, mat_pt(cm, x + rx, y));
                    poly_line(&poly, mat_pt(cm, x + w - rx, y));
                    arc(&poly, cm, (Pt){x + w - rx, y}, rx, ry, 0, false, true, (Pt){x + w, y + ry});
                    poly_line(&poly, mat_pt(cm, x + w, y + h - ry));
                    arc(&poly, cm, (Pt){x + w, y + h - ry}, rx, ry, 0, false, true, (Pt){x + w - rx, y + h});
                    poly_line(&poly, mat_pt(cm, x + rx, y + h));
                    arc(&poly, cm, (Pt){x + rx, y + h}, rx, ry, 0, false, true, (Pt){x, y + h - ry});
                    poly_line(&poly, mat_pt(cm, x, y + ry));
                    arc(&poly, cm, (Pt){x, y + ry}, rx, ry, 0, false, true, (Pt){x + rx, y});
                }
            }
        } else if (!strcmp(nm, "circle") || !strcmp(nm, "ellipse")) {
            float cx = attr_num(c, "cx", 0), cy = attr_num(c, "cy", 0), rx, ry;
            if (nm[0] == 'c' && nm[1] == 'i') rx = ry = attr_num(c, "r", 0);
            else { rx = attr_num(c, "rx", 0); ry = attr_num(c, "ry", 0); }
            if (rx > 0 && ry > 0) {
                poly_begin(&poly, mat_pt(cm, cx + rx, cy));
                arc(&poly, cm, (Pt){cx + rx, cy}, rx, ry, 0, false, true, (Pt){cx, cy + ry});
                arc(&poly, cm, (Pt){cx, cy + ry}, rx, ry, 0, false, true, (Pt){cx - rx, cy});
                arc(&poly, cm, (Pt){cx - rx, cy}, rx, ry, 0, false, true, (Pt){cx, cy - ry});
                arc(&poly, cm, (Pt){cx, cy - ry}, rx, ry, 0, false, true, (Pt){cx + rx, cy});
            }
        } else if (!strcmp(nm, "line")) {
            poly_begin(&poly, mat_pt(cm, attr_num(c, "x1", 0), attr_num(c, "y1", 0)));
            poly_line(&poly, mat_pt(cm, attr_num(c, "x2", 0), attr_num(c, "y2", 0)));
            closed = false;
            Paint lp = cp; lp.fill_kind = PK_NONE;
            draw_poly(ctx, &lp, &poly, c, false);
            poly_free(&poly);
            continue;
        } else if (!strcmp(nm, "polyline") || !strcmp(nm, "polygon")) {
            const char *s = dom_get_attr(c, "points");
            float x, y;
            bool first = true;
            while (s && num(&s, &x) && num(&s, &y)) {
                if (first) { poly_begin(&poly, mat_pt(cm, x, y)); first = false; } else poly_line(&poly, mat_pt(cm, x, y));
            }
            closed = nm[4] == 'g';
        } else if (!strcmp(nm, "svg")) { walk(ctx, c, cm, cp, depth + 1); continue; }
        else continue;
        draw_poly(ctx, &cp, &poly, c, closed);
        poly_free(&poly);
    }
}

void svg_paint(Canvas c, const Node *svg, Rect r, uint32_t color) {
    if (r.w <= 0 || r.h <= 0 || r.w > MAX_SIDE || r.h > MAX_SIDE) return;
    Rect vis = intersection(r, c.clip);
    if (vis.w <= 0 || vis.h <= 0) return;
    Ctx ctx = {.c = c, .r = r, .color = color, .budget = 4000};
    ctx.cov = calloc((size_t)r.w * (size_t)r.h, 1);
    ctx.row = malloc(sizeof(float) * (size_t)r.w);
    if (!ctx.cov || !ctx.row) { free(ctx.cov); free(ctx.row); return; }
    float vx = 0, vy = 0, vw = 0, vh = 0;
    const char *vb = dom_get_attr(svg, "viewBox");
    if (!vb) vb = dom_get_attr(svg, "viewbox");
    if (vb) {
        const char *s = vb;
        float a, b, cc, d;
        if (num(&s, &a) && num(&s, &b) && num(&s, &cc) && num(&s, &d) && cc > 0 && d > 0) { vx = a; vy = b; vw = cc; vh = d; }
    }
    Mat m = {1, 0, 0, 1, (float)r.x, (float)r.y};
    float scale = 1;
    if (vw > 0) {
        float sx = (float)r.w / vw, sy = (float)r.h / vh;
        const char *par = dom_get_attr(svg, "preserveAspectRatio");
        if (!par) par = dom_get_attr(svg, "preserveaspectratio");
        if (par && !strncmp(par, "none", 4)) m = (Mat){sx, 0, 0, sy, (float)r.x - vx * sx, (float)r.y - vy * sy};
        else {
            scale = sx < sy ? sx : sy;
            m = (Mat){scale, 0, 0, scale, (float)r.x + ((float)r.w - vw * scale) / 2 - vx * scale, (float)r.y + ((float)r.h - vh * scale) / 2 - vy * scale};
        }
    }
    Paint pt = {PK_UNSET, PK_UNSET, 0, 0, 1, scale};
    if (svg->style) {
        pt.fill_kind = svg->style->fill_kind; pt.fill = svg->style->fill;
        pt.stroke_kind = svg->style->stroke_kind; pt.stroke = svg->style->stroke;
        if (svg->style->stroke_w > 0) pt.stroke_w = svg->style->stroke_w;
    }
    walk(&ctx, svg, m, pt, 0);
    free(ctx.cov);
    free(ctx.row);
}

/* ---------------------------------------------------------------- svg files as images */

static bool looks_like_svg(const char *d, size_t len) {
    size_t i = 0;
    if (len >= 3 && !memcmp(d, "\xef\xbb\xbf", 3)) i = 3;
    while (i < len && uf_space((unsigned char)d[i])) i++;
    if (i >= len || d[i] != '<') return false;
    size_t lim = len < 4096 ? len : 4096;
    return uf_memmem_i(d + i, lim - i, "<svg", 4) != NULL;
}

/* Rasterizes an SVG file: once on white and once on black, so the alpha channel can be recovered. */
bool svg_decode(Image *img, const void *data, size_t len) {
    const char *d = data;
    if (!looks_like_svg(d, len) || len > 2 * 1024 * 1024) return false;
    Document *doc = html_parse(d, len, "text/html; charset=utf-8", NULL);
    if (!doc) return false;
    Node *svg = dom_first_by_tag(doc->root, TAG_SVG);
    bool ok = false;
    if (svg) {
        css_resolve(doc, NULL, 800, 600);
        float vw = 0, vh = 0;
        svg_viewbox(svg, &vw, &vh);
        float aw = attr_num(svg, "width", 0), ah = attr_num(svg, "height", 0);
        if (aw > 0 && ah > 0) { vw = aw; vh = ah; }
        if (vw <= 0 || vh <= 0) { vw = 300; vh = 150; }
        float k = 1;
        while (vw * k < 96 && vh * k < 96 && k < 8) k *= 2; /* small icons are drawn larger so they stay sharp when scaled */
        int w = (int)(vw * k + 0.5f), h = (int)(vh * k + 0.5f);
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        if (w <= 1024 && h <= 1024) {
            size_t n = (size_t)w * (size_t)h;
            uint32_t *white = malloc(n * 4), *black = malloc(n * 4), *out = malloc(n * 4);
            if (white && black && out) {
                for (size_t i = 0; i < n; i++) { white[i] = 0xffffff; black[i] = 0; }
                Rect r = BOX(0, 0, w, h);
                svg_paint(canvas(white, w, h, w), svg, r, 0x000000);
                svg_paint(canvas(black, w, h, w), svg, r, 0x000000);
                for (size_t i = 0; i < n; i++) {
                    uint32_t wp = white[i], bp = black[i];
                    int a = 255 - (int)(((wp >> 8 & 255) - (bp >> 8 & 255)));
                    if (a < 0) a = 0;
                    if (a > 255) a = 255;
                    uint32_t col = 0;
                    if (a > 0) {
                        uint32_t rr = (bp >> 16 & 255) * 255 / (uint32_t)a, gg = (bp >> 8 & 255) * 255 / (uint32_t)a, bb = (bp & 255) * 255 / (uint32_t)a;
                        col = (rr > 255 ? 255 : rr) << 16 | (gg > 255 ? 255 : gg) << 8 | (bb > 255 ? 255 : bb);
                    }
                    out[i] = (uint32_t)a << 24 | col;
                }
                free(img->px); free(img->scaled);
                img->scaled = NULL;
                img->px = out;
                img->w = w; img->h = h;
                img->nw = (int)(vw + 0.5f); img->nh = (int)(vh + 0.5f);
                out = NULL;
                ok = true;
            }
            free(white); free(black); free(out);
        }
    }
    doc_free(doc);
    return ok;
}
