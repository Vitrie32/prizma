/* Painting: walks the box tree and draws what intersects the visible band of the page. */
#include "ufuk.h"
#include "util.h"

static struct {
    Canvas c;
    int ox, oy, top, bottom;
    Page *page;
    uint32_t canvas_bg;
    bool body_bg_on_canvas;
} P;

static uint32_t resolve_color(uint32_t c, const Style *st) { return c == COLOR_CURRENT ? st->color : c; }

static void blend_rect(Canvas c, Rect r, Color color, unsigned alpha) {
    r = intersection(r, c.clip);
    for (int y = r.y; y < r.y + r.h; y++)
        for (int x = r.x; x < r.x + r.w; x++) {
            Color *p = &c.pixels[y * c.stride + x], bg = *p;
            unsigned rr = ((bg >> 16 & 255) * (255 - alpha) + (color >> 16 & 255) * alpha) / 255;
            unsigned gg = ((bg >> 8 & 255) * (255 - alpha) + (color >> 8 & 255) * alpha) / 255;
            unsigned bb = ((bg & 255) * (255 - alpha) + (color & 255) * alpha) / 255;
            *p = rr << 16 | gg << 8 | bb;
        }
}

static void dashed(Canvas c, Rect r, Color color, int style) {
    int on = style == BS_DOTTED ? 1 : 4, off = style == BS_DOTTED ? 2 : 3;
    if (r.w >= r.h) for (int x = 0; x < r.w; x += on + off) fill(c, BOX(r.x + x, r.y, min_i(on, r.w - x), r.h), color);
    else for (int y = 0; y < r.h; y += on + off) fill(c, BOX(r.x, r.y + y, r.w, min_i(on, r.h - y)), color);
}

static void paint_background_and_border(Canvas c, Rect r, const Style *st) {
    if (r.w <= 0 || r.h <= 0) return;
    int radius = st->radius > r.h / 2 ? r.h / 2 : st->radius;
    if (radius > r.w / 2) radius = r.w / 2;
    bool uniform = st->border_w[0] == st->border_w[1] && st->border_w[1] == st->border_w[2] && st->border_w[2] == st->border_w[3] &&
                   st->border_color[0] == st->border_color[1] && st->border_color[1] == st->border_color[2] &&
                   st->border_color[2] == st->border_color[3] && st->border_style[0] == BS_SOLID;
    if (radius > 1 && (uniform || !st->border_w[0]) ) {
        uint32_t border = resolve_color(st->border_color[0], st);
        int bw = st->border_w[0];
        if (bw <= 1) {
            rounded(c, r, radius, st->has_bg ? st->bg : P.canvas_bg, bw ? border : st->has_bg ? st->bg : P.canvas_bg);
            if (!st->has_bg && !bw) return;
        } else {
            rounded(c, r, radius, border, border);
            rounded(c, BOX(r.x + bw, r.y + bw, r.w - 2 * bw, r.h - 2 * bw), radius > bw ? radius - bw : 0,
                    st->has_bg ? st->bg : P.canvas_bg, st->has_bg ? st->bg : P.canvas_bg);
        }
        return;
    }
    if (st->has_bg) fill(c, r, st->bg);
    int w[4] = {st->border_w[0], st->border_w[1], st->border_w[2], st->border_w[3]};
    Rect sides[4] = {BOX(r.x, r.y, r.w, w[0]), BOX(r.x + r.w - w[1], r.y, w[1], r.h), BOX(r.x, r.y + r.h - w[2], r.w, w[2]), BOX(r.x, r.y, w[3], r.h)};
    for (int i = 0; i < 4; i++) {
        if (!w[i] || st->border_style[i] == BS_NONE) continue;
        uint32_t col = resolve_color(st->border_color[i], st);
        if (col & COLOR_TRANSPARENT) continue;
        if (st->border_style[i] == BS_SOLID) fill(c, sides[i], col);
        else dashed(c, sides[i], col, st->border_style[i]);
    }
}

/* Draws a background image over the padding box of r: size, position and repeat as styled. */
static void paint_bg_image(Canvas c, Rect r, const Style *st, Image *im) {
    if (!im || !im->px || im->w <= 0 || im->h <= 0) return;
    Rect area = BOX(r.x + st->border_w[S_LEFT], r.y + st->border_w[S_TOP], r.w - st->border_w[S_LEFT] - st->border_w[S_RIGHT],
                    r.h - st->border_w[S_TOP] - st->border_w[S_BOTTOM]);
    if (area.w <= 0 || area.h <= 0) return;
    int iw = im->nw ? im->nw : im->w, ih = im->nh ? im->nh : im->h;
    int tw = iw, th = ih;
    if (st->bg_size_mode) {
        float sx = (float)area.w / (float)iw, sy = (float)area.h / (float)ih;
        float s = st->bg_size_mode == 1 ? (sx > sy ? sx : sy) : (sx < sy ? sx : sy);
        tw = (int)((float)iw * s + 0.5f); th = (int)((float)ih * s + 0.5f);
    } else if (st->bg_size[0].kind != L_AUTO || st->bg_size[1].kind != L_AUTO) {
        int w = st->bg_size[0].kind == L_PX ? (int)(st->bg_size[0].v + 0.5f) : st->bg_size[0].kind == L_PCT ? (int)((float)area.w * st->bg_size[0].v / 100) : -1;
        int h = st->bg_size[1].kind == L_PX ? (int)(st->bg_size[1].v + 0.5f) : st->bg_size[1].kind == L_PCT ? (int)((float)area.h * st->bg_size[1].v / 100) : -1;
        if (w < 0) w = h >= 0 ? (int)((int64_t)iw * h / ih) : iw;
        if (h < 0) h = (int)((int64_t)ih * w / iw);
        tw = w; th = h;
    }
    if (tw <= 0 || th <= 0 || tw > 4096 || th > 4096) return;
    int ox = st->bg_pos[0].kind == L_PCT ? (int)((float)(area.w - tw) * st->bg_pos[0].v / 100) : (int)st->bg_pos[0].v;
    int oy = st->bg_pos[1].kind == L_PCT ? (int)((float)(area.h - th) * st->bg_pos[1].v / 100) : (int)st->bg_pos[1].v;
    bool rx = st->bg_repeat == 0 || st->bg_repeat == 1, ry = st->bg_repeat == 0 || st->bg_repeat == 2;
    Canvas cc = clipped(c, area);
    int x0 = area.x + ox, y0 = area.y + oy;
    if (rx) x0 -= ((x0 - area.x) / tw + ((x0 - area.x) % tw > 0)) * tw; /* first tile at or left of the area */
    if (ry) y0 -= ((y0 - area.y) / th + ((y0 - area.y) % th > 0)) * th;
    int count = 0;
    for (int y = y0; y < area.y + area.h && count < 4000; y += th) {
        for (int x = x0; x < area.x + area.w && count < 4000; x += tw) {
            count++;
            if (x + tw > area.x && y + th > area.y) image_draw(cc, im, BOX(x, y, tw, th));
            if (!rx) break;
        }
        if (!ry) break;
    }
}

/* ---------------------------------------------------------------- list markers */

static void roman(int n, bool upper, char *out, size_t size) {
    static const struct { int v; const char *s; } t[] = {{1000, "m"}, {900, "cm"}, {500, "d"}, {400, "cd"}, {100, "c"}, {90, "xc"},
        {50, "l"}, {40, "xl"}, {10, "x"}, {9, "ix"}, {5, "v"}, {4, "iv"}, {1, "i"}};
    size_t o = 0;
    if (n <= 0 || n >= 4000) { snprintf(out, size, "%d", n); return; }
    for (size_t i = 0; i < sizeof(t) / sizeof(*t); i++)
        while (n >= t[i].v) {
            for (const char *p = t[i].s; *p && o + 1 < size; p++) out[o++] = upper ? (char)(*p - 32) : *p;
            n -= t[i].v;
        }
    out[o] = 0;
}

static void paint_marker(Canvas c, const Box *b) {
    const Style *st = b->style;
    int x = b->x + P.ox, base = b->y + P.oy + b->baseline;
    int font = ufuk_style_font(st), fs = (int)st->font_size;
    uint32_t color = st->color;
    char buf[24];
    switch (st->list_style) {
    case LS_DISC: { int d = fs / 3 > 4 ? fs / 3 : 4; rounded(c, BOX(x - d - fs / 2, base - fs / 3 - d / 2, d, d), d / 2, color, color); return; }
    case LS_CIRCLE: { int d = fs / 3 > 5 ? fs / 3 : 5; rounded(c, BOX(x - d - fs / 2, base - fs / 3 - d / 2, d, d), d / 2, P.canvas_bg, color); return; }
    case LS_SQUARE: { int d = fs / 3 > 4 ? fs / 3 : 4; fill(c, BOX(x - d - fs / 2, base - fs / 3 - d / 2, d, d), color); return; }
    case LS_DECIMAL: snprintf(buf, sizeof(buf), "%d.", b->list_index); break;
    case LS_LOWER_ALPHA: case LS_UPPER_ALPHA: {
        int n = b->list_index > 0 ? b->list_index - 1 : 0;
        char l = (char)((st->list_style == LS_UPPER_ALPHA ? 'A' : 'a') + n % 26);
        snprintf(buf, sizeof(buf), "%c.", l);
        break;
    }
    case LS_LOWER_ROMAN: case LS_UPPER_ROMAN: {
        char r[16];
        roman(b->list_index, st->list_style == LS_UPPER_ROMAN, r, sizeof(r));
        snprintf(buf, sizeof(buf), "%s.", r);
        break;
    }
    default: return;
    }
    webfont_draw(c, x - 6 - webfont_width(font, buf, strlen(buf)), base, font, color, buf, strlen(buf));
}

/* ---------------------------------------------------------------- controls */

static void chevron(Canvas c, int x, int y, Color color) {
    line(c, x, y, x + 4, y + 4, color);
    line(c, x + 4, y + 4, x + 8, y, color);
    line(c, x, y + 1, x + 4, y + 5, color);
    line(c, x + 4, y + 5, x + 8, y + 1, color);
}

static int px_of_padding(const Style *st, int side);
static void paint_control(Canvas c, const Box *b) {
    Node *n = b->node;
    const Style *st = b->style;
    Rect r = BOX(b->x + P.ox, b->y + P.oy, b->w, b->h);
    int kind = control_kind(n), font = ufuk_style_font(st);
    Document *d = P.page->doc;
    bool focused = d->focus == n;
    bool disabled = dom_get_attr(n, "disabled") != NULL;
    Color ink = disabled ? 0x8a8a8a : st->color == 0 ? INK : st->color;
    if (kind == CT_CHECKBOX) {
        bool on = control_checked(n);
        rounded(c, r, 3, on ? ACCENT : WHITE, on ? ACCENT : 0x616161);
        if (on) { line(c, r.x + 3, r.y + 8, r.x + 6, r.y + 11, WHITE); line(c, r.x + 6, r.y + 11, r.x + 12, r.y + 4, WHITE);
                  line(c, r.x + 3, r.y + 9, r.x + 6, r.y + 12, WHITE); line(c, r.x + 6, r.y + 12, r.x + 12, r.y + 5, WHITE); }
        if (focused) rounded(c, BOX(r.x - 2, r.y - 2, r.w + 4, r.h + 4), 4, 0xffffff, ACCENT);
        return;
    }
    if (kind == CT_RADIO) {
        bool on = control_checked(n);
        rounded(c, r, 8, WHITE, on ? ACCENT : 0x616161);
        if (on) rounded(c, BOX(r.x + 4, r.y + 4, r.w - 8, r.h - 8), 4, ACCENT, ACCENT);
        return;
    }
    bool button = kind == CT_BUTTON || kind == CT_SUBMIT || kind == CT_RESET || kind == CT_FILE;
    bool primary = kind == CT_SUBMIT && !st->bg_set;
    if (st->bg_set && st->border_set) { /* the page styles the whole control */
        paint_background_and_border(c, r, st);
        paint_bg_image(c, r, st, b->bg_image);
    } else {
        Color bg = st->has_bg ? st->bg : button ? (primary ? ACCENT : 0xf5f5f5) : WHITE;
        Color border = button ? (primary ? ACCENT : 0xc4c4c4) : 0x8a8a8a;
        if (st->border_w[0] && st->border_style[0] != BS_NONE) border = resolve_color(st->border_color[0], st);
        rounded(c, r, st->radius > 0 ? (st->radius > r.h / 2 ? r.h / 2 : st->radius) : 4, bg, border);
        if (st->bg_set) paint_bg_image(c, r, st, b->bg_image);
    }
    if (!button) fill(c, BOX(r.x + 3, r.y + r.h - 2, r.w - 6, focused ? 2 : 1), focused ? ACCENT : 0x8a8a8a);
    int il = px_of_padding(st, S_LEFT) + st->border_w[S_LEFT], ir = px_of_padding(st, S_RIGHT) + st->border_w[S_RIGHT];
    if (il < 8) il = 8;
    if (ir < 6) ir = 6;
    Canvas tc = clipped(c, BOX(r.x + il - 2, r.y + 1, r.w - il - ir + 2, r.h - 2));
    int asc = webfont_ascent(font), desc = webfont_descent(font);
    int lh = asc + desc + 4;
    int base = r.y + (r.h + asc - desc) / 2;
    if (button) {
        const char *label = control_label(n);
        Color fg = primary ? WHITE : ink;
        int tw = webfont_width(font, label, strlen(label));
        webfont_draw(tc, r.x + (r.w - tw) / 2, base, font, fg, label, strlen(label));
        if (focused) rounded(c, BOX(r.x - 2, r.y - 2, r.w + 4, r.h + 4), 6, 0xffffff, ACCENT);
        return;
    }
    if (kind == CT_SELECT) {
        const char *label = control_label(n);
        webfont_draw(clipped(c, BOX(r.x + 6, r.y + 1, r.w - 30, r.h - 2)), r.x + il, base, font, ink, label, strlen(label));
        chevron(c, r.x + r.w - 20, r.y + r.h / 2 - 3, 0x424242);
        return;
    }
    const char *value = control_value(n);
    size_t vl = strlen(value);
    bool pass = kind == CT_PASSWORD;
    char *masked = NULL;
    if (pass) {
        size_t chars = 0;
        for (const char *q = value; *q; ) { utf8_next(&q); chars++; }
        masked = malloc(chars * 3 + 1);
        if (masked) { size_t o = 0; for (size_t i = 0; i < chars; i++) { memcpy(masked + o, "\xe2\x80\xa2", 3); o += 3; } masked[o] = 0; value = masked; vl = o; }
    }
    int caret = focused ? (d->caret > (int)strlen(control_value(n)) ? (int)strlen(control_value(n)) : d->caret) : 0;
    if (pass && focused) { /* caret counts characters of the real value */
        int chars = 0;
        const char *real = control_value(n), *q = real;
        while (q < real + caret) { utf8_next(&q); chars++; }
        caret = chars * 3;
    }
    if (kind == CT_TEXTAREA) {
        int line_no = 0;
        const char *p = value;
        while (p <= value + vl) {
            const char *e = p;
            while (*e && *e != '\n') e++;
            int y = r.y + 6 + line_no * lh + asc;
            if (y - asc > r.y + r.h) break;
            webfont_draw(tc, r.x + il, y, font, ink, p, (size_t)(e - p));
            if (focused && caret >= (int)(p - value) && caret <= (int)(e - value))
                fill(c, BOX(r.x + il + webfont_width(font, p, (size_t)(caret - (int)(p - value))), y - asc, 1, asc + desc), ACCENT);
            if (!*e) break;
            p = e + 1;
            line_no++;
        }
        if (!vl && !focused) {
            const char *ph = dom_get_attr(n, "placeholder");
            if (ph) webfont_draw(tc, r.x + il, r.y + 6 + asc, font, 0x757575, ph, strlen(ph));
        }
    } else {
        int caret_x = webfont_width(font, value, (size_t)caret), off = 0, room = r.w - il - ir - 6;
        if (focused && caret_x > room) off = caret_x - room;
        if (vl) webfont_draw(tc, r.x + il - off, base, font, ink, value, vl);
        else if (!focused) {
            const char *ph = dom_get_attr(n, "placeholder");
            if (ph) webfont_draw(tc, r.x + il, base, font, 0x757575, ph, strlen(ph));
        }
        if (focused) fill(c, BOX(r.x + il + caret_x - off, r.y + (r.h - (asc + desc)) / 2, 1, asc + desc), ACCENT);
    }
    free(masked);
}

/* ---------------------------------------------------------------- boxes */

static void paint_text(Canvas c, const Box *b) {
    const Style *st = b->style;
    if (st->hidden) return;
    int x = b->x + P.ox, base = b->y + P.oy + b->baseline;
    webfont_draw(c, x, base, b->font, st->color, b->text, (size_t)b->len);
    int fs = (int)st->font_size, thick = fs >= 28 ? 2 : 1;
    if (st->underline) fill(c, BOX(x, base + fs / 9 + 1, b->w, thick), st->color);
    if (st->strike) fill(c, BOX(x, base - fs / 4, b->w, thick), st->color);
}

/* Padding in px; percentages were resolved against the line width at layout time and count as 0 here. */
static int px_of_padding(const Style *st, int side) {
    Len l = st->padding[side];
    return l.kind == L_PX ? (int)(l.v + 0.5f) : 0;
}

static void paint_image(Canvas c, const Box *b) {
    const Style *st = b->style;
    Rect outer = BOX(b->x + P.ox, b->y + P.oy, b->w, b->h);
    if (st->hidden || outer.w <= 0 || outer.h <= 0) return;
    int left = px_of_padding(st, S_LEFT) + st->border_w[S_LEFT], top = px_of_padding(st, S_TOP) + st->border_w[S_TOP];
    int right = px_of_padding(st, S_RIGHT) + st->border_w[S_RIGHT], bottom = px_of_padding(st, S_BOTTOM) + st->border_w[S_BOTTOM];
    if (left + right + top + bottom) paint_background_and_border(c, outer, st);
    Rect r = BOX(outer.x + left, outer.y + top, outer.w - left - right, outer.h - top - bottom);
    if (r.w <= 0 || r.h <= 0) return;
    if (b->image && b->image->px) { image_draw(c, b->image, r); return; }
    if (b->image && b->image->failed) {
        rounded(c, r, 2, 0xfafafa, STROKE);
        const char *alt = dom_get_attr(b->node, "alt");
        if (alt && *alt) {
            int font = ufuk_style_font(b->style);
            webfont_draw(clipped(c, r), r.x + 4, r.y + 2 + webfont_ascent(font), font, MUTED, alt, strlen(alt));
        }
    } else fill(c, r, 0xf0f0f0);
}

static void paint_box(Canvas c, Box *b) {
    if (b->ink_b < P.top || b->y > P.bottom) return;
    switch (b->kind) {
    case BK_BLOCK: {
        const Style *st = b->style;
        bool skip_bg = b->node && (b->node == P.page->doc->html || (b->node == P.page->doc->body && P.body_bg_on_canvas));
        if (st && !st->hidden && !skip_bg) {
            Rect r = BOX(b->x + P.ox, b->y + P.oy, b->w, b->h);
            paint_background_and_border(c, r, st);
            paint_bg_image(c, r, st, b->bg_image);
        }
        Canvas cc = c;
        if (st && st->overflow_hidden) cc = clipped(c, BOX(b->x + P.ox, b->y + P.oy, b->w, b->h));
        for (Box *k = b->first; k; k = k->next) paint_box(cc, k);
        if (b->marker && st && !st->hidden) paint_marker(c, b);
        break;
    }
    case BK_LINE: for (Box *k = b->first; k; k = k->next) paint_box(c, k); break;
    case BK_DECO:
        if (!b->style->hidden) paint_background_and_border(c, BOX(b->x + P.ox, b->y + P.oy, b->w, b->h), b->style);
        break;
    case BK_TEXT: paint_text(c, b); break;
    case BK_IMAGE: paint_image(c, b); break;
    case BK_SVG: {
        const Style *st = b->style;
        if (st->hidden || b->w <= 0 || b->h <= 0) break;
        Rect outer = BOX(b->x + P.ox, b->y + P.oy, b->w, b->h);
        if (st->has_bg || st->border_w[0] || st->border_w[1] || st->border_w[2] || st->border_w[3]) paint_background_and_border(c, outer, st);
        Rect in = BOX(outer.x + px_of_padding(st, S_LEFT) + st->border_w[S_LEFT], outer.y + px_of_padding(st, S_TOP) + st->border_w[S_TOP],
                      outer.w - px_of_padding(st, S_LEFT) - px_of_padding(st, S_RIGHT) - st->border_w[S_LEFT] - st->border_w[S_RIGHT],
                      outer.h - px_of_padding(st, S_TOP) - px_of_padding(st, S_BOTTOM) - st->border_w[S_TOP] - st->border_w[S_BOTTOM]);
        svg_paint(clipped(c, in), b->node, in, st->color);
        break;
    }
    case BK_CONTROL: if (!b->style->hidden) paint_control(c, b); break;
    }
}

void page_paint(Page *p, Canvas c, Rect view, int scroll_y) {
    Document *d = p->doc;
    uint32_t bg = 0xffffff;
    bool body_bg = false;
    if (d && d->html && d->html->style && d->html->style->has_bg) bg = d->html->style->bg;
    else if (d && d->body && d->body->style && d->body->style->has_bg) { bg = d->body->style->bg; body_bg = true; }
    Canvas vc = clipped(c, view);
    fill(vc, view, bg);
    if (!p->layout.root) return;
    P.c = vc;
    P.ox = view.x;
    P.oy = view.y - scroll_y;
    P.top = scroll_y;
    P.bottom = scroll_y + view.h;
    P.page = p;
    P.canvas_bg = bg;
    P.body_bg_on_canvas = body_bg;
    paint_box(vc, p->layout.root);
    const Layout *lay = &p->layout;
    for (int i = 0; i < lay->nmatches; i++) {
        Rect r = lay->matches[i].r;
        if (r.y + r.h < P.top || r.y > P.bottom) continue;
        r = BOX(r.x + P.ox, r.y + P.oy, r.w, r.h);
        if (i == lay->current_match) blend_rect(vc, r, 0xff8c00, 150);
        else blend_rect(vc, r, 0xffd600, 110);
    }
}
