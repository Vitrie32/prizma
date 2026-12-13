/* Layout: block flow with margin collapsing, inline formatting with word wrapping, inline-blocks,
 * replaced boxes (images, form controls) and auto-layout tables.
 * All boxes carry absolute page coordinates. Content that is laid out before its final position is
 * known (inline-blocks, table cells) is built at the origin and moved with shift_box. */
#include "ufuk.h"
#include "util.h"

/* depth bounds recursion: the user stack is small, and a hostile page can nest boxes without end */
typedef struct { int x, y, w, h; bool left; } FloatRect;
typedef struct { FloatRect *v; int n, cap; } FloatList;
typedef struct PendingAbs { Node *node; int sx, sy; struct PendingAbs *next; } PendingAbs;
/* A positioned box that absolutely positioned descendants are placed against once its size is known. */
typedef struct { Box *box; PendingAbs *head, *tail; bool icb; } ContainingBlock;
enum { MAX_CB = 64 };
static struct {
    Page *page; Arena *arena; int gen; int depth;
    int vw, vh;
    FloatList *floats;                  /* floats of the block formatting context being laid out */
    ContainingBlock cbs[MAX_CB]; int ncb;
    int pct_h;                          /* definite content height of the block being laid out, -1 if unknown */
    int forced_h;                       /* border-box height a flex container or positioned box imposes on the next block */
    int relayouts;                      /* flex items laid out a second time, bounded */
} L;
enum { MAX_BOX_DEPTH = 64 };
static Box oom_box;

/* ---------------------------------------------------------------- helpers */

static int round_i(float v) { return (int)(v >= 0 ? v + 0.5f : v - 0.5f); }
static int px_of(Len l, int base) {
    if (l.kind == L_PX) return round_i(l.v);
    if (l.kind == L_PCT) return round_i((float)base * l.v / 100);
    return 0;
}
static int combine(int a, int b) { /* margin collapsing */
    if (a >= 0 && b >= 0) return a > b ? a : b;
    if (a <= 0 && b <= 0) return a < b ? a : b;
    return a + b;
}

int ufuk_style_font(const Style *st) {
    int face = st->monospace ? WF_MONO : st->bold && st->italic ? WF_BOLD_ITALIC : st->bold ? WF_BOLD : st->italic ? WF_ITALIC : WF_SANS;
    return webfont_pick(face, st->font_size);
}
static int style_line_height(const Style *st, int font) {
    if (st->line_height_px > 0) return round_i(st->line_height_px);
    if (st->line_height > 0) return round_i(st->font_size * st->line_height);
    return webfont_ascent(font) + webfont_descent(font);
}

static Box *new_box(int kind, Node *n, Style *st) {
    Box *b = arena_alloc(L.arena, sizeof(Box));
    if (!b) { memset(&oom_box, 0, sizeof(oom_box)); return &oom_box; }
    b->kind = (uint8_t)kind;
    b->node = n;
    b->style = st;
    return b;
}
static void add_child(Box *p, Box *c) {
    if (c == &oom_box || p == &oom_box) return;
    c->next = NULL;
    if (p->last) p->last->next = c; else p->first = c;
    p->last = c;
}
static void shift_box(Box *b, int dx, int dy) {
    b->x += dx; b->y += dy; b->ink_b += dy;
    for (Box *c = b->first; c; c = c->next) shift_box(c, dx, dy);
}

static Node *nearest_link(const Node *n) {
    for (Node *p = n->type == NODE_ELEMENT ? (Node *)n : n->parent; p; p = p->parent)
        if (p->type == NODE_ELEMENT && p->tag == TAG_A && dom_get_attr(p, "href")) return p;
    return NULL;
}

/* ---------------------------------------------------------------- node classification and cursor */

enum { K_SKIP, K_INLINE, K_ATOM, K_BLOCK, K_ABS };
enum { EV_END, EV_TEXT, EV_OPEN, EV_CLOSE, EV_ATOM, EV_BLOCK, EV_ABS };

static bool block_display(int d) {
    return d == DSP_BLOCK || d == DSP_FLEX || d == DSP_LIST_ITEM || d == DSP_TABLE || d == DSP_TABLE_ROW_GROUP || d == DSP_TABLE_ROW ||
           d == DSP_TABLE_CELL || d == DSP_TABLE_CAPTION;
}
static bool replaced_tag(const Node *n) {
    return n->tag == TAG_IMG || n->tag == TAG_SVG || (control_kind(n) != CT_NONE && control_kind(n) != CT_HIDDEN);
}
static int classify(const Node *n) {
    const Style *st = n->style;
    if (!st || st->display == DSP_NONE) return K_SKIP;
    if (st->position >= POS_ABSOLUTE) return K_ABS;
    if (n->tag == TAG_BR) return K_ATOM;
    if (control_kind(n) == CT_HIDDEN) return K_SKIP;
    if (st->float_) return K_BLOCK;
    if (replaced_tag(n)) return block_display(st->display) ? K_BLOCK : K_ATOM;
    if (block_display(st->display)) return K_BLOCK;
    if (st->display == DSP_INLINE_BLOCK || st->display == DSP_INLINE_FLEX) return K_ATOM;
    return K_INLINE;
}

typedef struct { Node *root, *n; bool leaving; } Cursor;

static void advance(Cursor *c, Node *n) {
    if (n->next) { c->n = n->next; c->leaving = false; return; }
    Node *p = n->parent;
    if (!p || p == c->root) { c->n = NULL; return; }
    c->n = p;
    c->leaving = true;
}

static int next_event(Cursor *c, Node **out) {
    for (;;) {
        Node *n = c->n;
        if (!n) return EV_END;
        if (c->leaving) { *out = n; advance(c, n); return EV_CLOSE; }
        if (n->type == NODE_TEXT) { *out = n; advance(c, n); return n->text && n->text[0] ? EV_TEXT : next_event(c, out); }
        if (n->type != NODE_ELEMENT) { advance(c, n); continue; }
        switch (classify(n)) {
        case K_SKIP: advance(c, n); continue;
        case K_BLOCK: *out = n; advance(c, n); return EV_BLOCK;
        case K_ABS: *out = n; advance(c, n); return EV_ABS;
        case K_ATOM: *out = n; advance(c, n); return EV_ATOM;
        default:
            *out = n;
            if (n->first_child) { c->n = n->first_child; c->leaving = false; }
            else c->leaving = true;
            return EV_OPEN;
        }
    }
}

/* ---------------------------------------------------------------- forward declarations */

typedef struct { int bottom_margin; } BlockOut;
static Box *layout_block(Node *n, int x, int y, int cw, int forced_bw, bool shrink, bool bfc, BlockOut *out);
static Box *layout_table(Node *n, int x, int y, int cw, BlockOut *out);
static void measure_content(Node *n, int *mn, int *mx);
static void measure_outer(Node *n, int *mn, int *mx);
static void measure_flex(Node *n, int *mn, int *mx);

/* ---------------------------------------------------------------- replaced elements */

static Image *node_image(const Node *n) {
    const char *src = dom_get_attr(n, "data-src");
    if (!src || !*src) src = dom_get_attr(n, "src");
    if (!src || !*src) return NULL;
    char url[1100];
    url_resolve(L.page->doc->base_url ? L.page->doc->base_url : L.page->url, src, url, sizeof(url));
    return page_image_for_url(L.page, url, true);
}

static Image *bg_image_for(const Style *st) {
    if (!st->bg_url) return NULL;
    char url[1100];
    url_resolve(L.page->doc->base_url ? L.page->doc->base_url : L.page->url, st->bg_url, url, sizeof(url));
    return page_image_for_url(L.page, url, true);
}

typedef struct { int w, h, baseline; Image *img; } Dims;

static void clamp_to_avail(Style *st, int avail, int *w, int *h) {
    if (st->max_width.kind != L_AUTO) {
        int m = px_of(st->max_width, avail);
        if (*w > m && m > 0) { *h = *h * m / (*w ? *w : 1); *w = m; }
    }
    if (avail > 0 && *w > avail) { *h = (int)((int64_t)*h * avail / *w); *w = avail; }
}

static void img_dims(Node *n, Style *st, int avail, Dims *d) {
    Image *im = node_image(n);
    d->img = im;
    int iw = im && im->px ? (im->nw ? im->nw : im->w) : 0, ih = im && im->px ? (im->nh ? im->nh : im->h) : 0;
    int w = st->width.kind == L_AUTO ? -1 : px_of(st->width, avail);
    int h = st->height.kind == L_AUTO || st->height.kind == L_PCT ? -1 : px_of(st->height, 0);
    if (w < 0 && h < 0) { w = iw; h = ih; }
    else if (w < 0) w = ih ? (int)((int64_t)h * iw / ih) : h;
    else if (h < 0) h = iw ? (int)((int64_t)w * ih / iw) : (ih ? 0 : w > 0 && im && im->failed ? w : 0);
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    clamp_to_avail(st, avail, &w, &h);
    const char *alt = dom_get_attr(n, "alt");
    if ((!w || !h) && im && im->failed && alt && *alt) { /* a broken image shows its description */
        int font = ufuk_style_font(st);
        w = webfont_width(font, alt, strlen(alt)) + 8;
        h = style_line_height(st, font) + 4;
    }
    /* Padding and border sit around the picture; w and h of the box include them. */
    w += px_of(st->padding[S_LEFT], avail) + px_of(st->padding[S_RIGHT], avail) + st->border_w[S_LEFT] + st->border_w[S_RIGHT];
    h += px_of(st->padding[S_TOP], avail) + px_of(st->padding[S_BOTTOM], avail) + st->border_w[S_TOP] + st->border_w[S_BOTTOM];
    d->w = w; d->h = h; d->baseline = h;
}

static void ctl_dims(Node *n, Style *st, int avail, Dims *d) {
    int font = ufuk_style_font(st), lh = style_line_height(st, font);
    float fs = st->font_size;
    int kind = control_kind(n), w, h = lh + 12;
    if (h < 30) h = 30;
    const char *size = dom_get_attr(n, "size");
    switch (kind) {
    case CT_CHECKBOX: case CT_RADIO: w = h = 16; break;
    case CT_TEXTAREA: {
        const char *cols = dom_get_attr(n, "cols"), *rows = dom_get_attr(n, "rows");
        int c = cols && atoi(cols) > 0 ? atoi(cols) : 20, r = rows && atoi(rows) > 0 ? atoi(rows) : 2;
        w = round_i((float)c * fs * 0.56f) + 18;
        h = r * lh + 12;
        break;
    }
    case CT_SELECT: {
        w = 60;
        for (Node *o = n->first_child; o; o = o->next) {
            Node *opt = o->tag == TAG_OPTGROUP ? o->first_child : o;
            for (; opt; opt = o->tag == TAG_OPTGROUP ? opt->next : NULL) {
                if (opt->tag != TAG_OPTION) continue;
                char *t = dom_text_content(opt);
                int tw = webfont_width(font, t, strlen(t)) + 40;
                free(t);
                if (tw > w) w = tw;
            }
        }
        break;
    }
    case CT_BUTTON: case CT_SUBMIT: case CT_RESET: case CT_FILE: {
        const char *label = control_label(n);
        w = webfont_width(font, label, strlen(label)) + 30;
        break;
    }
    default: {
        int c = size && atoi(size) > 0 ? atoi(size) : 20;
        w = round_i((float)c * fs * 0.56f) + 18;
        break;
    }
    }
    int hpad = px_of(st->padding[S_LEFT], avail) + px_of(st->padding[S_RIGHT], avail) + st->border_w[S_LEFT] + st->border_w[S_RIGHT];
    int vpad = px_of(st->padding[S_TOP], avail) + px_of(st->padding[S_BOTTOM], avail) + st->border_w[S_TOP] + st->border_w[S_BOTTOM];
    if (st->width.kind != L_AUTO && kind != CT_CHECKBOX && kind != CT_RADIO) w = px_of(st->width, avail) + (st->box_sizing_border ? 0 : hpad);
    else if (kind != CT_CHECKBOX && kind != CT_RADIO && (st->bg_set || st->border_set)) w += hpad;
    if (st->height.kind == L_PX && kind != CT_CHECKBOX && kind != CT_RADIO) h = px_of(st->height, 0) + (st->box_sizing_border ? 0 : vpad);
    if (w > avail && avail > 0) w = avail;
    d->w = w; d->h = h;
    d->baseline = kind == CT_CHECKBOX || kind == CT_RADIO ? h - 2 : (h + webfont_ascent(font) - webfont_descent(font)) / 2;
    d->img = NULL;
}

static void svg_dims(Node *n, Style *st, int avail, Dims *d) {
    float vw = 0, vh = 0;
    svg_viewbox(n, &vw, &vh);
    int w = st->width.kind == L_AUTO ? -1 : px_of(st->width, avail), h = st->height.kind == L_PX ? px_of(st->height, 0) : -1;
    if (w < 0 && h < 0) { w = vw > 0 ? round_i(vw) : 300; h = vh > 0 ? round_i(vh) : 150; }
    else if (w < 0) w = vh > 0 ? round_i((float)h * vw / vh) : 300;
    else if (h < 0) h = vw > 0 ? round_i((float)w * vh / vw) : 150;
    clamp_to_avail(st, avail, &w, &h);
    d->w = w; d->h = h; d->baseline = h; d->img = NULL;
}

static void replaced_dims(Node *n, Style *st, int avail, Dims *d) {
    if (n->tag == TAG_IMG) img_dims(n, st, avail, d);
    else if (n->tag == TAG_SVG) svg_dims(n, st, avail, d);
    else ctl_dims(n, st, avail, d);
}

static Box *replaced_box(Node *n, Style *st, int avail, Dims *d) {
    replaced_dims(n, st, avail, d);
    Box *b = new_box(n->tag == TAG_IMG ? BK_IMAGE : n->tag == TAG_SVG ? BK_SVG : BK_CONTROL, n, st);
    b->w = d->w; b->h = d->h; b->image = d->img; b->baseline = d->baseline;
    b->bg_image = bg_image_for(st);
    b->link = nearest_link(n);
    b->ink_b = b->h;
    return b;
}

static void margins4(const Style *st, int base, int m[4]) {
    for (int i = 0; i < 4; i++) m[i] = st->margin[i].kind == L_AUTO ? 0 : px_of(st->margin[i], base);
}

/* ---------------------------------------------------------------- inline items */

enum { IT_WORD, IT_SPACE, IT_NL, IT_BOX, IT_OPEN, IT_CLOSE };
typedef struct {
    uint8_t type, keep, nobreak, valign;
    Node *node, *link;
    Style *st;
    const char *s;
    int len;
    int w16, wmin16, ml16, mr16;
    int asc, desc, dy, font;
    Box *box;
} Item;
typedef struct { Item *v; int n, cap; bool last_space; Node **abs; int nabs, abs_cap; } Items;

static Item *item_add(Items *it, int type) {
    if (it->n == it->cap) {
        int cap = it->cap ? it->cap * 2 : 64;
        Item *v = realloc(it->v, sizeof(Item) * (size_t)cap);
        if (!v) return NULL;
        it->v = v;
        it->cap = cap;
    }
    Item *t = &it->v[it->n++];
    memset(t, 0, sizeof(*t));
    t->type = (uint8_t)type;
    return t;
}

static void text_metrics(Style *st, int font, int *asc, int *desc) {
    int a = webfont_ascent(font), d = webfont_descent(font), lh = style_line_height(st, font);
    *asc = a + (lh - (a + d)) / 2;
    *desc = lh - *asc;
}

static const char *transform_word(const char *s, int len, Style *st, int *out_len) {
    if (!st->uppercase && !st->lowercase) { *out_len = len; return s; }
    char *o = arena_alloc(L.arena, (size_t)len * 2 + 1);
    if (!o) { *out_len = len; return s; }
    int n = 0;
    const char *p = s, *end = s + len;
    while (p < end) {
        const char *start = p;
        uint32_t cp = utf8_next(&p);
        if (!cp) break;
        if (cp < 128) {
            if (st->uppercase && cp >= 'a' && cp <= 'z') cp -= 32;
            if (st->lowercase && cp >= 'A' && cp <= 'Z') cp += 32;
        } else if (st->uppercase) {
            if (cp == 0x131) cp = 'I';
            else if ((cp >= 0xe0 && cp <= 0xfe && cp != 0xf7) || cp == 0x11f || cp == 0x15f) cp -= cp < 0x100 ? 32 : 1;
        } else if (st->lowercase) {
            if (cp == 0x130) cp = 'i';
            else if ((cp >= 0xc0 && cp <= 0xde && cp != 0xd7) || cp == 0x11e || cp == 0x15e) cp += cp < 0x100 ? 32 : 1;
        } else { memcpy(o + n, start, (size_t)(p - start)); n += (int)(p - start); continue; }
        n += uf_put_utf8(o + n, cp);
    }
    o[n] = 0;
    *out_len = n;
    return o;
}

static void add_word(Items *it, Node *tn, Node *link, Style *st, int font, const char *s, int len, bool nobreak) {
    Item *t = item_add(it, IT_WORD);
    if (!t) return;
    int tl;
    s = transform_word(s, len, st, &tl);
    t->s = s; t->len = tl; t->node = tn; t->link = link; t->st = st; t->font = font; t->nobreak = nobreak;
    t->w16 = t->wmin16 = webfont_width16(font, s, tl);
    text_metrics(st, font, &t->asc, &t->desc);
    t->valign = st->valign;
    t->dy = st->valign == VA_SUB ? round_i(st->font_size / 5) : st->valign == VA_SUPER ? -round_i(st->font_size / 3) : 0;
    it->last_space = false;
}
static void add_space(Items *it, Node *tn, Node *link, Style *st, int font, const char *s, int len, bool keep, bool nobreak) {
    Item *t = item_add(it, IT_SPACE);
    if (!t) return;
    t->s = s; t->len = len; t->node = tn; t->link = link; t->st = st; t->font = font; t->keep = keep; t->nobreak = nobreak;
    t->w16 = t->wmin16 = webfont_width16(font, s, len);
    text_metrics(st, font, &t->asc, &t->desc);
    t->valign = st->valign;
    t->dy = st->valign == VA_SUB ? round_i(st->font_size / 5) : st->valign == VA_SUPER ? -round_i(st->font_size / 3) : 0;
}
static void add_newline(Items *it, Style *st) {
    Item *t = item_add(it, IT_NL);
    if (!t) return;
    t->st = st;
    t->font = ufuk_style_font(st);
    text_metrics(st, t->font, &t->asc, &t->desc);
    it->last_space = true;
}

static void add_text(Items *it, Node *tn) {
    Style *st = tn->parent && tn->parent->style ? tn->parent->style : (Style *)css_default_style();
    int font = ufuk_style_font(st), ws = st->white_space;
    bool pre = ws == WS_PRE || ws == WS_PRE_WRAP, nowrap = ws == WS_PRE || ws == WS_NOWRAP;
    Node *link = nearest_link(tn);
    const char *s = tn->text;
    static const char tabs[] = "        ";
    while (*s) {
        if (*s == '\n' && (pre || ws == WS_PRE_LINE)) { add_newline(it, st); s++; continue; }
        if (uf_space(*s)) {
            if (pre) {
                if (*s == '\t') add_space(it, tn, link, st, font, tabs, 8, true, nowrap);
                else if (*s != '\r') add_space(it, tn, link, st, font, " ", 1, true, nowrap);
                s++;
                it->last_space = false;
                continue;
            }
            while (uf_space(*s) && !(*s == '\n' && ws == WS_PRE_LINE)) s++;
            if (!it->last_space) { add_space(it, tn, link, st, font, " ", 1, false, nowrap); it->last_space = true; }
            continue;
        }
        const char *b = s;
        while (*s && !uf_space(*s)) s++;
        add_word(it, tn, link, st, font, b, (int)(s - b), nowrap);
    }
}

/* Builds items until the next block-level element (returned in *blk) or the end. In measure mode no
 * boxes are created; inline-blocks contribute their min and max content widths instead. */
static int build_items(Items *it, Cursor *cur, Node **blk, int avail, bool measure) {
    Node *n;
    int ev;
    while ((ev = next_event(cur, &n)) != EV_END) {
        switch (ev) {
        case EV_TEXT: add_text(it, n); break;
        case EV_OPEN: case EV_CLOSE: {
            Style *st = n->style;
            if (!st) break;
            int m[4], font = ufuk_style_font(st);
            margins4(st, avail, m);
            Item *t = item_add(it, ev == EV_OPEN ? IT_OPEN : IT_CLOSE);
            if (!t) break;
            t->node = n; t->st = st; t->font = font;
            if (ev == EV_OPEN) {
                t->ml16 = m[S_LEFT] * 16;
                t->w16 = (m[S_LEFT] + st->border_w[S_LEFT] + px_of(st->padding[S_LEFT], avail)) * 16;
            } else {
                t->mr16 = m[S_RIGHT] * 16;
                t->w16 = (m[S_RIGHT] + st->border_w[S_RIGHT] + px_of(st->padding[S_RIGHT], avail)) * 16;
            }
            break;
        }
        case EV_ATOM: {
            Style *st = n->style;
            if (n->tag == TAG_BR) { add_newline(it, st); break; }
            int m[4];
            margins4(st, avail, m);
            Item *t = item_add(it, IT_BOX);
            if (!t) break;
            t->node = n; t->st = st; t->link = nearest_link(n); t->valign = st->valign;
            t->ml16 = m[S_LEFT] * 16; t->mr16 = m[S_RIGHT] * 16;
            int fs = (int)st->font_size;
            int bw, bh, base;
            if (replaced_tag(n)) {
                Dims d;
                if (measure) replaced_dims(n, st, avail, &d);
                else { t->box = replaced_box(n, st, avail, &d); }
                bw = d.w; bh = d.h; base = d.baseline;
                t->w16 = t->wmin16 = (bw + m[S_LEFT] + m[S_RIGHT]) * 16;
            } else if (measure) {
                int mn, mx;
                measure_outer(n, &mn, &mx);
                t->w16 = mx * 16; t->wmin16 = mn * 16; t->ml16 = t->mr16 = 0;
                bw = mx; bh = 0; base = 0;
            } else {
                BlockOut bo;
                t->box = layout_block(n, 0, 0, avail > 0 ? avail : 0, -1, true, true, &bo);
                bw = t->box->w; bh = t->box->h;
                base = t->box->baseline > 0 ? t->box->baseline : bh;
                t->w16 = t->wmin16 = (bw + m[S_LEFT] + m[S_RIGHT]) * 16;
            }
            if (!measure && t->box) t->box->link = t->link;
            if (t->valign == VA_MIDDLE) {
                t->asc = bh / 2 + fs / 4 + m[S_TOP]; t->desc = bh - bh / 2 - fs / 4 + m[S_BOTTOM];
            } else {
                t->asc = base + m[S_TOP]; t->desc = bh - base + m[S_BOTTOM];
            }
            t->dy = bh + m[S_TOP] + m[S_BOTTOM]; /* total height, used by top/bottom alignment */
            it->last_space = false;
            break;
        }
        case EV_ABS:
            if (!measure && it->nabs < 256) {
                if (it->nabs == it->abs_cap) {
                    Node **na = realloc(it->abs, sizeof(Node *) * (size_t)(it->abs_cap ? it->abs_cap * 2 : 4));
                    if (!na) break;
                    it->abs = na;
                    it->abs_cap = it->abs_cap ? it->abs_cap * 2 : 4;
                }
                it->abs[it->nabs++] = n;
            }
            break;
        case EV_BLOCK: *blk = n; return EV_BLOCK;
        }
    }
    return EV_END;
}

static bool items_have_content(const Items *it) {
    for (int i = 0; i < it->n; i++) if (it->v[i].type == IT_WORD || it->v[i].type == IT_BOX || it->v[i].type == IT_NL) return true;
    return false;
}

/* ---------------------------------------------------------------- measuring */

static void run_widths(const Items *it, int *rmin, int *rmax) {
    int chunk = 0, line = 0, pending = 0, mn = 0, mx = 0;
    for (int i = 0; i < it->n; i++) {
        const Item *t = &it->v[i];
        switch (t->type) {
        case IT_WORD: chunk += t->w16; line += pending + t->w16; pending = 0; break;
        case IT_SPACE:
            if (t->nobreak) { chunk += t->w16; line += t->w16; break; }
            if (chunk > mn) mn = chunk;
            chunk = 0;
            if (line) pending += t->w16;
            break;
        case IT_OPEN: case IT_CLOSE: chunk += t->w16; line += t->w16; break;
        case IT_BOX:
            if (chunk + t->wmin16 > mn) mn = chunk + t->wmin16;
            chunk = 0;
            line += pending + t->w16; pending = 0;
            break;
        case IT_NL:
            if (chunk > mn) mn = chunk;
            if (line > mx) mx = line;
            chunk = line = pending = 0;
            break;
        }
    }
    if (chunk > mn) mn = chunk;
    if (line > mx) mx = line;
    *rmin = (mn + 15) >> 4;
    *rmax = (mx + 15) >> 4;
}

static void measure_children(Node *n, int *mn, int *mx) {
    Cursor cur = {n, n->first_child, false};
    int lo = 0, hi = 0;
    for (;;) {
        Items it = {0};
        it.last_space = true;
        Node *blk = NULL;
        int ev = build_items(&it, &cur, &blk, 0, true);
        int rmin, rmax;
        run_widths(&it, &rmin, &rmax);
        free(it.v);
        if (rmin > lo) lo = rmin;
        if (rmax > hi) hi = rmax;
        if (ev != EV_BLOCK) break;
        int bmin, bmax;
        measure_outer(blk, &bmin, &bmax);
        if (bmin > lo) lo = bmin;
        if (bmax > hi) hi = bmax;
    }
    *mn = lo;
    *mx = hi;
}

/* Table geometry shared by measuring and layout. */
enum { MAX_COLS = 64, MAX_ROWS = 4000 };
typedef struct {
    Node *node;
    Style *st;
    int row, col, colspan, rowspan, minw, maxw, w, h;
    Box *box;
} Cell;
typedef struct {
    Node *node;
    Style *st;
    int y, h;
    Box *box;
} Row;
typedef struct {
    Cell *cells; int ncells, cell_cap;
    Row *rows; int nrows, row_cap;
    Node *captions[4]; int ncaptions;
    int ncols;
    int colmin[MAX_COLS], colmax[MAX_COLS], colpref[MAX_COLS], colw[MAX_COLS];
    float colpct[MAX_COLS];
    int spacing;
    uint8_t *occ;
} Table;

static void table_free(Table *t) { free(t->cells); free(t->rows); free(t->occ); free(t); }

static void gather_rows(Table *t, Node *parent, int depth) {
    for (Node *c = parent->first_child; c; c = c->next) {
        if (c->type != NODE_ELEMENT || !c->style || c->style->display == DSP_NONE) continue;
        int d = c->style->display;
        if (d == DSP_TABLE_CAPTION) { if (t->ncaptions < 4) t->captions[t->ncaptions++] = c; continue; }
        if (d == DSP_TABLE_ROW) {
            if (t->nrows >= MAX_ROWS) continue;
            if (t->nrows == t->row_cap) {
                int cap = t->row_cap ? t->row_cap * 2 : 16;
                Row *r = realloc(t->rows, sizeof(Row) * (size_t)cap);
                if (!r) continue;
                t->rows = r; t->row_cap = cap;
            }
            Row *r = &t->rows[t->nrows];
            memset(r, 0, sizeof(*r));
            r->node = c; r->st = c->style;
            t->nrows++;
        } else if (depth < 6 && (d == DSP_TABLE_ROW_GROUP || d == DSP_BLOCK || d == DSP_INLINE)) {
            gather_rows(t, c, depth + 1);
        }
    }
}

/* Builds the cell grid (colspan and rowspan) and the min and max content width of every column. */
static Table *table_build(Node *table, int avail) {
    Table *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    Style *ts = table->style;
    t->spacing = ts->collapse ? 0 : ts->spacing;
    gather_rows(t, table, 0);
    /* Cells and the column grid, honouring colspan and rowspan. */
    t->occ = calloc((size_t)(t->nrows ? t->nrows : 1) * MAX_COLS, 1);
    if (!t->occ) { t->nrows = 0; return t; }
    for (int r = 0; r < t->nrows; r++) {
        int col = 0;
        for (Node *c = t->rows[r].node->first_child; c; c = c->next) {
            if (c->type != NODE_ELEMENT || !c->style || c->style->display != DSP_TABLE_CELL) continue;
            while (col < MAX_COLS && t->occ[r * MAX_COLS + col]) col++;
            if (col >= MAX_COLS) break;
            int cs = atoi(dom_get_attr(c, "colspan") ? dom_get_attr(c, "colspan") : "1");
            int rs = atoi(dom_get_attr(c, "rowspan") ? dom_get_attr(c, "rowspan") : "1");
            cs = cs < 1 ? 1 : cs > 32 ? 32 : cs;
            rs = rs < 1 ? 1 : rs > 64 ? 64 : rs;
            if (col + cs > MAX_COLS) cs = MAX_COLS - col;
            if (r + rs > t->nrows) rs = t->nrows - r;
            if (t->ncells == t->cell_cap) {
                int cap = t->cell_cap ? t->cell_cap * 2 : 32;
                Cell *nc = realloc(t->cells, sizeof(Cell) * (size_t)cap);
                if (!nc) continue;
                t->cells = nc; t->cell_cap = cap;
            }
            Cell *cell = &t->cells[t->ncells++];
            memset(cell, 0, sizeof(*cell));
            cell->node = c; cell->st = c->style; cell->row = r; cell->col = col; cell->colspan = cs; cell->rowspan = rs;
            for (int y = r; y < r + rs; y++) for (int x = col; x < col + cs; x++) t->occ[y * MAX_COLS + x] = 1;
            col += cs;
            if (col > t->ncols) t->ncols = col;
        }
    }
    /* Min and max content widths per column. */
    for (int pass = 0; pass < 2; pass++) /* pass 0: single-span cells; pass 1: spanning cells */
        for (int i = 0; i < t->ncells; i++) {
            Cell *c = &t->cells[i];
            if ((c->colspan > 1) != (pass == 1)) continue;
            if (pass == 0) {
                int mn, mx;
                measure_content(c->node, &mn, &mx);
                int extra = px_of(c->st->padding[S_LEFT], avail) + px_of(c->st->padding[S_RIGHT], avail) +
                            c->st->border_w[S_LEFT] + c->st->border_w[S_RIGHT];
                c->minw = mn + extra;
                c->maxw = mx + extra;
                if (c->st->width.kind == L_PX) {
                    int w = round_i(c->st->width.v) + extra;
                    if (w > c->minw) c->maxw = w;
                    else c->maxw = c->minw;
                    if (c->colspan == 1 && w > t->colpref[c->col]) t->colpref[c->col] = w;
                } else if (c->st->width.kind == L_PCT && c->colspan == 1 && c->st->width.v > t->colpct[c->col]) {
                    t->colpct[c->col] = c->st->width.v;
                }
                if (c->colspan == 1) {
                    if (c->minw > t->colmin[c->col]) t->colmin[c->col] = c->minw;
                    if (c->maxw > t->colmax[c->col]) t->colmax[c->col] = c->maxw;
                }
            } else {
                int span_min = 0, span_max = 0;
                for (int x = c->col; x < c->col + c->colspan; x++) { span_min += t->colmin[x]; span_max += t->colmax[x]; }
                span_min += t->spacing * (c->colspan - 1);
                span_max += t->spacing * (c->colspan - 1);
                int need_min = c->minw - span_min, need_max = c->maxw - span_max;
                for (int x = c->col; x < c->col + c->colspan; x++) {
                    if (need_min > 0) t->colmin[x] += need_min / c->colspan + (x == c->col + c->colspan - 1 ? need_min % c->colspan : 0);
                    if (need_max > 0) t->colmax[x] += need_max / c->colspan + (x == c->col + c->colspan - 1 ? need_max % c->colspan : 0);
                }
            }
        }
    for (int x = 0; x < t->ncols; x++) {
        if (t->colpref[x] > t->colmax[x] || (t->colpref[x] > t->colmin[x] && t->colpref[x] < t->colmax[x])) t->colmax[x] = t->colpref[x];
        if (t->colmax[x] < t->colmin[x]) t->colmax[x] = t->colmin[x];
    }
    return t;
}

/* Cell content is measured per cell, so the table's own widths are sums over the columns. */
static void table_totals(const Table *t, int *mn, int *mx) {
    int lo = 0, hi = 0;
    for (int x = 0; x < t->ncols; x++) { lo += t->colmin[x]; hi += t->colmax[x]; }
    int sp = t->spacing * (t->ncols + 1);
    *mn = lo + sp;
    *mx = hi + sp;
}

static void measure_content(Node *n, int *mn, int *mx) {
    if (n->meas_gen == L.gen) { *mn = n->meas_min; *mx = n->meas_max; return; }
    int lo = 0, hi = 0;
    if (L.depth >= MAX_BOX_DEPTH) { *mn = *mx = 0; return; }
    L.depth++;
    if (n->style && n->style->display == DSP_TABLE) {
        Table *t = table_build(n, 0);
        if (t) { table_totals(t, &lo, &hi); table_free(t); }
    } else if (n->style && (n->style->display == DSP_FLEX || n->style->display == DSP_INLINE_FLEX)) measure_flex(n, &lo, &hi);
    else measure_children(n, &lo, &hi);
    L.depth--;
    n->meas_gen = L.gen; n->meas_min = lo; n->meas_max = hi;
    *mn = lo; *mx = hi;
}

/* Outer min/max width of a block-level or atomic child, including its margins, borders and padding. */
static void measure_outer(Node *n, int *mn, int *mx) {
    Style *st = n->style;
    int lo, hi;
    if (replaced_tag(n)) {
        Dims d;
        replaced_dims(n, st, 0, &d);
        lo = hi = d.w;
    } else {
        measure_content(n, &lo, &hi);
        int extra = px_of(st->padding[S_LEFT], 0) + px_of(st->padding[S_RIGHT], 0) + st->border_w[S_LEFT] + st->border_w[S_RIGHT];
        int cextra = st->box_sizing_border ? 0 : extra; /* what a CSS width must be topped up with */
        if (st->width.kind == L_PX) { lo = hi = round_i(st->width.v) + cextra; }
        else if (st->display != DSP_TABLE) { lo += extra; hi += extra; }
        else { lo += st->border_w[S_LEFT] + st->border_w[S_RIGHT]; hi += st->border_w[S_LEFT] + st->border_w[S_RIGHT]; }
        if (st->max_width.kind == L_PX) { int m = round_i(st->max_width.v) + cextra; if (hi > m) hi = m; if (lo > m) lo = m; }
        if (st->min_width.kind == L_PX) { int m = round_i(st->min_width.v) + cextra; if (lo < m) lo = m; if (hi < m) hi = m; }
    }
    int m[4];
    margins4(st, 0, m);
    lo += m[S_LEFT] + m[S_RIGHT];
    hi += m[S_LEFT] + m[S_RIGHT];
    *mn = lo;
    *mx = hi;
}

/* ---------------------------------------------------------------- floats and positioned boxes */

/* The span [*lx, *rx) of the line band [y, y+h) that no float occupies, inside [cx, cx+cw). */
static void floats_extent(int y, int h, int cx, int cw, int *lx, int *rx) {
    *lx = cx; *rx = cx + cw;
    if (!L.floats) return;
    if (h < 1) h = 1;
    for (int i = 0; i < L.floats->n; i++) {
        const FloatRect *f = &L.floats->v[i];
        if (f->y >= y + h || f->y + f->h <= y) continue;
        if (f->left) { if (f->x + f->w > *lx) *lx = f->x + f->w; }
        else if (f->x < *rx) *rx = f->x;
    }
    if (*rx < *lx) *rx = *lx;
}
/* The smallest float bottom edge below y, or -1. */
static int float_next_bottom(int y) {
    int best = -1;
    if (!L.floats) return -1;
    for (int i = 0; i < L.floats->n; i++) {
        int b = L.floats->v[i].y + L.floats->v[i].h;
        if (b > y && (best < 0 || b < best)) best = b;
    }
    return best;
}
/* Where a block with clear: sides (bit 1 left, bit 2 right) may start. */
static int float_clear_y(int y, int sides) {
    if (!L.floats) return y;
    for (int i = 0; i < L.floats->n; i++) {
        const FloatRect *f = &L.floats->v[i];
        if (((sides & 1) && f->left) || ((sides & 2) && !f->left)) if (f->y + f->h > y) y = f->y + f->h;
    }
    return y;
}
static int floats_bottom(const FloatList *fl) {
    int b = 0;
    for (int i = 0; i < fl->n; i++) if (fl->v[i].y + fl->v[i].h > b) b = fl->v[i].y + fl->v[i].h;
    return b;
}
static void float_add(FloatRect r) {
    FloatList *fl = L.floats;
    if (!fl) return;
    if (fl->n == fl->cap) {
        int cap = fl->cap ? fl->cap * 2 : 8;
        FloatRect *v = realloc(fl->v, sizeof(FloatRect) * (size_t)cap);
        if (!v) return;
        fl->v = v; fl->cap = cap;
    }
    fl->v[fl->n++] = r;
}

/* Records an absolutely positioned element; it is placed when its containing block is complete. */
static void register_abs(Node *n, int sx, int sy) {
    ContainingBlock *cb = n->style->position == POS_FIXED || L.ncb < 1 ? &L.cbs[0] : &L.cbs[L.ncb - 1];
    PendingAbs *p = arena_alloc(L.arena, sizeof(*p));
    if (!p) return;
    p->node = n; p->sx = sx; p->sy = sy; p->next = NULL;
    if (cb->tail) cb->tail->next = p; else cb->head = p;
    cb->tail = p;
}

/* Lays out a block-level box of any kind with its margin box starting at x, border box top at y. */
static Box *lay_any(Node *blk, int x, int y, int cw, int forced_bw, bool shrink, BlockOut *out) {
    Style *bs = blk->style;
    if (replaced_tag(blk)) {
        Dims d;
        Box *b = replaced_box(blk, bs, cw, &d);
        int m[4];
        margins4(bs, cw, m);
        b->x = x + m[S_LEFT]; b->y = y;
        out->bottom_margin = m[S_BOTTOM];
        return b;
    }
    if (bs->display == DSP_TABLE) return layout_table(blk, x, y, cw, out);
    return layout_block(blk, x, y, cw, forced_bw, shrink, true, out);
}

static int abs_cmp_z(const PendingAbs *a, const PendingAbs *b) { return a->node->style->z_index - b->node->style->z_index; }

/* Places the pending boxes of a containing block whose padding box is (px, py, pw, ph). */
static void resolve_abs(ContainingBlock *cb, Box *host, int px, int py, int pw, int ph) {
    while (cb->head) {
        /* take the whole current list, ordered by z-index (stable) */
        PendingAbs *list = cb->head, *sorted = NULL;
        cb->head = cb->tail = NULL;
        while (list) {
            PendingAbs *p = list;
            list = list->next;
            PendingAbs **pp = &sorted;
            while (*pp && abs_cmp_z(*pp, p) <= 0) pp = &(*pp)->next;
            p->next = *pp; *pp = p;
        }
        for (PendingAbs *p = sorted; p; p = p->next) {
            Node *n = p->node;
            Style *st = n->style;
            bool repl = replaced_tag(n);
            int m[4];
            margins4(st, pw, m);
            bool hl = st->inset[S_LEFT].kind != L_AUTO, hr = st->inset[S_RIGHT].kind != L_AUTO;
            bool ht = st->inset[S_TOP].kind != L_AUTO, hb = st->inset[S_BOTTOM].kind != L_AUTO;
            int left = px_of(st->inset[S_LEFT], pw), right = px_of(st->inset[S_RIGHT], pw);
            int top = px_of(st->inset[S_TOP], ph), bottom = px_of(st->inset[S_BOTTOM], ph);
            int forced = -1;
            if (!repl && st->width.kind == L_AUTO && hl && hr) { forced = pw - left - right - m[S_LEFT] - m[S_RIGHT]; if (forced < 0) forced = 0; }
            if (!repl && st->display != DSP_TABLE && st->height.kind == L_AUTO && ht && hb) { L.forced_h = ph - top - bottom - m[S_TOP] - m[S_BOTTOM]; if (L.forced_h < 0) L.forced_h = 0; }
            BlockOut bo = {0};
            int room = pw - m[S_LEFT] - m[S_RIGHT];
            if (!hl && !hr) { int r2 = px + pw - p->sx - m[S_LEFT] - m[S_RIGHT]; if (r2 > 0 && r2 < room) room = r2; }
            Box *b = lay_any(n, 0, 0, room > 0 ? room : pw, forced, true, &bo);
            L.forced_h = -1;
            int tx = hl ? px + left + m[S_LEFT] : hr ? px + pw - right - m[S_RIGHT] - b->w : p->sx + m[S_LEFT];
            int ty = ht ? py + top + m[S_TOP] : hb ? py + ph - bottom - m[S_BOTTOM] - b->h : p->sy + m[S_TOP];
            shift_box(b, tx - b->x, ty - b->y);
            if (st->z_index < 0 && host->first) { b->next = host->first; host->first = b; }
            else add_child(host, b);
        }
    }
}

static void place_float(Box *parent, Node *blk, int cx, int cw, int y0) {
    Style *bs = blk->style;
    int m[4];
    margins4(bs, cw, m);
    BlockOut bo = {0};
    Box *b = lay_any(blk, 0, 0, cw, -1, true, &bo);
    int ow = (b->x - 0) + b->w + m[S_RIGHT], oh = b->h + m[S_TOP] + m[S_BOTTOM];
    if (replaced_tag(blk)) ow = b->x + b->w + m[S_RIGHT];
    if (L.floats) for (int i = 0; i < L.floats->n; i++) if (L.floats->v[i].y > y0) y0 = L.floats->v[i].y;
    int lx = cx, rx = cx + cw;
    for (int guard = 0; guard < 64; guard++) {
        floats_extent(y0, oh, cx, cw, &lx, &rx);
        if (rx - lx >= ow) break;
        int nb = float_next_bottom(y0);
        if (nb < 0) break;
        y0 = nb;
    }
    int tx = bs->float_ == FL_RIGHT ? rx - ow : lx;
    shift_box(b, tx, y0 + m[S_TOP] - b->y);
    add_child(parent, b);
    float_add((FloatRect){tx, y0, ow, oh, bs->float_ == FL_LEFT});
}

/* ---------------------------------------------------------------- line layout */

typedef struct { Node *node; Style *st; int start16; } Span;

static bool has_deco(const Style *st) {
    return st->has_bg || st->border_w[0] || st->border_w[1] || st->border_w[2] || st->border_w[3];
}

static int item_text_len(const Item *v, int b, int e) {
    int n = 0;
    for (int k = b; k < e; k++) n += v[k].len;
    return n;
}

/* Lays the items of one inline run into line boxes appended to parent; returns the height used. */
static int lay_lines(Box *parent, Items *it, int cx, int y, int cw, Style *pst, bool *first_line, int *last_baseline) {
    Item *v;
    int n;
    int pfont = ufuk_style_font(pst), strut_asc, strut_desc;
    text_metrics(pst, pfont, &strut_asc, &strut_desc);
    Span stack[32];
    int sp = 0, line_y = y, i = 0;
    while (i < it->n) {
        v = it->v; n = it->n;
        while (i < n && v[i].type == IT_SPACE && !v[i].keep) i++;
        if (i >= n) break;
        int begin = i;
        int lcx = cx, lcw = cw;
        if (L.floats && L.floats->n) { /* floats shorten the line; a line that cannot start beside them drops below */
            int fw16 = 0;
            for (int k = begin; k < n && v[k].type != IT_NL && !(v[k].type == IT_SPACE && !v[k].nobreak && k > begin); k++) fw16 += v[k].w16;
            for (int guard = 0; guard < 64; guard++) {
                int lx, rx;
                floats_extent(line_y, strut_asc + strut_desc, cx, cw, &lx, &rx);
                lcx = lx; lcw = rx - lx;
                int nb;
                if (lcw >= cw || lcw * 16 >= fw16 || (nb = float_next_bottom(line_y)) < 0) break;
                line_y = nb;
            }
        }
        int full16 = lcw * 16;
        int indent16 = *first_line ? px_of(pst->text_indent, cw) * 16 : 0;
        int avail16 = full16 - indent16;
        if (avail16 < 16) avail16 = 16;
        int w = 0, j = begin, brk = -1, brk_w = 0;
        bool forced = false;
        for (; j < n; j++) {
            Item *t = &v[j];
            if (t->type == IT_NL) { forced = true; break; }
            if ((t->type == IT_SPACE && !t->nobreak) || (t->type == IT_BOX && j > begin && v[j - 1].type != IT_OPEN)) { brk = j; brk_w = w; }
            if ((t->type == IT_WORD || t->type == IT_BOX) && w + t->w16 > avail16) {
                if (brk > begin) { j = brk; w = brk_w; break; }
                if (t->type == IT_WORD && !t->nobreak && t->len > 1) {
                    /* One word wider than the line: split it between characters. */
                    int room = avail16 - w, fit = 0, used = 0;
                    const char *p = t->s, *end = t->s + t->len;
                    while (p < end) {
                        const char *q = p;
                        uint32_t cp = utf8_next(&q);
                        int adv = webfont_advance(t->font, cp);
                        if (used + adv > room && fit > 0) break;
                        used += adv; fit = (int)(q - t->s); p = q;
                    }
                    if (fit > 0 && fit < t->len) {
                        Item *nv = item_add(it, IT_WORD); /* grows the array; reload pointers */
                        if (nv) {
                            v = it->v; n = it->n;
                            memmove(&v[j + 2], &v[j + 1], sizeof(Item) * (size_t)(n - j - 2));
                            Item *a = &v[j], *b = &v[j + 1];
                            *b = *a;
                            b->s = a->s + fit; b->len = a->len - fit;
                            b->w16 = b->wmin16 = webfont_width16(b->font, b->s, b->len);
                            a->len = fit;
                            a->w16 = a->wmin16 = webfont_width16(a->font, a->s, a->len);
                            w += a->w16;
                            j++;
                            break;
                        }
                    }
                }
            }
            w += t->w16;
        }
        int end = j;
        while (end > begin && v[end - 1].type == IT_SPACE && !v[end - 1].keep) end--;
        bool content = false;
        for (int k = begin; k < end; k++) if (v[k].type == IT_WORD || v[k].type == IT_BOX || (v[k].type == IT_SPACE && v[k].keep)) content = true;
        i = forced ? j + 1 : j;
        if (!content && !forced) { /* only markers and collapsible spaces: keep the span stack in step */
            for (int k = begin; k < end; k++) {
                Item *t = &v[k];
                if (t->type == IT_OPEN && has_deco(t->st) && sp < 32) stack[sp++] = (Span){t->node, t->st, 0};
                else if (t->type == IT_CLOSE && sp && stack[sp - 1].node == t->node) sp--;
            }
            continue;
        }
        /* Vertical metrics of the line. */
        int asc = strut_asc, desc = strut_desc, need = 0;
        int total16 = 0;
        for (int k = begin; k < end; k++) {
            Item *t = &v[k];
            total16 += t->w16;
            if (t->type == IT_BOX && (t->valign == VA_TOP || t->valign == VA_BOTTOM)) { if (t->dy > need) need = t->dy; continue; }
            if (t->type == IT_WORD || t->type == IT_SPACE) {
                if (t->asc - t->dy > asc) asc = t->asc - t->dy;
                if (t->desc + t->dy > desc) desc = t->desc + t->dy;
            } else if (t->type == IT_BOX) {
                if (t->asc > asc) asc = t->asc;
                if (t->desc > desc) desc = t->desc;
            }
        }
        if (need > asc + desc) desc = need - asc;
        int line_h = asc + desc;
        int free16 = avail16 - total16;
        if (free16 < 0) free16 = 0;
        int off16 = pst->text_align == A_CENTER ? free16 / 2 : pst->text_align == A_RIGHT ? free16 : 0;
        int cursor = lcx * 16 + indent16 + off16;
        Box *line = new_box(BK_LINE, NULL, pst);
        line->x = lcx; line->y = line_y; line->w = lcw; line->h = line_h; line->baseline = asc;
        Box *dfirst = NULL, *dlast = NULL;
        for (int s = 0; s < sp; s++) stack[s].start16 = cursor;
        int baseline_abs = line_y + asc;
        /* Text fragment under construction. */
        int frag_b = -1;
        #define FLUSH_FRAG(upto) do { \
            if (frag_b >= 0) { \
                Item *f0 = &v[frag_b]; \
                int len = item_text_len(v, frag_b, (upto)); \
                char *buf = arena_alloc(L.arena, (size_t)len + 1); \
                int wsum = 0, o = 0; \
                for (int q = frag_b; q < (upto); q++) { if (buf) memcpy(buf + o, v[q].s, (size_t)v[q].len); o += v[q].len; wsum += v[q].w16; } \
                Box *fb = new_box(BK_TEXT, f0->node, f0->st); \
                int fa = webfont_ascent(f0->font), fd = webfont_descent(f0->font); \
                fb->text = buf; fb->len = len; fb->font = f0->font; fb->baseline = fa; fb->link = f0->link; \
                fb->x = (frag_x16 + 8) >> 4; fb->w = (wsum + 15) >> 4; fb->y = baseline_abs + f0->dy - fa; fb->h = fa + fd; \
                fb->ink_b = fb->y + fb->h; \
                add_child(line, fb); \
                frag_b = -1; \
            } } while (0)
        int frag_x16 = 0;
        for (int k = begin; k < end; k++) {
            Item *t = &v[k];
            bool textual = t->type == IT_WORD || t->type == IT_SPACE;
            if (frag_b >= 0 && (!textual || t->node != v[frag_b].node || t->link != v[frag_b].link || t->dy != v[frag_b].dy)) FLUSH_FRAG(k);
            switch (t->type) {
            case IT_OPEN:
                if (has_deco(t->st) && sp < 32) stack[sp++] = (Span){t->node, t->st, cursor + t->ml16};
                cursor += t->w16;
                break;
            case IT_CLOSE:
                if (sp && stack[sp - 1].node == t->node) {
                    Span *sx = &stack[--sp];
                    int f = ufuk_style_font(sx->st);
                    int pt = px_of(sx->st->padding[S_TOP], cw), pb = px_of(sx->st->padding[S_BOTTOM], cw);
                    Box *d = new_box(BK_DECO, sx->node, sx->st);
                    d->x = (sx->start16 + 8) >> 4;
                    d->w = ((cursor + t->w16 - t->mr16 - sx->start16) + 15) >> 4;
                    d->y = baseline_abs - webfont_ascent(f) - pt - sx->st->border_w[S_TOP];
                    d->h = webfont_ascent(f) + webfont_descent(f) + pt + pb + sx->st->border_w[S_TOP] + sx->st->border_w[S_BOTTOM];
                    d->ink_b = d->y + d->h;
                    if (dlast) dlast->next = d; else dfirst = d;
                    dlast = d;
                }
                cursor += t->w16;
                break;
            case IT_WORD: case IT_SPACE:
                if (frag_b < 0) { frag_b = k; frag_x16 = cursor; }
                cursor += t->w16;
                break;
            case IT_BOX: {
                Box *b = t->box;
                if (b && b != &oom_box) {
                    int bx = (cursor + t->ml16 + 8) >> 4, by;
                    int top_margin = t->st->margin[S_TOP].kind == L_AUTO ? 0 : px_of(t->st->margin[S_TOP], cw);
                    if (t->valign == VA_TOP) by = line_y + top_margin;
                    else if (t->valign == VA_BOTTOM) by = line_y + line_h - b->h - (t->dy - b->h - top_margin);
                    else if (t->valign == VA_MIDDLE) by = baseline_abs - (int)(t->st->font_size / 4) - b->h / 2;
                    else by = baseline_abs - (b->baseline > 0 ? b->baseline : b->h);
                    shift_box(b, bx, by);
                    add_child(line, b);
                }
                cursor += t->w16;
                break;
            }
            }
        }
        FLUSH_FRAG(end);
        #undef FLUSH_FRAG
        for (int s = 0; s < sp; s++) { /* spans that continue on the next line end here */
            Span *sx = &stack[s];
            int f = ufuk_style_font(sx->st);
            int pt = px_of(sx->st->padding[S_TOP], cw), pb = px_of(sx->st->padding[S_BOTTOM], cw);
            Box *d = new_box(BK_DECO, sx->node, sx->st);
            d->x = (sx->start16 + 8) >> 4;
            d->w = ((cursor - sx->start16) + 15) >> 4;
            d->y = baseline_abs - webfont_ascent(f) - pt - sx->st->border_w[S_TOP];
            d->h = webfont_ascent(f) + webfont_descent(f) + pt + pb + sx->st->border_w[S_TOP] + sx->st->border_w[S_BOTTOM];
            d->ink_b = d->y + d->h;
            if (dlast) dlast->next = d; else dfirst = d;
            dlast = d;
        }
        if (dfirst) {
            dlast->next = line->first;
            if (!line->first) line->last = dlast;
            line->first = dfirst;
            for (Box *q = dfirst; q; q = q->next) if (!q->next) line->last = q;
        }
        line->ink_b = line_y + line_h;
        add_child(parent, line);
        *last_baseline = line_y + asc;
        line_y += line_h;
        *first_line = false;
    }
    return line_y - y;
}

/* ---------------------------------------------------------------- blocks */

typedef struct { int y, pending; bool first, absorb_top, first_line; int last_baseline; } Flow;

static bool block_collapses_top(const Style *st, bool bfc) {
    return !bfc && st->padding[S_TOP].kind == L_PX && px_of(st->padding[S_TOP], 0) == 0 && st->padding[S_TOP].kind != L_PCT &&
           st->border_w[S_TOP] == 0 && !st->overflow_hidden;
}

static Node *first_flow_block(Node *n) {
    for (Node *c = n->first_child; c; c = c->next) {
        if (c->type == NODE_TEXT) {
            for (const char *s = c->text; s && *s; s++) if (!uf_space(*s)) return NULL;
            continue;
        }
        if (c->type != NODE_ELEMENT) continue;
        int k = classify(c);
        if (k == K_SKIP || k == K_ABS) continue;
        return k == K_BLOCK && !c->style->float_ ? c : NULL;
    }
    return NULL;
}

static int top_margin_of(Node *n, int cw, int depth) {
    Style *st = n->style;
    int mt = st->margin[S_TOP].kind == L_AUTO ? 0 : px_of(st->margin[S_TOP], cw);
    if (depth < 40 && (st->display == DSP_BLOCK || st->display == DSP_LIST_ITEM) && block_collapses_top(st, false) &&
        !replaced_tag(n)) {
        Node *c = first_flow_block(n);
        if (c && c->style) {
            bool plain = (c->style->display == DSP_BLOCK || c->style->display == DSP_LIST_ITEM) && !replaced_tag(c);
            int cm = plain ? top_margin_of(c, cw, depth + 1) : c->style->margin[S_TOP].kind == L_AUTO ? 0 : px_of(c->style->margin[S_TOP], cw);
            mt = combine(mt, cm);
        }
    }
    return mt;
}

static void layout_children(Box *parent, Node *n, int cx, int cw, Flow *f) {
    Cursor cur = {n, n->first_child, false};
    Style *pst = n->style;
    for (;;) {
        Items it = {0};
        it.last_space = true;
        Node *blk = NULL;
        int ev = build_items(&it, &cur, &blk, cw, false);
        for (int i = 0; i < it.nabs; i++) register_abs(it.abs[i], cx, f->y + (f->first ? 0 : f->pending));
        free(it.abs);
        if (items_have_content(&it)) {
            f->y += f->pending;
            f->pending = 0;
            int lb = 0;
            f->y += lay_lines(parent, &it, cx, f->y, cw, pst, &f->first_line, &lb);
            if (lb) f->last_baseline = lb;
            f->first = false;
        }
        free(it.v);
        if (ev != EV_BLOCK) break;

        Style *bs = blk->style;
        if (bs->float_) { place_float(parent, blk, cx, cw, f->y + (f->first ? 0 : f->pending)); continue; }
        int mt = top_margin_of(blk, cw, 0), mb;
        int gap = f->first && f->absorb_top ? 0 : (f->first ? mt : combine(f->pending, mt));
        int by = f->y + gap;
        if (bs->clear) {
            int cy = float_clear_y(by, bs->clear);
            if (cy > by) { by = cy; f->pending = 0; }
        }
        int bx = cx, bw = cw;
        if (L.floats && L.floats->n && !replaced_tag(blk) && (bs->overflow_hidden || bs->display == DSP_FLEX || bs->display == DSP_TABLE)) {
            int lx, rx; /* a box that cannot overlap floats goes beside them */
            floats_extent(by, 1, cx, cw, &lx, &rx);
            if (lx > cx || rx < cx + cw) { bx = lx; bw = rx - lx; }
        }
        Box *child;
        BlockOut bo = {0};
        if (replaced_tag(blk)) {
            Dims d;
            child = replaced_box(blk, bs, cw, &d);
            int m[4];
            margins4(bs, cw, m);
            int free_w = cw - d.w - m[S_LEFT] - m[S_RIGHT], ml = m[S_LEFT];
            if (free_w > 0 && bs->margin[S_LEFT].kind == L_AUTO) ml = bs->margin[S_RIGHT].kind == L_AUTO ? free_w / 2 : free_w;
            child->x = cx + ml; child->y = by;
            bo.bottom_margin = m[S_BOTTOM];
        } else if (bs->display == DSP_TABLE) {
            child = layout_table(blk, bx, by, bw, &bo);
        } else {
            child = layout_block(blk, bx, by, bw, -1, false, false, &bo);
        }
        mb = bo.bottom_margin;
        add_child(parent, child);
        bool empty = child->h == 0 && !child->first && child->kind == BK_BLOCK;
        if (empty && !(f->first && f->absorb_top)) {
            f->pending = combine(combine(f->first ? 0 : f->pending, mt), mb);
        } else {
            f->y = by + child->h;
            f->pending = mb;
        }
        f->first = false;
        f->first_line = false;
    }
}

static int first_baseline(const Box *b, const Box *top) {
    for (const Box *c = b->first; c; c = c->next) {
        if (c->kind == BK_LINE) return c->y + c->baseline - top->y;
        if (c->kind == BK_BLOCK) { int r = first_baseline(c, top); if (r >= 0) return r; }
    }
    return -1;
}
static int last_baseline_of(const Box *b, const Box *top) {
    int found = -1;
    for (const Box *c = b->first; c; c = c->next) {
        if (c->kind == BK_LINE) found = c->y + c->baseline - top->y;
        else if (c->kind == BK_BLOCK) { int r = last_baseline_of(c, top); if (r >= 0) found = r; }
    }
    return found;
}

static int list_ordinal(Node *n) {
    Node *p = n->parent;
    int idx = 0;
    const char *start = p ? dom_get_attr(p, "start") : NULL;
    int first = start ? atoi(start) : 1;
    idx = first - 1;
    for (Node *c = p ? p->first_child : NULL; c; c = c->next) {
        if (c->type != NODE_ELEMENT || !c->style || c->style->display != DSP_LIST_ITEM) continue;
        const char *val = dom_get_attr(c, "value");
        if (val) idx = atoi(val) - 1;
        idx++;
        if (c == n) return idx;
    }
    return idx;
}

/* ---------------------------------------------------------------- flexbox */

typedef struct {
    Node *node, *text;                  /* an element, or a text node that forms an anonymous item */
    Style *st;
    int m[4];                           /* margins (auto counted as 0) */
    bool am[4];                         /* auto margins */
    int basis, minm, maxm, mnb, mxb;    /* main axis: flex basis, min and max main size; border-box content widths */
    int main, cross;                    /* resolved border-box sizes */
    float grow, shrink;
    int order, idx;
    bool frozen, repl;
    Box *box;
} FItem;

static int fitem_cmp(const void *a, const void *b) {
    const FItem *x = a, *y = b;
    return x->order != y->order ? (x->order < y->order ? -1 : 1) : x->idx - y->idx;
}

static void text_widths(Node *tn, int *mn, int *mx) {
    Items it = {0};
    it.last_space = true;
    add_text(&it, tn);
    run_widths(&it, mn, mx);
    free(it.v);
}

static bool flex_item_node(Node *c) {
    if (c->type == NODE_TEXT) {
        for (const char *s = c->text; s && *s; s++) if (!uf_space(*s)) return true;
        return false;
    }
    if (c->type != NODE_ELEMENT) return false;
    int k = classify(c);
    return k != K_SKIP && k != K_ABS;
}

static void measure_flex(Node *n, int *mn, int *mx) {
    Style *st = n->style;
    bool col = st->flex_dir >= FD_COLUMN;
    int gap = col ? st->row_gap : st->col_gap, count = 0, lo = 0, hi = 0, sum_lo = 0, sum_hi = 0;
    for (Node *c = n->first_child; c; c = c->next) {
        if (!flex_item_node(c)) continue;
        int a, b;
        if (c->type == NODE_TEXT) text_widths(c, &a, &b); else measure_outer(c, &a, &b);
        sum_lo += a; sum_hi += b;
        if (a > lo) lo = a;
        if (b > hi) hi = b;
        count++;
    }
    if (col) { *mn = lo; *mx = hi; return; }
    int g = count > 1 ? gap * (count - 1) : 0;
    *mx = sum_hi + g;
    *mn = st->flex_wrap ? lo : sum_lo + g;
}

static bool fa_start(int a) { return a == FA_AUTO || a == FA_START || a == FA_STRETCH || a == FA_BASELINE; }

/* Shared by both axes: distributes the free space of one line over the items' main sizes. */
static void flex_resolve(FItem *v, int n, int space, int gap) {
    long total = 0;
    for (int i = 0; i < n; i++) { v[i].main = v[i].basis < v[i].minm ? v[i].minm : v[i].basis > v[i].maxm ? v[i].maxm : v[i].basis; v[i].frozen = false; }
    for (int i = 0; i < n; i++) total += v[i].main + v[i].m[0] + v[i].m[1];
    total += gap * (n > 1 ? n - 1 : 0);
    bool growing = space - total >= 0;
    for (int iter = 0; iter < 8; iter++) {
        long used = gap * (n > 1 ? n - 1 : 0);
        float tg = 0, ts = 0;
        for (int i = 0; i < n; i++) {
            used += v[i].m[0] + v[i].m[1] + (v[i].frozen ? v[i].main : v[i].basis);
            if (!v[i].frozen) { tg += v[i].grow; ts += v[i].shrink * (float)v[i].basis; }
        }
        float freesp = (float)(space - used);
        int viol = 0;
        int *tent = malloc(sizeof(int) * (size_t)n);
        if (!tent) return;
        bool any = false;
        for (int i = 0; i < n; i++) {
            if (v[i].frozen) continue;
            float t = (float)v[i].basis;
            if (growing) { if (tg > 0) t += freesp * v[i].grow / tg; }
            else if (ts > 0) t += freesp * v[i].shrink * (float)v[i].basis / ts;
            int ti = round_i(t), c = ti < v[i].minm ? v[i].minm : ti > v[i].maxm ? v[i].maxm : ti;
            if (c < 0) c = 0;
            tent[i] = c;
            viol += c - ti;
            any = true;
        }
        if (!any) { free(tent); break; }
        bool froze = false;
        for (int i = 0; i < n; i++) {
            if (v[i].frozen) continue;
            int t0 = tent[i];
            v[i].main = t0;
            bool bad = (viol > 0 && t0 > v[i].basis && t0 == v[i].minm) || (viol < 0 && t0 == v[i].maxm) || (viol == 0 && (t0 == v[i].minm || t0 == v[i].maxm));
            if (viol == 0 || bad) { if (viol != 0) { v[i].frozen = true; froze = true; } }
        }
        free(tent);
        if (viol == 0 || !froze) break;
    }
}

/* Lays out the children of a flex container whose content box starts at (cx, top) and is cw wide.
 * def_h is the container's definite content height (-1: auto), min_h a lower bound for it. Returns
 * the y where the content ends. */
static int layout_flex(Box *b, Node *n, int cx, int cw, int top, int def_h, int min_h) {
    Style *st = n->style;
    bool col = st->flex_dir >= FD_COLUMN, rev = st->flex_dir & 1, wrap = st->flex_wrap && !col;
    int gap_m = col ? st->row_gap : st->col_gap, gap_c = col ? st->col_gap : st->row_gap;
    FItem *v = NULL;
    int cnt = 0, cap = 0;
    for (Node *c = n->first_child; c; c = c->next) {
        if (c->type == NODE_ELEMENT && c->style && classify(c) == K_ABS) { register_abs(c, cx, top); continue; }
        if (!flex_item_node(c)) continue;
        if (cnt == cap) {
            FItem *nv = realloc(v, sizeof(FItem) * (size_t)(cap ? cap * 2 : 16));
            if (!nv) break;
            v = nv; cap = cap ? cap * 2 : 16;
        }
        FItem *it = &v[cnt];
        memset(it, 0, sizeof(*it));
        it->idx = cnt++;
        if (c->type == NODE_TEXT) {
            it->text = c; it->st = n->style; it->grow = 0; it->shrink = 1; it->maxm = 1 << 24;
            continue;
        }
        it->node = c; it->st = c->style;
        Style *cs = c->style;
        it->order = cs->order; it->grow = cs->flex_grow; it->shrink = cs->flex_shrink;
        it->repl = replaced_tag(c);
        if (it->repl) it->shrink = 0;
        for (int s = 0; s < 4; s++) { it->am[s] = cs->margin[s].kind == L_AUTO; it->m[s] = it->am[s] ? 0 : px_of(cs->margin[s], cw); }
    }
    if (!cnt) { free(v); return top; }
    qsort(v, (size_t)cnt, sizeof(FItem), fitem_cmp);
    /* Re-map margins to (main start, main end, cross start, cross end) and gather intrinsic sizes. */
    for (int i = 0; i < cnt; i++) {
        FItem *it = &v[i];
        int ml = it->m[S_LEFT], mr = it->m[S_RIGHT], mt = it->m[S_TOP], mb = it->m[S_BOTTOM];
        bool aml = it->am[S_LEFT], amr = it->am[S_RIGHT], amt = it->am[S_TOP], amb = it->am[S_BOTTOM];
        if (col) { it->m[0] = mt; it->m[1] = mb; it->m[2] = ml; it->m[3] = mr; it->am[0] = amt; it->am[1] = amb; it->am[2] = aml; it->am[3] = amr; }
        else { it->m[0] = ml; it->m[1] = mr; it->m[2] = mt; it->m[3] = mb; it->am[0] = aml; it->am[1] = amr; it->am[2] = amt; it->am[3] = amb; }
        it->minm = 0; it->maxm = 1 << 24;
        Style *cs = it->st;
        if (it->text) { text_widths(it->text, &it->mnb, &it->mxb); if (!col) { it->basis = it->mxb; it->minm = it->mnb; } continue; }
        if (it->repl) {
            Dims d;
            replaced_dims(it->node, cs, cw, &d);
            it->mnb = it->mxb = d.w;
            if (!col) { it->basis = d.w; it->minm = d.w; }
            continue;
        }
        int a, bb;
        measure_outer(it->node, &a, &bb);
        it->mnb = a - ml - mr; it->mxb = bb - ml - mr;
        if (it->mnb < 0) it->mnb = 0;
        if (it->mxb < it->mnb) it->mxb = it->mnb;
        if (col) continue;
        int hpad = px_of(cs->padding[S_LEFT], cw) + px_of(cs->padding[S_RIGHT], cw) + cs->border_w[S_LEFT] + cs->border_w[S_RIGHT];
        int adj = cs->box_sizing_border ? 0 : hpad;
        if (cs->flex_basis.kind != L_AUTO) it->basis = px_of(cs->flex_basis, cw) + adj;
        else if (cs->width.kind != L_AUTO) it->basis = px_of(cs->width, cw) + adj;
        else it->basis = it->mxb;
        if (cs->min_width.kind != L_AUTO && cs->min_width.v > 0) it->minm = px_of(cs->min_width, cw) + adj;
        else if (!cs->overflow_hidden) it->minm = cs->width.kind == L_PX && px_of(cs->width, cw) + adj < it->mnb ? px_of(cs->width, cw) + adj : it->mnb;
        if (cs->max_width.kind != L_AUTO) it->maxm = px_of(cs->max_width, cw) + adj;
        if (it->minm > it->maxm) it->minm = it->maxm;
        if (it->basis < 0) it->basis = 0;
    }
    int y = top;
    if (!col) {
        /* ---- row: split into lines, resolve main sizes, lay out, align ---- */
        int i = 0, nlines = 0;
        while (i < cnt) {
            int j = i, used = 0;
            while (j < cnt) {
                int outer = (v[j].basis < v[j].minm ? v[j].minm : v[j].basis) + v[j].m[0] + v[j].m[1];
                if (wrap && j > i && used + gap_m + outer > cw) break;
                used += (j > i ? gap_m : 0) + outer;
                j++;
            }
            int n_l = j - i;
            FItem *ln = &v[i];
            flex_resolve(ln, n_l, cw, gap_m);
            /* lay out and measure cross sizes */
            int cross = 0, line_asc = 0, line_desc = 0;
            for (int k = 0; k < n_l; k++) {
                FItem *it = &ln[k];
                int outer_pad = 0; (void)outer_pad;
                if (it->text) {
                    Items its = {0};
                    its.last_space = true;
                    add_text(&its, it->text);
                    Box *bx = new_box(BK_BLOCK, NULL, (Style *)css_default_style());
                    bool fl = true; int lb = 0;
                    int hh = lay_lines(bx, &its, 0, 0, it->main, n->style, &fl, &lb);
                    free(its.v);
                    bx->w = it->main; bx->h = hh; bx->baseline = lb;
                    it->box = bx;
                } else if (it->repl) {
                    Dims d;
                    it->box = replaced_box(it->node, it->st, cw, &d);
                    it->main = d.w;
                } else {
                    BlockOut bo;
                    it->box = lay_any(it->node, 0, 0, cw, it->main, false, &bo);
                }
                it->cross = it->box->h;
                int outc = it->cross + it->m[2] + it->m[3];
                int al = it->node && it->st->align_self != FA_AUTO ? it->st->align_self : st->align_items;
                if (al == FA_BASELINE && !it->am[2] && !it->am[3]) {
                    int base = (it->box->baseline > 0 ? it->box->baseline : it->box->h) + it->m[2];
                    if (base > line_asc) line_asc = base;
                    if (outc - base > line_desc) line_desc = outc - base;
                }
                if (outc > cross) cross = outc;
            }
            if (line_asc + line_desc > cross) cross = line_asc + line_desc;
            if (nlines == 0 && !wrap) {
                if (def_h >= 0) cross = def_h;
                else if (min_h > cross) cross = min_h;
            } else if (nlines == 0 && wrap && i + n_l >= cnt) { if (def_h >= 0) cross = def_h; else if (min_h > cross) cross = min_h; }
            /* main axis placement */
            int total = gap_m * (n_l > 1 ? n_l - 1 : 0), autos = 0;
            for (int k = 0; k < n_l; k++) {
                total += ln[k].main + ln[k].m[0] + ln[k].m[1];
                autos += ln[k].am[0] + ln[k].am[1];
            }
            int freesp = cw - total, extra_gap = 0, lead = 0;
            int jc = st->justify;
            if (rev) jc = jc == FA_END ? FA_START : fa_start(jc) ? FA_END : jc;
            if (freesp > 0) {
                if (autos == 0) {
                    if (jc == FA_END) lead = freesp;
                    else if (jc == FA_CENTER) lead = freesp / 2;
                    else if (jc == FA_BETWEEN && n_l > 1) extra_gap = freesp / (n_l - 1);
                    else if (jc == FA_AROUND) { extra_gap = freesp / n_l; lead = extra_gap / 2; }
                    else if (jc == FA_EVENLY) { extra_gap = freesp / (n_l + 1); lead = extra_gap; }
                }
            }
            int auto_each = autos && freesp > 0 ? freesp / autos : 0, auto_rem = autos && freesp > 0 ? freesp - auto_each * autos : 0;
            int x = cx + lead;
            if (rev) x = cx + cw - lead;
            for (int kk = 0; kk < n_l; kk++) {
                FItem *it = &ln[rev ? n_l - 1 - kk : kk];
                int ms = it->m[0], me = it->m[1];
                if (it->am[0]) { ms += auto_each + (auto_rem > 0 ? 1 : 0); if (auto_rem > 0) auto_rem--; }
                if (it->am[1]) { me += auto_each + (auto_rem > 0 ? 1 : 0); if (auto_rem > 0) auto_rem--; }
                int left;
                if (rev) { left = x - ms - it->main; x = left - me - gap_m - extra_gap; } /* reverse: the start margin is on the right */
                else { left = x + ms; x += ms + it->main + me + gap_m + extra_gap; }
                /* cross position and stretching */
                int al = it->node && it->st->align_self != FA_AUTO ? it->st->align_self : st->align_items;
                int top_m = it->m[2], bot_m = it->m[3], ty;
                int avail = cross - it->cross - top_m - bot_m;
                bool stretch = (al == FA_AUTO || al == FA_STRETCH) && !it->am[2] && !it->am[3] && (!it->node || (it->st->height.kind == L_AUTO && !it->repl));
                if (it->am[2] || it->am[3]) {
                    if (it->am[2] && it->am[3]) ty = y + top_m + avail / 2;
                    else if (it->am[2]) ty = y + top_m + avail;
                    else ty = y + top_m;
                } else if (stretch && avail > 0 && it->node) {
                    int nh = cross - top_m - bot_m;
                    if (it->st->display == DSP_FLEX && L.relayouts < 4000) {
                        L.relayouts++;
                        BlockOut bo;
                        L.forced_h = nh;
                        it->box = lay_any(it->node, 0, 0, cw, it->main, false, &bo);
                        L.forced_h = -1;
                    } else it->box->h = nh;
                    ty = y + top_m;
                } else if (al == FA_END) ty = y + top_m + avail;
                else if (al == FA_CENTER) ty = y + top_m + avail / 2;
                else if (al == FA_BASELINE) ty = y + line_asc - ((it->box->baseline > 0 ? it->box->baseline : it->box->h));
                else ty = y + top_m;
                shift_box(it->box, left - it->box->x, ty - it->box->y);
                add_child(b, it->box);
            }
            y += cross;
            nlines++;
            i = j;
            if (i < cnt) y += gap_c;
        }
        free(v);
        return y;
    }
    /* ---- column: lay items out at their cross size, then distribute the height ---- */
    int total = 0;
    for (int i = 0; i < cnt; i++) {
        FItem *it = &v[i];
        int al = it->node && it->st->align_self != FA_AUTO ? it->st->align_self : st->align_items;
        bool stretch = (al == FA_AUTO || al == FA_STRETCH) && !it->am[2] && !it->am[3] && (!it->node || it->st->width.kind == L_AUTO);
        int room = cw - it->m[2] - it->m[3];
        if (it->text) {
            Items its = {0};
            its.last_space = true;
            add_text(&its, it->text);
            Box *bx = new_box(BK_BLOCK, NULL, (Style *)css_default_style());
            bool fl = true; int lb = 0;
            int hh = lay_lines(bx, &its, 0, 0, room, n->style, &fl, &lb);
            free(its.v);
            bx->w = room; bx->h = hh; bx->baseline = lb;
            it->box = bx;
        } else if (it->repl) {
            Dims d;
            it->box = replaced_box(it->node, it->st, cw, &d);
        } else {
            BlockOut bo;
            it->box = lay_any(it->node, 0, 0, cw, stretch ? room : -1, !stretch, &bo);
        }
        int hpadv = it->node ? px_of(it->st->padding[S_TOP], cw) + px_of(it->st->padding[S_BOTTOM], cw) + it->st->border_w[S_TOP] + it->st->border_w[S_BOTTOM] : 0;
        it->cross = it->box->w;
        it->basis = it->box->h;
        it->minm = it->node && !it->st->overflow_hidden ? it->box->h : 0;
        if (it->node && it->st->flex_basis.kind == L_PX) it->basis = px_of(it->st->flex_basis, def_h >= 0 ? def_h : 0) + (it->st->box_sizing_border ? 0 : hpadv);
        total += it->basis + it->m[0] + it->m[1];
    }
    int space = def_h >= 0 ? def_h : min_h > total ? min_h : -1;
    int measured = total + gap_m * (cnt > 1 ? cnt - 1 : 0);
    if (space < 0) space = measured;
    flex_resolve(v, cnt, space, gap_m);
    int used = gap_m * (cnt > 1 ? cnt - 1 : 0), autos = 0;
    for (int i = 0; i < cnt; i++) { used += v[i].main + v[i].m[0] + v[i].m[1]; autos += v[i].am[0] + v[i].am[1]; }
    int freesp = space - used, lead = 0, extra_gap = 0;
    int jc = st->justify;
    if (rev) jc = jc == FA_END ? FA_START : fa_start(jc) ? FA_END : jc;
    if (freesp > 0 && !autos) {
        if (jc == FA_END) lead = freesp;
        else if (jc == FA_CENTER) lead = freesp / 2;
        else if (jc == FA_BETWEEN && cnt > 1) extra_gap = freesp / (cnt - 1);
        else if (jc == FA_AROUND) { extra_gap = freesp / cnt; lead = extra_gap / 2; }
        else if (jc == FA_EVENLY) { extra_gap = freesp / (cnt + 1); lead = extra_gap; }
    }
    int auto_each = autos && freesp > 0 ? freesp / autos : 0;
    int pos = top + lead;
    if (rev) pos = top + space - lead;
    for (int kk = 0; kk < cnt; kk++) {
        FItem *it = &v[rev ? cnt - 1 - kk : kk];
        int ms = it->m[0] + (it->am[0] ? auto_each : 0), me = it->m[1] + (it->am[1] ? auto_each : 0);
        int ty;
        if (rev) { pos -= ms + it->main + me; ty = pos + me; pos -= gap_m + extra_gap; }
        else { ty = pos + ms; pos += ms + it->main + me + gap_m + extra_gap; }
        if (it->main > it->box->h && it->node) {
            if (it->st->display == DSP_FLEX && L.relayouts < 4000) {
                L.relayouts++;
                BlockOut bo;
                int al0 = it->st->align_self != FA_AUTO ? it->st->align_self : st->align_items;
                bool stretch = (al0 == FA_AUTO || al0 == FA_STRETCH) && it->st->width.kind == L_AUTO;
                L.forced_h = it->main;
                it->box = lay_any(it->node, 0, 0, cw, stretch ? cw - it->m[2] - it->m[3] : -1, !stretch, &bo);
                L.forced_h = -1;
            } else it->box->h = it->main;
        } else if (it->main > it->box->h) it->box->h = it->main;
        int al = it->node && it->st->align_self != FA_AUTO ? it->st->align_self : st->align_items;
        int freec = cw - it->box->w - it->m[2] - it->m[3], tx = cx + it->m[2];
        if (it->am[2] && it->am[3]) tx = cx + it->m[2] + freec / 2;
        else if (it->am[2]) tx = cx + it->m[2] + freec;
        else if (al == FA_END) tx = cx + it->m[2] + freec;
        else if (al == FA_CENTER) tx = cx + it->m[2] + freec / 2;
        shift_box(it->box, tx - it->box->x, ty - it->box->y);
        add_child(b, it->box);
    }
    free(v);
    y = top + (def_h >= 0 ? def_h : used);
    if (def_h < 0 && min_h > used) y = top + min_h;
    return y;
}

static Box *layout_block(Node *n, int x, int y, int cw, int forced_bw, bool shrink, bool bfc, BlockOut *out) {
    Style *st = n->style;
    Box *b = new_box(BK_BLOCK, n, st);
    b->bg_image = bg_image_for(st);
    int forced_h = L.forced_h;
    L.forced_h = -1;
    if (L.depth >= MAX_BOX_DEPTH) { b->x = x; b->y = y; out->bottom_margin = 0; return b; }
    L.depth++;
    int m[4];
    margins4(st, cw, m);
    int pl = px_of(st->padding[S_LEFT], cw), pr = px_of(st->padding[S_RIGHT], cw);
    int pt = px_of(st->padding[S_TOP], cw), pb = px_of(st->padding[S_BOTTOM], cw);
    int bl = st->border_w[S_LEFT], br = st->border_w[S_RIGHT], bt = st->border_w[S_TOP], bb = st->border_w[S_BOTTOM];
    int hpad = pl + pr + bl + br, content_w;
    int vpad = pt + pb + bt + bb;
    int adj = st->box_sizing_border ? hpad : 0; /* what a CSS width includes beyond the content box */
    int ml = m[S_LEFT], mr = m[S_RIGHT];
    bool is_flex = st->display == DSP_FLEX || st->display == DSP_INLINE_FLEX;
    if (forced_bw >= 0) {
        content_w = forced_bw - hpad;
        ml = mr = 0;
    } else {
        bool auto_l = st->margin[S_LEFT].kind == L_AUTO, auto_r = st->margin[S_RIGHT].kind == L_AUTO;
        if (st->width.kind != L_AUTO) content_w = px_of(st->width, cw) - adj;
        else if (shrink) {
            int mn, mx;
            measure_content(n, &mn, &mx);
            int room = cw - ml - mr - hpad;
            content_w = mx < room ? mx : room;
            if (content_w < mn) content_w = mn;
        } else content_w = cw - ml - mr - hpad;
        if (st->max_width.kind != L_AUTO) { int mw = px_of(st->max_width, cw) - adj; if (content_w > mw) content_w = mw; }
        if (st->min_width.kind != L_AUTO) { int mw = px_of(st->min_width, cw) - adj; if (content_w < mw) content_w = mw; }
        int free_w = cw - ml - mr - content_w - hpad;
        if (free_w > 0 && st->width.kind != L_AUTO) {
            if (auto_l && auto_r) { ml = free_w / 2; mr = free_w - ml; }
            else if (auto_l) ml = free_w;
            else if (auto_r) mr = free_w;
        } else if (free_w > 0 && (auto_l || auto_r) && st->max_width.kind != L_AUTO) {
            if (auto_l && auto_r) { ml = free_w / 2; mr = free_w - ml; } else if (auto_l) ml = free_w;
        }
    }
    if (content_w < 0) content_w = 0;
    b->x = x + ml;
    b->y = y;
    b->w = content_w + hpad;
    int cx = b->x + bl + pl;
    /* The height the box is known to have before its content is laid out, for percentages inside it. */
    int def_h = -1, vadj = st->box_sizing_border ? vpad : 0, parent_pct_h = L.pct_h;
    if (forced_h >= 0) def_h = forced_h - vpad;
    else if (st->height.kind == L_PX) def_h = px_of(st->height, 0) - vadj;
    else if (st->height.kind == L_PCT && parent_pct_h >= 0) def_h = round_i((float)parent_pct_h * st->height.v / 100) - vadj;
    if (def_h < -1) def_h = 0;
    int min_h = 0;
    if (st->min_height.kind == L_PX) min_h = px_of(st->min_height, 0) - vadj;
    else if (st->min_height.kind == L_PCT && parent_pct_h >= 0) min_h = round_i((float)parent_pct_h * st->min_height.v / 100) - vadj;
    if (min_h < 0) min_h = 0;
    bool positioned = st->position != POS_STATIC && L.ncb < MAX_CB;
    ContainingBlock *cb = NULL;
    if (positioned) { cb = &L.cbs[L.ncb++]; memset(cb, 0, sizeof(*cb)); }
    bool own_bfc = bfc || st->overflow_hidden || st->float_ || st->position >= POS_ABSOLUTE || is_flex || st->display == DSP_TABLE_CELL;
    FloatList mine = {0}, *saved_floats = L.floats;
    if (own_bfc) L.floats = &mine;
    L.pct_h = def_h;
    Flow f = {.y = y + bt + pt, .first = true, .first_line = true};
    int content_end;
    int own_mb = m[S_BOTTOM];
    bool collapse_bottom = false;
    if (is_flex) {
        content_end = layout_flex(b, n, cx, content_w, y + bt + pt, def_h, min_h);
        out->bottom_margin = own_mb;
    } else {
        bool collapse_top = block_collapses_top(st, own_bfc);
        f.absorb_top = collapse_top;
        layout_children(b, n, cx, content_w, &f);
        collapse_bottom = !own_bfc && pb == 0 && bb == 0 && st->height.kind == L_AUTO && st->min_height.v == 0 && forced_h < 0 && !st->overflow_hidden;
        content_end = f.y;
        if (collapse_bottom) out->bottom_margin = combine(own_mb, f.pending);
        else { content_end += f.pending; out->bottom_margin = own_mb; }
        if (own_bfc && mine.n) { int fb = floats_bottom(&mine); if (fb > content_end) content_end = fb; }
    }
    L.pct_h = parent_pct_h;
    int content_h = content_end - (y + bt + pt);
    if (def_h >= 0 && !(st->height.kind == L_AUTO && forced_h < 0)) content_h = def_h;
    if (forced_h >= 0) content_h = def_h;
    if (st->max_height.kind != L_AUTO && forced_h < 0) {
        int mh = st->max_height.kind == L_PCT ? (parent_pct_h >= 0 ? round_i((float)parent_pct_h * st->max_height.v / 100) : -1) : px_of(st->max_height, 0);
        if (mh >= 0 && content_h > mh - vadj) content_h = mh - vadj;
    }
    if (content_h < min_h) content_h = min_h;
    if (content_h < 0) content_h = 0;
    b->h = bt + pt + content_h + pb + bb;
    free(mine.v);
    L.floats = saved_floats;
    if (st->display == DSP_LIST_ITEM) {
        b->marker = st->list_style != LS_NONE;
        b->list_index = list_ordinal(n);
    }
    int fb = first_baseline(b, b);
    b->baseline = st->display == DSP_INLINE_BLOCK || st->display == DSP_INLINE_FLEX ? (last_baseline_of(b, b) >= 0 ? last_baseline_of(b, b) : b->h) : (fb >= 0 ? fb : pt + bt + 12);
    if (st->display == DSP_LIST_ITEM) b->baseline = fb >= 0 ? fb : bt + pt + 12;
    b->ink_b = b->y + b->h;
    if (positioned) {
        L.ncb--;
        resolve_abs(cb, b, b->x + bl, b->y + bt, b->w - bl - br, b->h - bt - bb);
        if (st->position == POS_RELATIVE) {
            int dx = st->inset[S_LEFT].kind != L_AUTO ? px_of(st->inset[S_LEFT], cw) : st->inset[S_RIGHT].kind != L_AUTO ? -px_of(st->inset[S_RIGHT], cw) : 0;
            int dy = st->inset[S_TOP].kind != L_AUTO && st->inset[S_TOP].kind != L_PCT ? px_of(st->inset[S_TOP], 0)
                     : st->inset[S_BOTTOM].kind != L_AUTO && st->inset[S_BOTTOM].kind != L_PCT ? -px_of(st->inset[S_BOTTOM], 0) : 0;
            if (dx || dy) shift_box(b, dx, dy);
        }
    }
    L.depth--;
    return b;
}

/* ---------------------------------------------------------------- tables */

static Box *layout_table(Node *n, int x, int y, int cw, BlockOut *out) {
    Style *st = n->style;
    if (L.depth >= MAX_BOX_DEPTH) { Box *empty = new_box(BK_BLOCK, n, st); empty->x = x; empty->y = y; out->bottom_margin = 0; return empty; }
    Table *tp = table_build(n, cw);
    if (!tp) { Box *empty = new_box(BK_BLOCK, n, st); empty->x = x; empty->y = y; out->bottom_margin = 0; return empty; }
    L.depth++;
    Table *t = tp;
    int m[4];
    margins4(st, cw, m);
    int bl = st->border_w[S_LEFT], br = st->border_w[S_RIGHT], bt = st->border_w[S_TOP], bb = st->border_w[S_BOTTOM];
    int pl = px_of(st->padding[S_LEFT], cw), pr = px_of(st->padding[S_RIGHT], cw);
    int pt = px_of(st->padding[S_TOP], cw), pb = px_of(st->padding[S_BOTTOM], cw);
    int hextra = bl + br + pl + pr;
    int mn, mx;
    table_totals(t, &mn, &mx);
    int room = cw - m[S_LEFT] - m[S_RIGHT] - hextra;
    int target; /* width available to the columns plus spacing */
    if (st->width.kind != L_AUTO) {
        target = px_of(st->width, cw) - hextra;
        if (target < mn) target = mn;
    } else {
        target = mx < room ? mx : room;
        float pct = 0;
        int others = 0;
        for (int c = 0; c < t->ncols; c++) { if (t->colpct[c] > 0) pct += t->colpct[c]; else others += t->colmax[c]; }
        if (pct > 0 && pct < 100) { /* percentage columns make the table as wide as it takes for them to hold their share */
            int need = (int)((float)others * 100 / (100 - pct)) + t->spacing * (t->ncols + 1);
            if (need > target) target = need < room ? need : room;
        }
    }
    if (target < mn) target = mn;
    if (st->max_width.kind == L_PX && target > round_i(st->max_width.v) - hextra) target = round_i(st->max_width.v) - hextra;
    if (target < mn) target = mn;
    int cols_avail = target - t->spacing * (t->ncols + 1);
    int summin = 0, summax = 0;
    for (int c = 0; c < t->ncols; c++) { summin += t->colmin[c]; summax += t->colmax[c]; }
    /* Percentage columns first, then distribute the rest. */
    int fixed_total = 0;
    bool pct_col[MAX_COLS] = {0};
    for (int c = 0; c < t->ncols; c++) {
        t->colw[c] = t->colmin[c];
        if (t->colpct[c] > 0) {
            int w = (int)(t->colpct[c] * (float)cols_avail / 100);
            t->colw[c] = w < t->colmin[c] ? t->colmin[c] : w;
            pct_col[c] = true;
            fixed_total += t->colw[c];
        }
    }
    int rest = cols_avail - fixed_total, rmin = 0, rmax = 0;
    for (int c = 0; c < t->ncols; c++) if (!pct_col[c]) { rmin += t->colmin[c]; rmax += t->colmax[c]; }
    int used = fixed_total;
    for (int c = 0; c < t->ncols; c++) {
        if (pct_col[c]) continue;
        int w;
        if (rest >= rmax) w = t->colmax[c] + (rmax && st->width.kind != L_AUTO ? (int)((int64_t)(rest - rmax) * t->colmax[c] / rmax) : 0);
        else if (rest <= rmin || rmax == rmin) w = t->colmin[c];
        else w = t->colmin[c] + (int)((int64_t)(t->colmax[c] - t->colmin[c]) * (rest - rmin) / (rmax - rmin));
        t->colw[c] = w;
        used += w;
    }
    int total_cols = 0;
    for (int c = 0; c < t->ncols; c++) total_cols += t->colw[c];
    int table_w = total_cols + t->spacing * (t->ncols + 1);
    (void)used; (void)summin; (void)summax;
    int free_w = cw - m[S_LEFT] - m[S_RIGHT] - table_w - hextra;
    int ml = m[S_LEFT];
    if (free_w > 0) {
        bool al = st->margin[S_LEFT].kind == L_AUTO, ar = st->margin[S_RIGHT].kind == L_AUTO;
        if (al && ar) ml += free_w / 2; else if (al) ml += free_w;
    }
    Box *tb = new_box(BK_BLOCK, n, st);
    tb->x = x + ml;
    tb->y = y;
    tb->w = table_w + hextra;
    int tx = tb->x + bl + pl;
    int cy = y + bt + pt;
    /* Captions above the table. */
    for (int k = 0; k < t->ncaptions; k++) {
        BlockOut bo;
        Box *cap = layout_block(t->captions[k], tx, cy, table_w, -1, false, true, &bo);
        add_child(tb, cap);
        cy += cap->h + bo.bottom_margin;
    }
    int rows_top = cy;
    /* Column x positions. */
    int colx[MAX_COLS + 1];
    colx[0] = tx + t->spacing;
    for (int c = 0; c < t->ncols; c++) colx[c + 1] = colx[c] + t->colw[c] + t->spacing;
    /* Lay out every cell at y = 0, then place rows. */
    for (int i = 0; i < t->ncells; i++) {
        Cell *c = &t->cells[i];
        int w = 0;
        for (int x2 = c->col; x2 < c->col + c->colspan; x2++) w += t->colw[x2];
        w += t->spacing * (c->colspan - 1);
        c->w = w;
        if (st->collapse) { /* neighbouring cells share one border line */
            if (c->col > 0) c->st->border_w[S_LEFT] = 0;
            if (c->row > 0) c->st->border_w[S_TOP] = 0;
        }
        BlockOut bo;
        c->box = layout_block(c->node, colx[c->col], 0, w, w, false, true, &bo);
        c->h = c->box->h;
    }
    for (int r = 0; r < t->nrows; r++) t->rows[r].h = 0;
    for (int i = 0; i < t->ncells; i++) {
        Cell *c = &t->cells[i];
        if (c->rowspan == 1 && c->h > t->rows[c->row].h) t->rows[c->row].h = c->h;
        Style *cs = c->st;
        if (c->rowspan == 1 && cs->height.kind == L_PX && px_of(cs->height, 0) > t->rows[c->row].h) t->rows[c->row].h = px_of(cs->height, 0);
    }
    for (int i = 0; i < t->ncells; i++) {
        Cell *c = &t->cells[i];
        if (c->rowspan == 1) continue;
        int have = t->spacing * (c->rowspan - 1);
        for (int r = c->row; r < c->row + c->rowspan; r++) have += t->rows[r].h;
        if (c->h > have) t->rows[c->row + c->rowspan - 1].h += c->h - have;
    }
    int y_cur = rows_top + t->spacing;
    for (int r = 0; r < t->nrows; r++) {
        Row *row = &t->rows[r];
        row->y = y_cur;
        row->box = new_box(BK_BLOCK, row->node, row->st);
        row->box->x = tx;
        row->box->y = y_cur;
        row->box->w = table_w;
        row->box->h = row->h;
        add_child(tb, row->box);
        y_cur += row->h + t->spacing;
    }
    for (int i = 0; i < t->ncells; i++) {
        Cell *c = &t->cells[i];
        int span_h = 0;
        for (int r = c->row; r < c->row + c->rowspan; r++) span_h += t->rows[r].h;
        span_h += t->spacing * (c->rowspan - 1);
        int extra = span_h - c->h;
        int dy = t->rows[c->row].y;
        shift_box(c->box, 0, dy);
        /* Vertical alignment moves the content, the cell itself fills its slot. */
        uint8_t va = c->st->valign;
        if (extra > 0) {
            int shift = va == VA_MIDDLE ? extra / 2 : va == VA_BOTTOM ? extra : 0;
            if (shift) for (Box *ch = c->box->first; ch; ch = ch->next) shift_box(ch, 0, shift);
            c->box->h = span_h;
            c->box->ink_b = c->box->y + c->box->h;
        }
        add_child(t->rows[c->row].box, c->box);
    }
    int rows_bottom = t->nrows ? y_cur : rows_top + t->spacing;
    if (!t->nrows) rows_bottom = rows_top;
    /* Anything after the rows (rare) is ignored; the table ends here. */
    tb->h = (rows_bottom - y) + pb + bb;
    if (st->height.kind == L_PX && px_of(st->height, 0) > tb->h - bt - pt - pb - bb) tb->h = px_of(st->height, 0) + bt + pt + pb + bb;
    tb->ink_b = tb->y + tb->h;
    tb->baseline = tb->h;
    out->bottom_margin = m[S_BOTTOM];
    table_free(tp);
    L.depth--;
    return tb;
}

/* ---------------------------------------------------------------- finishing */

static int finalize(Box *b) {
    int ink = b->y + b->h;
    for (Box *c = b->first; c; c = c->next) {
        int ci = finalize(c);
        if (ci > ink) ink = ci;
    }
    if (b->kind == BK_BLOCK && b->style && b->style->overflow_hidden) ink = b->y + b->h;
    b->ink_b = ink;
    return ink;
}

static void add_hot(Layout *lay, Rect r, Node *n) {
    if (lay->nhot == lay->hot_cap) {
        int cap = lay->hot_cap ? lay->hot_cap * 2 : 128;
        Hot *h = realloc(lay->hot, sizeof(Hot) * (size_t)cap);
        if (!h) return;
        lay->hot = h;
        lay->hot_cap = cap;
    }
    lay->hot[lay->nhot++] = (Hot){r, n};
}

static void collect_hot(Layout *lay, Box *b) {
    if (b->kind == BK_TEXT && b->link) add_hot(lay, BOX(b->x, b->y, b->w, b->h), b->link);
    else if (b->kind == BK_IMAGE && b->link) add_hot(lay, BOX(b->x, b->y, b->w, b->h), b->link);
    else if (b->kind == BK_CONTROL || (b->kind == BK_BLOCK && b->node && b->node->tag == TAG_BUTTON))
        add_hot(lay, BOX(b->x, b->y, b->w, b->h), b->node);
    for (Box *c = b->first; c; c = c->next) collect_hot(lay, c);
}

void page_layout(Page *p, int vw, int vh) {
    Layout *lay = &p->layout;
    if (lay->arena) { arena_free(lay->arena); free(lay->arena); lay->arena = NULL; }
    free(lay->hot); free(lay->matches);
    lay->hot = NULL; lay->nhot = lay->hot_cap = 0;
    lay->matches = NULL; lay->nmatches = 0; lay->current_match = -1;
    lay->root = NULL;
    lay->height = 0;
    Document *d = p->doc;
    if (vw < 40) vw = 40;
    if (!d || !d->html) { p->has_layout = true; p->viewport_w = vw; p->viewport_h = vh; return; }
    if ((d->dirty & DIRTY_STYLE) || vw != p->viewport_w || !p->has_layout) css_resolve(d, p->sheets, vw, vh);
    p->viewport_w = vw;
    p->viewport_h = vh;
    Arena *arena = calloc(1, sizeof(*arena));
    if (!arena) return;
    lay->arena = arena;
    L.page = p;
    L.arena = arena;
    L.gen = ++d->layout_gen;
    L.depth = 0;
    BlockOut out = {0};
    L.ncb = 1; L.vw = vw; L.vh = vh; L.pct_h = vh; L.forced_h = -1; L.floats = NULL; L.relayouts = 0;
    memset(&L.cbs[0], 0, sizeof(L.cbs[0]));
    if (d->html->style) {
        Box *root = layout_block(d->html, 0, 0, vw, -1, false, true, &out);
        resolve_abs(&L.cbs[0], root, 0, 0, vw, vh);
        lay->root = root;
        finalize(root);
        lay->height = root->h + (out.bottom_margin > 0 ? out.bottom_margin : 0);
        if (root->ink_b > lay->height) lay->height = root->ink_b;
        collect_hot(lay, root);
    }
    lay->width = vw;
    d->dirty &= ~(unsigned)(DIRTY_LAYOUT | DIRTY_STYLE);
    p->has_layout = true;
}

int page_height(const Page *p) { return p->layout.height; }

Node *page_hit(const Page *p, int x, int y, Rect *r) {
    const Layout *lay = &p->layout;
    for (int i = lay->nhot - 1; i >= 0; i--)
        if (contains(lay->hot[i].r, x, y)) {
            if (r) *r = lay->hot[i].r;
            return lay->hot[i].node;
        }
    return NULL;
}

/* ---------------------------------------------------------------- find in page */

static bool fold_eq(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) if (uf_lower((unsigned char)a[i]) != uf_lower((unsigned char)b[i])) return false;
    return true;
}

static void find_in(Layout *lay, Box *b, const char *needle, size_t nl, int *cap) {
    if (b->kind == BK_TEXT && b->text && b->len >= (int)nl) {
        for (int i = 0; i + (int)nl <= b->len; i++) {
            if (!fold_eq(b->text + i, needle, nl)) continue;
            if (lay->nmatches == *cap) {
                *cap = *cap ? *cap * 2 : 64;
                Match *m = realloc(lay->matches, sizeof(Match) * (size_t)*cap);
                if (!m) return;
                lay->matches = m;
            }
            int x0 = webfont_width(b->font, b->text, (size_t)i), x1 = webfont_width(b->font, b->text, (size_t)i + nl);
            lay->matches[lay->nmatches++] = (Match){BOX(b->x + x0, b->y, x1 - x0 > 0 ? x1 - x0 : 2, b->h), lay->nmatches};
            i += (int)nl - 1;
        }
    }
    for (Box *c = b->first; c; c = c->next) find_in(lay, c, needle, nl, cap);
}

int page_find(Page *p, const char *needle) {
    Layout *lay = &p->layout;
    free(lay->matches);
    lay->matches = NULL;
    lay->nmatches = 0;
    lay->current_match = -1;
    size_t nl = strlen(needle);
    if (!nl || !lay->root) return 0;
    int cap = 0;
    find_in(lay, lay->root, needle, nl, &cap);
    if (lay->nmatches) lay->current_match = 0;
    return lay->nmatches;
}

int page_find_step(Page *p, int dir) {
    Layout *lay = &p->layout;
    if (!lay->nmatches) return -1;
    lay->current_match = (lay->current_match + dir + lay->nmatches) % lay->nmatches;
    return lay->matches[lay->current_match].r.y;
}

static const Box *find_box_for(const Box *b, const Node *n) {
    if (b->node == n && b->kind != BK_LINE && b->kind != BK_DECO) return b;
    for (const Box *c = b->first; c; c = c->next) {
        const Box *r = find_box_for(c, n);
        if (r) return r;
    }
    return NULL;
}

int page_node_y(const Page *p, const Node *n) {
    if (!p->layout.root) return -1;
    const Box *b = find_box_for(p->layout.root, n);
    if (b) return b->y;
    /* Inline elements (<a name=x>) have no box of their own: use the line that holds their first text. */
    for (const Node *c = n->first_child; c; c = c->next) {
        b = find_box_for(p->layout.root, c);
        if (b) return b->y;
    }
    return -1;
}

/* ---------------------------------------------------------------- hit testing for scripts */

static Node *element_at(const Box *b, int x, int y) {
    if (y < b->y || y >= b->ink_b) return NULL;
    Node *best = NULL; /* the last child that matches is the topmost */
    for (const Box *c = b->first; c; c = c->next) {
        Node *r = element_at(c, x, y);
        if (r) best = r;
    }
    if (best) return best;
    if (!contains(BOX(b->x, b->y, b->w, b->h), x, y)) return NULL;
    if (b->kind == BK_TEXT) return b->node && b->node->parent && b->node->parent->type == NODE_ELEMENT ? b->node->parent : NULL;
    if (b->kind == BK_LINE) return NULL;
    return b->node && b->node->type == NODE_ELEMENT ? b->node : NULL;
}

Node *page_element_at(const Page *p, int x, int y) {
    return p->layout.root ? element_at(p->layout.root, x, y) : NULL;
}

static void union_rect(Rect *r, bool *any, int x, int y, int w, int h) {
    if (!*any) { *r = BOX(x, y, w, h); *any = true; return; }
    int x1 = max_i(r->x + r->w, x + w), y1 = max_i(r->y + r->h, y + h);
    r->x = min_i(r->x, x); r->y = min_i(r->y, y);
    r->w = x1 - r->x; r->h = y1 - r->y;
}

static void node_rect_in(const Box *b, const Node *n, Rect *r, bool *any, bool *own) {
    if (b->node == n && b->kind != BK_LINE && b->kind != BK_TEXT) {
        if (b->kind == BK_BLOCK || b->kind == BK_IMAGE || b->kind == BK_CONTROL) { if (!*own) { *any = false; *own = true; } }
        union_rect(r, any, b->x, b->y, b->w, b->h);
    } else if (b->kind == BK_TEXT && !*own && dom_contains(n, b->node)) union_rect(r, any, b->x, b->y, b->w, b->h);
    for (const Box *c = b->first; c; c = c->next) node_rect_in(c, n, r, any, own);
}

bool page_node_rect(const Page *p, const Node *n, Rect *r) {
    bool any = false, own = false;
    *r = BOX(0, 0, 0, 0);
    if (p->layout.root) node_rect_in(p->layout.root, n, r, &any, &own);
    return any;
}
