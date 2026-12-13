/* Ufuk (Skyline): the web browser. The engine (HTML, CSS, layout, painting) lives in user/ufuk;
 * this file is the window: tabs, toolbar, address bar, bookmarks, find, scrolling and form input.
 * Fetches are blocking: the window shows "Yükleniyor..." and stays frozen until the reply is in. */
#include <gui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../ufuk/ufuk.h"
#include "../ufuk/util.h"

enum { TAB_H = 40, TOOL_H = 48, BOOK_H = 34, FIND_H = 44, STATUS_H = 28, SCROLL_W = 12 };
enum { MAX_TABS = 12, MAX_HIST = 48, MAX_BOOK = 48, URL_MAX = 1024 };
#define SELECTION 0xcce4f7
#define START_URL "ufuk:başlangıç"
#define BOOKMARK_DIR "Ev:/.ufuk"
#define BOOKMARK_FILE "Ev:/.ufuk/yer-imleri"

#define KEY_L 0x26
#define KEY_T 0x14
#define KEY_W 0x11
#define KEY_F 0x21
#define KEY_R 0x13
#define KEY_D 0x20
#define KEY_A 0x1E
#define KEY_C 0x2E
#define KEY_V 0x2F
#define KEY_X 0x2D
#define KEY_F5 0x3F
#define KEY_SPACE 0x39
#define KEY_PGUP 0x149
#define KEY_PGDN 0x151

typedef struct { char url[URL_MAX]; char *post; int scroll; } HistEntry;
typedef struct {
    Page *page;
    char url[URL_MAX], title[96];
    bool loading;
    HistEntry hist[MAX_HIST];
    int nhist, hpos, scroll, laid_w;
} Tab;
typedef struct { char text[URL_MAX]; int len, caret; bool all; } Edit;
typedef struct { char url[URL_MAX], title[96]; } Bookmark;
enum Focus { F_PAGE, F_ADDR, F_FIND };
enum PasteTarget { PASTE_NONE, PASTE_ADDR, PASTE_FIND, PASTE_CONTROL };
enum NavMode { NAV_PUSH, NAV_RELOAD, NAV_HISTORY };

static Window win;
static Tab *tabs[MAX_TABS];
static int ntabs, cur;
static Edit addr, find_edit;
static enum Focus focus_area = F_PAGE;
static Bookmark books[MAX_BOOK];
static int nbook;
static char status[URL_MAX + 64];
static bool find_open;
static int find_count;
static bool scroll_drag;
static int drag_grab;
static enum PasteTarget paste_target;
/* Context for the menu that is open: the link or bookmark or select the menu was opened on. */
static char menu_url[URL_MAX];
static int menu_index;
static Node *menu_node;
static Node *menu_options[12];

static Tab *current(void) { return ntabs ? tabs[cur] : NULL; }
static int vw(void) { return win.surface.w - SCROLL_W; }

/* ---------------------------------------------------------------- geometry */

static int chrome_bottom(void) { return TAB_H + TOOL_H + (nbook ? BOOK_H : 0) + (find_open ? FIND_H : 0); }
static Rect content_rect(void) {
    int top = chrome_bottom();
    return BOX(0, top, win.surface.w, max_i(1, win.surface.h - top - STATUS_H));
}
static int tab_width(void) { return clamp_i((win.surface.w - 16 - 44) / max_i(1, ntabs), 56, 220); }
static Rect tab_rect(int i) { return BOX(8 + i * tab_width(), 6, tab_width() - 2, TAB_H - 6); }
static Rect tab_close_rect(int i) { Rect r = tab_rect(i); return BOX(r.x + r.w - 26, r.y + 6, 22, 22); }
static Rect newtab_rect(void) { Rect r = tab_rect(ntabs); return BOX(r.x + 2, 8, 32, 30); }
static Rect back_rect(void) { return BOX(8, TAB_H + 6, 36, 36); }
static Rect forward_rect(void) { return BOX(48, TAB_H + 6, 36, 36); }
static Rect reload_rect(void) { return BOX(88, TAB_H + 6, 36, 36); }
static Rect addr_rect(void) { return BOX(132, TAB_H + 6, max_i(40, win.surface.w - 132 - 52), 36); }
static Rect star_rect(void) { return BOX(win.surface.w - 44, TAB_H + 6, 36, 36); }
static int book_x(int i) {
    int x = 8;
    for (int k = 0; k < i; k++) x += min_i(170, text_width(BODY, books[k].title) + 28) + 4;
    return x;
}
static Rect book_rect(int i) { return BOX(book_x(i), TAB_H + TOOL_H + 3, min_i(170, text_width(BODY, books[i].title) + 28), BOOK_H - 6); }
static Rect find_bar_rect(void) { return BOX(0, TAB_H + TOOL_H + (nbook ? BOOK_H : 0), win.surface.w, FIND_H); }
static Rect find_input_rect(void) { Rect b = find_bar_rect(); return BOX(b.x + 12, b.y + 5, 300, 34); }
static Rect find_prev_rect(void) { Rect b = find_bar_rect(); return BOX(b.x + 12 + 300 + 90, b.y + 5, 34, 34); }
static Rect find_next_rect(void) { Rect b = find_bar_rect(); return BOX(b.x + 12 + 300 + 128, b.y + 5, 34, 34); }
static Rect find_close_rect(void) { Rect b = find_bar_rect(); return BOX(b.x + 12 + 300 + 166, b.y + 5, 34, 34); }

static int max_scroll(Tab *t) {
    if (!t->page) return 0;
    return max_i(0, page_height(t->page) - content_rect().h);
}
static void clamp_scroll(Tab *t) { t->scroll = clamp_i(t->scroll, 0, max_scroll(t)); }

/* ---------------------------------------------------------------- text editing (address, find) */

static void edit_set(Edit *e, const char *s) {
    snprintf(e->text, sizeof(e->text), "%s", s);
    e->len = (int)strlen(e->text);
    e->caret = e->len;
    e->all = false;
}
static void edit_clear_selection(Edit *e) {
    if (!e->all) return;
    e->text[0] = 0; e->len = e->caret = 0; e->all = false;
}
static void edit_insert(Edit *e, const char *s, size_t n) {
    edit_clear_selection(e);
    if ((size_t)e->len + n >= sizeof(e->text)) n = sizeof(e->text) - 1 - (size_t)e->len;
    memmove(e->text + e->caret + n, e->text + e->caret, (size_t)(e->len - e->caret) + 1);
    memcpy(e->text + e->caret, s, n);
    e->len += (int)n;
    e->caret += (int)n;
}
static int prev_char(const char *s, int i) { if (i) i--; while (i && ((unsigned char)s[i] & 0xc0) == 0x80) i--; return i; }
static int next_char(const char *s, int len, int i) { if (i < len) i++; while (i < len && ((unsigned char)s[i] & 0xc0) == 0x80) i++; return i; }
/* Returns true when the text changed. */
static bool edit_key(Edit *e, const struct prizma_input_event *k) {
    bool ctrl = k->modifiers & PRIZMA_MOD_CTRL;
    switch (k->keycode) {
    case PRIZMA_KEY_BACKSPACE:
        if (e->all) { edit_clear_selection(e); return true; }
        if (e->caret) { int p = prev_char(e->text, e->caret); memmove(e->text + p, e->text + e->caret, (size_t)(e->len - e->caret) + 1); e->len -= e->caret - p; e->caret = p; return true; }
        return false;
    case PRIZMA_KEY_DELETE:
        if (e->all) { edit_clear_selection(e); return true; }
        if (e->caret < e->len) { int n = next_char(e->text, e->len, e->caret); memmove(e->text + e->caret, e->text + n, (size_t)(e->len - n) + 1); e->len -= n - e->caret; return true; }
        return false;
    case PRIZMA_KEY_LEFT: e->caret = e->all ? 0 : prev_char(e->text, e->caret); e->all = false; return false;
    case PRIZMA_KEY_RIGHT: e->caret = e->all ? e->len : next_char(e->text, e->len, e->caret); e->all = false; return false;
    case PRIZMA_KEY_HOME: e->caret = 0; e->all = false; return false;
    case PRIZMA_KEY_END: e->caret = e->len; e->all = false; return false;
    }
    if (ctrl && k->keycode == KEY_A) { e->all = e->len > 0; e->caret = e->len; return false; }
    if (ctrl && (k->keycode == KEY_C || k->keycode == KEY_X)) {
        if (e->all || e->len) clipboard_set(&win, e->text, (size_t)e->len);
        if (k->keycode == KEY_X && e->all) { edit_clear_selection(e); return true; }
        return false;
    }
    if (!ctrl && (unsigned char)k->text[0] >= 32) { edit_insert(e, k->text, strlen(k->text)); return true; }
    return false;
}

/* ---------------------------------------------------------------- bookmarks */

static void bookmarks_load(void) {
    nbook = 0;
    struct prizma_stat st;
    if (stat(BOOKMARK_FILE, &st) < 0 || st.size > 128 * 1024) return;
    int fd = open(BOOKMARK_FILE);
    if (fd < 0) return;
    char *data = malloc(st.size + 1);
    size_t n = 0;
    while (data && n < st.size) {
        int64_t got = read(fd, data + n, st.size - n);
        if (got <= 0) break;
        n += (size_t)got;
    }
    close(fd);
    if (!data) return;
    data[n] = 0;
    for (char *line = data; *line && nbook < MAX_BOOK;) {
        char *nl = line;
        while (*nl && *nl != '\n') nl++;
        char *tab = line;
        while (tab < nl && *tab != '\t') tab++;
        if (tab < nl) {
            *tab = 0;
            size_t ul = (size_t)(tab - line), tl = (size_t)(nl - tab - 1);
            if (ul && ul < URL_MAX) {
                memcpy(books[nbook].url, line, ul + 1);
                snprintf(books[nbook].title, sizeof(books[nbook].title), "%.*s", (int)(tl < 90 ? tl : 90), tab + 1);
                nbook++;
            }
        }
        line = *nl ? nl + 1 : nl;
    }
    free(data);
}

static void bookmarks_save(void) {
    mkdir(BOOKMARK_DIR);
    int fd = open_flags(BOOKMARK_FILE, PRIZMA_O_WRITE | PRIZMA_O_CREATE | PRIZMA_O_TRUNC);
    if (fd < 0) { snprintf(status, sizeof(status), "Yer imleri kaydedilemedi: %s", strerror_tr(fd)); return; }
    for (int i = 0; i < nbook; i++) {
        char line[URL_MAX + 120];
        int n = snprintf(line, sizeof(line), "%s\t%s\n", books[i].url, books[i].title);
        if (n > 0) write(fd, line, (size_t)n);
    }
    close(fd);
}

static int bookmark_index(const char *url) {
    for (int i = 0; i < nbook; i++) if (!strcmp(books[i].url, url)) return i;
    return -1;
}

static void bookmark_toggle(Tab *t) {
    int i = bookmark_index(t->url);
    if (i >= 0) {
        memmove(&books[i], &books[i + 1], sizeof(Bookmark) * (size_t)(nbook - i - 1));
        nbook--;
        snprintf(status, sizeof(status), "Yer imi silindi");
    } else if (nbook < MAX_BOOK && strcmp(t->url, START_URL)) {
        snprintf(books[nbook].url, URL_MAX, "%s", t->url);
        snprintf(books[nbook].title, sizeof(books[nbook].title), "%s", t->title[0] ? t->title : t->url);
        for (char *p = books[nbook].title; *p; p++) if (*p == '\t' || *p == '\n') *p = ' ';
        nbook++;
        snprintf(status, sizeof(status), "Yer imi eklendi");
    } else if (nbook >= MAX_BOOK) snprintf(status, sizeof(status), "Yer imi sınırına ulaşıldı");
    bookmarks_save();
}

/* ---------------------------------------------------------------- drawing */

static void line_thick(Canvas c, int x0, int y0, int x1, int y1, Color color) {
    line(c, x0, y0, x1, y1, color);
    line(c, x0 + 1, y0, x1 + 1, y1, color);
}

static void icon_x(Canvas c, int cx, int cy, Color color) {
    line_thick(c, cx - 4, cy - 4, cx + 3, cy + 3, color);
    line_thick(c, cx - 4, cy + 3, cx + 3, cy - 4, color);
}

static void icon_back(Canvas c, Rect r, bool right, Color color) {
    int cx = r.x + r.w / 2, cy = r.y + r.h / 2, d = right ? 1 : -1;
    line_thick(c, cx - 7 * d, cy, cx + 6 * d, cy, color);
    line_thick(c, cx + 6 * d, cy, cx + 1 * d, cy - 5, color);
    line_thick(c, cx + 6 * d, cy, cx + 1 * d, cy + 5, color);
}

static void icon_reload(Canvas c, Rect r, Color color) {
    static const int arc[11][2] = {{5, -4}, {7, -1}, {7, 2}, {4, 5}, {1, 7}, {-2, 7}, {-5, 4}, {-7, 1}, {-7, -2}, {-4, -5}, {-1, -7}};
    int cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    for (int i = 0; i + 1 < 11; i++) line_thick(c, cx + arc[i][0], cy + arc[i][1], cx + arc[i + 1][0], cy + arc[i + 1][1], color);
    line_thick(c, cx + 2, cy - 7, cx - 2, cy - 10, color);
    line_thick(c, cx + 2, cy - 7, cx - 2, cy - 3, color);
}

static void icon_star(Canvas c, Rect r, bool filled, Color color) {
    static const int unit[10][2] = {{0, -1000}, {588, -809}, {951, -309}, {951, 309}, {588, 809}, {0, 1000}, {-588, 809}, {-951, 309}, {-951, -309}, {-588, -809}};
    int cx = r.x + r.w / 2, cy = r.y + r.h / 2 + 1;
    int px[10], py[10];
    /* A five point star alternates outer and inner vertices: outer on even, inner (scaled) on odd. */
    for (int i = 0; i < 10; i++) {
        int rad = i % 2 ? 5 : 11;
        px[i] = cx + unit[i][0] * rad / 1000;
        py[i] = cy + unit[i][1] * rad / 1000;
    }
    if (filled) {
        for (int y = cy - 11; y <= cy + 11; y++)
            for (int x = cx - 11; x <= cx + 11; x++) {
                bool in = false;
                for (int i = 0, j = 9; i < 10; j = i++)
                    if ((py[i] > y) != (py[j] > y) && x < (px[j] - px[i]) * (y - py[i]) / (py[j] - py[i]) + px[i]) in = !in;
                if (in) fill(c, BOX(x, y, 1, 1), color);
            }
    }
    for (int i = 0; i < 10; i++) line(c, px[i], py[i], px[(i + 1) % 10], py[(i + 1) % 10], color);
}

static void caret_and_text(Canvas c, Rect r, Edit *e, bool focused, const char *hint) {
    Canvas tc = clipped(c, BOX(r.x + 8, r.y, r.w - 16, r.h));
    int base = r.y + r.h / 2 + 5;
    char tmp[URL_MAX];
    snprintf(tmp, e->caret + 1 < (int)sizeof(tmp) ? e->caret + 1 : (int)sizeof(tmp), "%s", e->text);
    int cw = text_width(BODY, tmp), off = 0, room = r.w - 24;
    if (focused && cw > room) off = cw - room;
    if (e->all && focused) fill(tc, BOX(r.x + 12 - off, r.y + 6, text_width(BODY, e->text) + 1, r.h - 12), SELECTION);
    if (e->len) text(tc, r.x + 12 - off, base, BODY, INK, e->text);
    else if (hint) text(tc, r.x + 12, base, BODY, 0x757575, hint);
    if (focused && !e->all) fill(tc, BOX(r.x + 12 + cw - off, r.y + 8, 1, r.h - 16), ACCENT);
}

static const char *tab_label(Tab *t) {
    if (t->loading) return "Yükleniyor...";
    return t->title[0] ? t->title : t->url;
}

static void draw_chrome(Canvas c) {
    int w = c.w;
    Tab *t = current();
    fill(c, BOX(0, 0, w, TAB_H), SURFACE);
    for (int i = 0; i < ntabs; i++) {
        Rect r = tab_rect(i);
        bool on = i == cur;
        if (on) rounded(c, BOX(r.x, r.y, r.w, r.h + 10), 7, WHITE, STROKE);
        else if (i + 1 < ntabs && i + 1 != cur) fill(c, BOX(r.x + r.w, r.y + 9, 1, r.h - 18), STROKE);
        text(clipped(c, BOX(r.x + 10, r.y, r.w - 38, r.h)), r.x + 12, r.y + r.h / 2 + 5, BODY, INK, tab_label(tabs[i]));
        Rect x = tab_close_rect(i);
        icon_x(c, x.x + x.w / 2, x.y + x.h / 2, on ? MUTED : 0x757575);
    }
    if (ntabs < MAX_TABS) {
        Rect n = newtab_rect();
        fill(c, BOX(n.x + n.w / 2 - 6, n.y + n.h / 2 - 1, 12, 2), MUTED);
        fill(c, BOX(n.x + n.w / 2 - 1, n.y + n.h / 2 - 6, 2, 12), MUTED);
    }
    fill(c, BOX(0, TAB_H, w, TOOL_H), WHITE);
    fill(c, BOX(0, TAB_H - 1, 8, 1), STROKE);
    {
        Rect r = tab_rect(cur);
        fill(c, BOX(0, TAB_H - 1, r.x, 1), STROKE);
        fill(c, BOX(r.x + r.w, TAB_H - 1, w - r.x - r.w, 1), STROKE);
    }
    bool can_back = t && t->hpos > 0, can_fwd = t && t->hpos + 1 < t->nhist;
    icon_back(c, back_rect(), false, can_back ? INK : 0xbdbdbd);
    icon_back(c, forward_rect(), true, can_fwd ? INK : 0xbdbdbd);
    icon_reload(c, reload_rect(), t ? INK : 0xbdbdbd);
    Rect a = addr_rect();
    rounded(c, a, 6, SURFACE, STROKE);
    fill(c, BOX(a.x + 4, a.y + a.h - 2, a.w - 8, 2), focus_area == F_ADDR ? ACCENT : STROKE);
    caret_and_text(c, a, &addr, focus_area == F_ADDR, "Ara veya adres yaz");
    bool marked = t && bookmark_index(t->url) >= 0;
    icon_star(c, star_rect(), marked, marked ? ACCENT : MUTED);
    int y = TAB_H + TOOL_H;
    if (nbook) {
        fill(c, BOX(0, y, w, BOOK_H), WHITE);
        for (int i = 0; i < nbook; i++) {
            Rect r = book_rect(i);
            if (r.x > w) break;
            rounded(c, r, 5, SURFACE, SURFACE);
            text(clipped(c, BOX(r.x + 8, r.y, r.w - 12, r.h)), r.x + 14, r.y + r.h / 2 + 5, BODY, INK, books[i].title);
        }
        y += BOOK_H;
    }
    if (find_open) {
        Rect b = find_bar_rect();
        fill(c, b, SURFACE);
        Rect in = find_input_rect();
        rounded(c, in, 5, WHITE, STROKE);
        fill(c, BOX(in.x + 3, in.y + in.h - 2, in.w - 6, 2), focus_area == F_FIND ? ACCENT : STROKE);
        caret_and_text(c, in, &find_edit, focus_area == F_FIND, "Sayfada bul");
        char count[40];
        int cm = t && t->page ? t->page->layout.current_match : -1;
        if (!find_edit.len) count[0] = 0;
        else if (!find_count) snprintf(count, sizeof(count), "Sonuç yok");
        else snprintf(count, sizeof(count), "%d / %d", cm + 1, find_count);
        text(c, in.x + in.w + 12, in.y + in.h / 2 + 5, BODY, MUTED, count);
        Rect p = find_prev_rect(), n = find_next_rect(), x = find_close_rect();
        int cx = p.x + p.w / 2, cy = p.y + p.h / 2;
        line_thick(c, cx - 5, cy + 3, cx, cy - 3, INK); line_thick(c, cx, cy - 3, cx + 5, cy + 3, INK);
        cx = n.x + n.w / 2; cy = n.y + n.h / 2;
        line_thick(c, cx - 5, cy - 3, cx, cy + 3, INK); line_thick(c, cx, cy + 3, cx + 5, cy - 3, INK);
        icon_x(c, x.x + x.w / 2, x.y + x.h / 2, INK);
        y += FIND_H;
    }
    fill(c, BOX(0, y - 1, w, 1), STROKE);
}

static void draw_status(Canvas c) {
    int y = c.h - STATUS_H;
    fill(c, BOX(0, y, c.w, STATUS_H), SURFACE);
    fill(c, BOX(0, y, c.w, 1), STROKE);
    text(clipped(c, BOX(10, y, c.w - 20, STATUS_H)), 12, y + STATUS_H / 2 + 5, BODY, MUTED, status);
}

static void draw_all(void) {
    Canvas c = window_buffer(&win);
    Tab *t = current();
    Rect cr = content_rect();
    if (t && t->page) {
        clamp_scroll(t);
        page_paint(t->page, c, cr, t->scroll);
        int total = page_height(t->page);
        if (total > cr.h) {
            int th = max_i(30, (int)((int64_t)cr.h * cr.h / total));
            int ty = cr.y + (int)((int64_t)t->scroll * (cr.h - th) / max_i(1, total - cr.h));
            fill(c, BOX(cr.x + cr.w - SCROLL_W, cr.y, SCROLL_W, cr.h), SURFACE);
            rounded(c, BOX(cr.x + cr.w - SCROLL_W + 3, ty + 2, 6, th - 4), 3, 0x9a9a9a, 0x9a9a9a);
        }
    } else fill(c, cr, WHITE);
    draw_chrome(c);
    draw_status(c);
    window_present(&win, c.clip);
}

static void set_window_title(void) {
    Tab *t = current();
    DisplayPacket p = {.type = D_TITLE};
    snprintf(p.title, sizeof(p.title), "%s · Ufuk", t && t->title[0] ? t->title : "Ufuk");
    window_send(&win, &p);
}

/* ---------------------------------------------------------------- building pages */

static void html_escape(Buf *b, const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) {
        switch (s[i]) {
        case '&': buf_str(b, "&amp;"); break;
        case '<': buf_str(b, "&lt;"); break;
        case '>': buf_str(b, "&gt;"); break;
        case '"': buf_str(b, "&quot;"); break;
        default: buf_ch(b, s[i]);
        }
    }
}

static const char *PAGE_STYLE =
    "<style>body{margin:0;background:#f5f5f5;color:#1a1a1a;font-size:16px}"
    ".wrap{max-width:640px;margin:0 auto;padding:48px 20px}"
    "h1{font-size:32px;margin:0 0 8px;color:#0f6cbd}"
    ".card{background:#fff;border:1px solid #d1d1d1;border-radius:8px;padding:20px 24px;margin:20px 0}"
    ".muted{color:#424242}.mono{font-family:monospace;color:#424242;word-wrap:break-word}"
    "a.tile{display:inline-block;background:#f5f5f5;border:1px solid #d1d1d1;border-radius:6px;padding:8px 14px;margin:0 8px 8px 0;color:#1a1a1a;text-decoration:none}"
    "input[type=search]{width:360px}</style>";

static void error_html(Buf *b, const char *title, const char *message, const char *detail, const char *url) {
    buf_str(b, "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>");
    html_escape(b, title, strlen(title));
    buf_str(b, "</title>");
    buf_str(b, PAGE_STYLE);
    buf_str(b, "</head><body><div class=\"wrap\"><h1>");
    html_escape(b, title, strlen(title));
    buf_str(b, "</h1><div class=\"card\"><p>");
    html_escape(b, message, strlen(message));
    buf_str(b, "</p>");
    if (detail && *detail) { buf_str(b, "<p class=\"muted\">"); html_escape(b, detail, strlen(detail)); buf_str(b, "</p>"); }
    if (url && *url) {
        buf_str(b, "<p class=\"mono\">"); html_escape(b, url, strlen(url)); buf_str(b, "</p><p><a href=\"");
        html_escape(b, url, strlen(url));
        buf_str(b, "\">Yeniden dene</a> &nbsp; ");
    } else buf_str(b, "<p>");
    buf_str(b, "<a href=\"" START_URL "\">Başlangıç sayfası</a></p></div></div></body></html>");
}

static void start_html(Buf *b) {
    buf_str(b, "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>Başlangıç</title>");
    buf_str(b, PAGE_STYLE);
    buf_str(b, "</head><body><div class=\"wrap\"><h1>Ufuk</h1><p class=\"muted\">Prizma için küçük bir web tarayıcısı.</p>"
               "<div class=\"card\"><form action=\"https://html.duckduckgo.com/html/\" method=\"get\">"
               "<input type=\"search\" name=\"q\" placeholder=\"Web'de ara\"> <input type=\"submit\" value=\"Ara\"></form></div>"
               "<div class=\"card\"><h3 style=\"margin-top:0\">Yer imleri</h3>");
    if (!nbook) buf_str(b, "<p class=\"muted\">Henüz yer imi yok. Bir sayfadayken adres çubuğundaki yıldıza tıklayın.</p>");
    for (int i = 0; i < nbook; i++) {
        buf_str(b, "<a class=\"tile\" href=\"");
        html_escape(b, books[i].url, strlen(books[i].url));
        buf_str(b, "\">");
        html_escape(b, books[i].title, strlen(books[i].title));
        buf_str(b, "</a>");
    }
    buf_str(b, "</div><div class=\"card\"><h3 style=\"margin-top:0\">Deneme sayfaları</h3>"
               "<a class=\"tile\" href=\"Sistem:/Ayarlar/ufuk-test/yazi.html\">Yazı</a>"
               "<a class=\"tile\" href=\"Sistem:/Ayarlar/ufuk-test/listeler.html\">Listeler</a>"
               "<a class=\"tile\" href=\"Sistem:/Ayarlar/ufuk-test/tablolar.html\">Tablolar</a>"
               "<a class=\"tile\" href=\"Sistem:/Ayarlar/ufuk-test/baglantilar.html\">Bağlantılar</a>"
               "<a class=\"tile\" href=\"Sistem:/Ayarlar/ufuk-test/css.html\">CSS</a>"
               "<a class=\"tile\" href=\"Sistem:/Ayarlar/ufuk-test/turkce.html\">Türkçe</a>"
               "<a class=\"tile\" href=\"Sistem:/Ayarlar/ufuk-test/gorsel.html\">Görseller</a>"
               "<a class=\"tile\" href=\"Sistem:/Ayarlar/ufuk-test/uzun.html\">Uzun sayfa</a>"
               "<a class=\"tile\" href=\"Sistem:/Ayarlar/ufuk-test/form.html\">Form</a></div></div></body></html>");
}

static bool starts_with_i(const char *s, const char *p) { return !uf_strncasecmp(s, p, strlen(p)); }

static const char *type_for_path(const char *url) {
    const char *dot = strrchr(url, '.');
    if (!dot) return "text/html";
    if (!uf_strcasecmp(dot, ".txt") || !uf_strcasecmp(dot, ".md")) return "text/plain";
    if (!uf_strcasecmp(dot, ".png")) return "image/png";
    if (!uf_strcasecmp(dot, ".jpg") || !uf_strcasecmp(dot, ".jpeg")) return "image/jpeg";
    if (!uf_strcasecmp(dot, ".gif")) return "image/gif";
    return "text/html";
}

static bool looks_like_html(const char *body, size_t len) {
    for (size_t i = 0; i < len && i < 512; i++) { if (uf_space(body[i])) continue; return body[i] == '<'; }
    return false;
}

static void classify_error(const char *error, int status_code, const char **title, const char **message) {
    char e[160];
    snprintf(e, sizeof(e), "%s", error);
    if (uf_memmem_i(e, strlen(e), "sertifika", 9) || uf_memmem_i(e, strlen(e), "TLS", 3) || uf_memmem_i(e, strlen(e), "güvenli", 8)) {
        *title = "Bağlantı güvenli değil";
        *message = "Sitenin sertifikası doğrulanamadı, bu yüzden sayfa açılmadı.";
    } else if (uf_memmem_i(e, strlen(e), "bulunamad", 9) || uf_memmem_i(e, strlen(e), "DNS", 3) || uf_memmem_i(e, strlen(e), "çözümlen", 9)) {
        *title = "Site bulunamadı";
        *message = "Adres çözümlenemedi. Yazımı kontrol edin ya da sonra tekrar deneyin.";
    } else if (uf_memmem_i(e, strlen(e), "Ağ", 3) || uf_memmem_i(e, strlen(e), "bağlantı yok", 12)) {
        *title = "Ağ bağlantısı yok";
        *message = "Bilgisayar ağa bağlı görünmüyor. Bağlantıyı kontrol edip yeniden deneyin.";
    } else {
        *title = "Sayfaya ulaşılamıyor";
        *message = status_code ? "Sunucu geçerli bir yanıt vermedi." : "Sunucuyla bağlantı kurulamadı.";
    }
}

static Page *page_from_html(const char *url, const Buf *html, const char *content_type) {
    Page *p = page_new(url);
    if (p) page_set_html(p, html->data ? html->data : "", html->len, content_type);
    return p;
}

static Page *error_page(const char *url, const char *error, int code) {
    const char *title, *message;
    classify_error(error, code, &title, &message);
    Buf b = {0};
    error_html(&b, title, message, error, url);
    Page *p = page_from_html(url, &b, "text/html; charset=utf-8");
    free(b.data);
    return p;
}

/* Builds the Page for url. final receives the address to show (after redirects). */
static Page *build_page(const char *url, const char *post, char *final, size_t fsize) {
    snprintf(final, fsize, "%s", url);
    Buf b = {0};
    Page *p = NULL;
    if (starts_with_i(url, "ufuk:")) {
        const char *what = url + 5;
        start_html(&b);
        if (*what && strcmp(what, "başlangıç") && uf_strcasecmp(what, "baslangic")) {
            b.len = 0;
            error_html(&b, "Sayfa yok", "Bu ufuk: adresi tanınmıyor.", NULL, NULL);
        }
        p = page_from_html(url, &b, "text/html; charset=utf-8");
        free(b.data);
        return p;
    }
    bool source = starts_with_i(url, "view-source:");
    const char *target = source ? url + 12 : url;
    /* A file path has no query or fragment: a form submitted to a local page loads the file itself. */
    char local[URL_MAX];
    if (!strstr(target, "://")) {
        snprintf(local, sizeof(local), "%s", target);
        for (char *q = local; *q; q++) if (*q == '?' || *q == '#') { *q = 0; break; }
    } else snprintf(local, sizeof(local), "%s", target);
    struct fetch_result r;
    int rc = post ? net_post(local, "application/x-www-form-urlencoded", post, strlen(post), &r) : net_fetch(local, &r);
    if (rc < 0 || r.status == 0) {
        p = error_page(url, r.error[0] ? r.error : "Sunucuyla bağlantı kurulamadı.", r.status);
        fetch_free(&r);
        return p;
    }
    if (r.final_url[0] && !source && strcmp(r.final_url, local)) snprintf(final, fsize, "%s", r.final_url);
    const char *type = r.content_type[0] ? r.content_type : type_for_path(target);
    bool is_html = starts_with_i(type, "text/html") || starts_with_i(type, "application/xhtml");
    bool is_text = starts_with_i(type, "text/") || starts_with_i(type, "application/json") || starts_with_i(type, "application/xml") ||
                   starts_with_i(type, "application/javascript");
    bool is_image = starts_with_i(type, "image/");
    if (source || (!is_html && is_text) || (!r.content_type[0] && !looks_like_html(r.body, r.length) && is_html)) {
        buf_str(&b, "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>");
        html_escape(&b, source ? "Kaynak" : target, source ? 6 : strlen(target));
        buf_str(&b, "</title><style>body{margin:12px}pre{margin:0;font-size:14px;white-space:pre-wrap;word-wrap:break-word}</style></head><body><pre>");
        html_escape(&b, r.body ? r.body : "", r.length);
        buf_str(&b, "</pre></body></html>");
        p = page_from_html(final, &b, "text/html; charset=utf-8");
        if (source && p && p->doc) { free(p->doc->title); p->doc->title = uf_strdup("Kaynak"); }
        if (source && p && p->doc) snprintf(final, fsize, "%s", url);
    } else if (is_image) {
        buf_str(&b, "<!DOCTYPE html><html><head><title>Görsel</title><style>body{margin:0;background:#f5f5f5;text-align:center}img{margin:20px}</style></head><body><img src=\"");
        html_escape(&b, final, strlen(final));
        buf_str(&b, "\"></body></html>");
        p = page_from_html(final, &b, "text/html; charset=utf-8");
        Image *im = p ? page_image_for_url(p, final, true) : NULL;
        if (im) { im->requested = true; if (!image_decode(im, r.body, r.length)) im->failed = true; }
    } else if (is_html) {
        p = page_new(final);
        if (p) page_set_html(p, r.body ? r.body : "", r.length, r.content_type);
        if (p && r.status >= 400 && !r.length) {
            page_free(p);
            char code[160];
            snprintf(code, sizeof(code), "Sunucu %d kodlu bir yanıt verdi.", r.status);
            Buf e = {0};
            error_html(&e, r.status == 404 ? "Sayfa bulunamadı" : "Sayfa açılamadı", code, NULL, final);
            p = page_from_html(final, &e, "text/html; charset=utf-8");
            free(e.data);
        }
    } else {
        char detail[256];
        snprintf(detail, sizeof(detail), "Dosya türü: %s, boyut: %d KB", type, (int)(r.length / 1024));
        error_html(&b, "Bu dosya görüntülenemiyor", "Ufuk bu türdeki dosyaları açamıyor.", detail, NULL);
        p = page_from_html(final, &b, "text/html; charset=utf-8");
    }
    free(b.data);
    fetch_free(&r);
    return p;
}

/* ---------------------------------------------------------------- tabs and navigation */

static void layout_tab(Tab *t) {
    if (!t->page) return;
    page_layout(t->page, vw(), content_rect().h);
    t->laid_w = vw();
    clamp_scroll(t);
}

static void sync_address(void) {
    Tab *t = current();
    edit_set(&addr, t ? t->url : "");
}

static void scroll_to_fragment(Tab *t, const char *frag) {
    if (!t->page || !t->page->doc || !*frag) return;
    Node *n = dom_get_element_by_id(t->page->doc, frag);
    if (!n) {
        /* <a name="x"> anchors */
        for (Node *c = t->page->doc->all; c; c = c->all_next)
            if (c->type == NODE_ELEMENT && c->tag == TAG_A) { const char *nm = dom_get_attr(c, "name"); if (nm && !strcmp(nm, frag)) { n = c; break; } }
    }
    if (!n) return;
    int y = page_node_y(t->page, n);
    if (y >= 0) { t->scroll = y; clamp_scroll(t); }
}

static void navigate(Tab *t, const char *url, const char *post, enum NavMode mode) {
    if (t->nhist) t->hist[t->hpos].scroll = t->scroll;
    t->loading = true;
    snprintf(status, sizeof(status), "Yükleniyor: %s", url);
    if (t == current()) { draw_all(); }
    char final[URL_MAX];
    Page *np = build_page(url, post, final, sizeof(final));
    t->loading = false;
    status[0] = 0;
    if (!np) { snprintf(status, sizeof(status), "Sayfa oluşturulamadı"); return; }
    page_fetch_styles(np);
    page_free(t->page);
    t->page = np;
    snprintf(t->url, sizeof(t->url), "%s", final);
    t->title[0] = 0;
    if (np->doc && np->doc->title && np->doc->title[0]) snprintf(t->title, sizeof(t->title), "%s", np->doc->title);
    else if (strcmp(final, START_URL)) {
        const char *s = strstr(final, "://");
        snprintf(t->title, sizeof(t->title), "%s", s ? s + 3 : final);
    } else snprintf(t->title, sizeof(t->title), "Başlangıç");
    t->scroll = 0;
    layout_tab(t);
    if (mode == NAV_HISTORY) t->scroll = t->hist[t->hpos].scroll;
    const char *hash = strchr(final, '#');
    if (hash && mode != NAV_HISTORY) scroll_to_fragment(t, hash + 1);
    clamp_scroll(t);
    if (mode == NAV_PUSH) {
        for (int i = t->hpos + 1; i < t->nhist; i++) free(t->hist[i].post);
        t->nhist = t->nhist ? t->hpos + 1 : 0;
        if (t->nhist == MAX_HIST) {
            free(t->hist[0].post);
            memmove(&t->hist[0], &t->hist[1], sizeof(HistEntry) * (MAX_HIST - 1));
            t->nhist--;
        }
        HistEntry *h = &t->hist[t->nhist];
        snprintf(h->url, sizeof(h->url), "%s", final);
        h->post = post ? uf_strdup(post) : NULL;
        h->scroll = 0;
        t->hpos = t->nhist++;
    } else if (mode == NAV_RELOAD) snprintf(t->hist[t->hpos].url, sizeof(t->hist[t->hpos].url), "%s", final);
    find_count = 0;
    if (find_open && find_edit.len && t->page) find_count = page_find(t->page, find_edit.text);
    if (t == current()) { sync_address(); set_window_title(); }
}

static void go_history(Tab *t, int delta) {
    int to = t->hpos + delta;
    if (to < 0 || to >= t->nhist) return;
    t->hist[t->hpos].scroll = t->scroll;
    t->hpos = to;
    navigate(t, t->hist[to].url, t->hist[to].post, NAV_HISTORY);
}

static void reload(Tab *t) {
    if (!t->nhist) return;
    navigate(t, t->hist[t->hpos].url, t->hist[t->hpos].post, NAV_RELOAD);
}

static void free_tab(Tab *t) {
    page_free(t->page);
    for (int i = 0; i < t->nhist; i++) free(t->hist[i].post);
    free(t);
}

static void select_tab(int i) {
    if (i < 0 || i >= ntabs) return;
    cur = i;
    Tab *t = current();
    if (t->page && t->laid_w != vw()) layout_tab(t);
    status[0] = 0;
    find_count = 0;
    if (find_open && find_edit.len && t->page) find_count = page_find(t->page, find_edit.text);
    sync_address();
    set_window_title();
}

static void new_tab(const char *url, bool select) {
    if (ntabs >= MAX_TABS) { snprintf(status, sizeof(status), "En fazla %d sekme açılabilir", MAX_TABS); return; }
    Tab *t = calloc(1, sizeof(*t));
    if (!t) return;
    int at = ntabs++; /* new tabs go to the end */
    tabs[at] = t;
    int previous = cur;
    if (select) cur = at;
    snprintf(t->url, sizeof(t->url), "%s", url);
    if (select) { sync_address(); focus_area = F_PAGE; }
    navigate(t, url, NULL, NAV_PUSH);
    if (!select) cur = previous;
    if (select) { sync_address(); set_window_title(); }
}

static bool close_tab(int i) { /* returns false when the last tab closed: the app exits */
    free_tab(tabs[i]);
    memmove(&tabs[i], &tabs[i + 1], sizeof(Tab *) * (size_t)(ntabs - i - 1));
    ntabs--;
    if (!ntabs) return false;
    if (cur >= ntabs) cur = ntabs - 1;
    else if (i < cur) cur--;
    select_tab(cur);
    return true;
}

static bool is_ipv4(const char *s) {
    int dots = 0;
    for (; *s && *s != ':' && *s != '/'; s++) { if (*s == '.') dots++; else if (!uf_digit(*s)) return false; }
    return dots == 3;
}

/* Address bar text to a URL: addresses stay, bare domains get https://, anything else is a search. */
static void address_to_url(const char *in, char *out, size_t size) {
    while (uf_space(*in)) in++;
    char s[URL_MAX];
    snprintf(s, sizeof(s), "%s", in);
    size_t n = strlen(s);
    while (n && uf_space(s[n - 1])) s[--n] = 0;
    bool spaces = false;
    for (size_t i = 0; i < n; i++) if (uf_space(s[i])) spaces = true;
    bool volume = n >= 3 && strstr(s, ":/") != NULL && strstr(s, "://") == NULL;
    if (!n) snprintf(out, size, "%s", START_URL);
    else if (starts_with_i(s, "ufuk:") || starts_with_i(s, "view-source:") || volume) snprintf(out, size, "%s", s);
    else if (strstr(s, "://") && !spaces) snprintf(out, size, "%s", s);
    else if (!spaces && (!strncmp(s, "localhost", 9) || is_ipv4(s))) snprintf(out, size, "http://%s", s);
    else if (!spaces && strchr(s, '.') && s[0] != '.' && s[n - 1] != '.') snprintf(out, size, "https://%s", s);
    else {
        char *q = url_encode(s, n, true);
        snprintf(out, size, "https://html.duckduckgo.com/html/?q=%s", q ? q : "");
        free(q);
    }
}

static void open_link(Node *a, bool in_new_tab) {
    Tab *t = current();
    char url[URL_MAX];
    if (!t || !page_link_url(t->page, a, url, sizeof(url))) return;
    if (starts_with_i(url, "javascript:") || starts_with_i(url, "mailto:") || starts_with_i(url, "tel:")) {
        snprintf(status, sizeof(status), "Bu bağlantı türü desteklenmiyor");
        return;
    }
    const char *hash = strchr(url, '#');
    if (hash && !in_new_tab) {
        size_t base = (size_t)(hash - url);
        const char *cur_hash = strchr(t->url, '#');
        size_t cur_base = cur_hash ? (size_t)(cur_hash - t->url) : strlen(t->url);
        if (base == cur_base && !strncmp(url, t->url, base)) { scroll_to_fragment(t, hash + 1); return; }
    }
    if (in_new_tab) new_tab(url, false); else navigate(t, url, NULL, NAV_PUSH);
}

static void submit_form(Tab *t, Node *form, Node *submitter) {
    char url[URL_MAX];
    char *body;
    if (!form_request(t->page, form, submitter, url, sizeof(url), &body)) { snprintf(status, sizeof(status), "Form gönderilemedi"); return; }
    t->page->doc->focus = NULL;
    navigate(t, url, body, NAV_PUSH);
    free(body);
}

/* ---------------------------------------------------------------- controls in the page */

static int control_caret_at(Node *n, Rect r, int px, int py) {
    const char *value = control_value(n);
    int font = ufuk_style_font(n->style), asc = webfont_ascent(font), lh = asc + webfont_descent(font) + 4;
    int line = 0, start = 0;
    if (control_is_textarea(n)) {
        line = clamp_i((py - r.y - 6) / lh, 0, 1000);
        const char *p = value;
        int l = 0;
        while (l < line && *p) { if (*p == '\n') l++; p++; }
        start = (int)(p - value);
        if (l < line) line = l;
    }
    int end = start;
    while (value[end] && value[end] != '\n') end++;
    int rel = px - r.x - 8, best = start;
    for (int i = start; i <= end;) {
        if (webfont_width(font, value + start, (size_t)(i - start)) > rel) break;
        best = i;
        if (i == end) break;
        i = next_char(value, end, i);
    }
    return best;
}

static void focus_control(Node *n, int caret) {
    Tab *t = current();
    t->page->doc->focus = n;
    t->page->doc->caret = caret;
    focus_area = F_PAGE;
}

static void show_select_menu(Node *sel, int x, int y) {
    Menu m;
    menu_begin(&m);
    int count = 0;
    menu_node = sel;
    for (Node *c = sel->first_child; c && count < 12; c = c->next) {
        Node *it = c->tag == TAG_OPTGROUP ? c->first_child : c;
        for (; it && count < 12; it = c->tag == TAG_OPTGROUP ? it->next : NULL) {
            if (it->tag != TAG_OPTION) continue;
            char *text = dom_text_content(it);
            char id[16], label[40];
            snprintf(id, sizeof(id), "opt%d", count);
            snprintf(label, sizeof(label), "%s", text ? text : "");
            free(text);
            menu_options[count] = it;
            menu_add(&m, id, label, 0);
            count++;
        }
    }
    menu_show(&win, &m, x, y);
}

static Node *tab_order_next(Document *d, Node *after, bool backwards) {
    Node *list[256];
    int n = 0;
    /* Collect the controls in document order without recursion. */
    Node *walk = d->root;
    while (walk && n < 256) {
        if (walk->type == NODE_ELEMENT && walk->style && walk->style->display != DSP_NONE) {
            int k = control_kind(walk);
            if ((k != CT_NONE && k != CT_HIDDEN && !dom_get_attr(walk, "disabled")) || (walk->tag == TAG_BUTTON && !dom_get_attr(walk, "disabled")))
                list[n++] = walk;
        }
        if (walk->first_child && !(walk->type == NODE_ELEMENT && walk->style && walk->style->display == DSP_NONE)) walk = walk->first_child;
        else {
            while (walk && !walk->next) walk = walk->parent;
            if (walk) walk = walk->next;
        }
    }
    if (!n) return NULL;
    int at = -1;
    for (int i = 0; i < n; i++) if (list[i] == after) at = i;
    if (backwards) return list[at <= 0 ? n - 1 : at - 1];
    return list[at + 1 >= n ? 0 : at + 1];
}

static void scroll_to_node(Tab *t, Node *n) {
    int y = page_node_y(t->page, n);
    Rect cr = content_rect();
    if (y < 0) return;
    if (y < t->scroll + 20) t->scroll = max_i(0, y - 20);
    else if (y > t->scroll + cr.h - 70) t->scroll = y - cr.h + 70;
    clamp_scroll(t);
}

static void activate_control(Tab *t, Node *n, int x, int y) {
    int kind = control_kind(n);
    Node *form = form_owner(n);
    switch (kind) {
    case CT_CHECKBOX: case CT_RADIO: control_click(t->page, n); focus_control(n, 0); break;
    case CT_SUBMIT: if (form) submit_form(t, form, n); break;
    case CT_RESET: if (form) form_reset(form); break;
    case CT_SELECT: focus_control(n, 0); show_select_menu(n, x, y); break;
    case CT_BUTTON: case CT_FILE: focus_control(n, 0); break;
    case CT_NONE:
        if (n->tag == TAG_BUTTON) {
            const char *type = dom_get_attr(n, "type");
            if (form && (!type || !uf_strcasecmp(type, "submit"))) submit_form(t, form, n);
            else if (form && type && !uf_strcasecmp(type, "reset")) form_reset(form);
        }
        break;
    default: break;
    }
}

/* Typing into the focused text control. */
static bool control_key(Tab *t, const struct prizma_input_event *k) {
    Document *d = t->page->doc;
    Node *n = d->focus;
    if (!n) return false;
    bool ctrl = k->modifiers & PRIZMA_MOD_CTRL, shift = k->modifiers & PRIZMA_MOD_SHIFT;
    if (k->keycode == PRIZMA_KEY_ESC) { d->focus = NULL; return true; }
    if (k->keycode == PRIZMA_KEY_TAB) {
        Node *next = tab_order_next(d, n, shift);
        d->focus = next;
        d->caret = next && control_is_text(next) ? (int)strlen(control_value(next)) : 0;
        if (next) scroll_to_node(t, next);
        return true;
    }
    int kind = control_kind(n);
    if (kind == CT_CHECKBOX || kind == CT_RADIO || kind == CT_SUBMIT || kind == CT_BUTTON || n->tag == TAG_BUTTON || kind == CT_RESET) {
        if (k->keycode == KEY_SPACE || k->keycode == PRIZMA_KEY_ENTER) activate_control(t, n, 0, 0);
        return k->keycode == KEY_SPACE || k->keycode == PRIZMA_KEY_ENTER;
    }
    if (kind == CT_SELECT) return false;
    if (!control_is_text(n)) return false;
    char *value = uf_strdup(control_value(n));
    if (!value) return true;
    int len = (int)strlen(value), caret = clamp_i(d->caret, 0, len);
    bool changed = false;
    if (ctrl && k->keycode == KEY_V) { paste_target = PASTE_CONTROL; clipboard_get(&win); free(value); return true; }
    if (ctrl && (k->keycode == KEY_C || k->keycode == KEY_X)) { clipboard_set(&win, value, (size_t)len); if (k->keycode == KEY_X) { value[0] = 0; len = 0; caret = 0; changed = true; } }
    else if (k->keycode == PRIZMA_KEY_LEFT) caret = prev_char(value, caret);
    else if (k->keycode == PRIZMA_KEY_RIGHT) caret = next_char(value, len, caret);
    else if (k->keycode == PRIZMA_KEY_HOME) { while (caret && value[caret - 1] != '\n') caret--; }
    else if (k->keycode == PRIZMA_KEY_END) { while (caret < len && value[caret] != '\n') caret++; }
    else if (k->keycode == PRIZMA_KEY_BACKSPACE && caret) { int p = prev_char(value, caret); memmove(value + p, value + caret, (size_t)(len - caret) + 1); caret = p; changed = true; }
    else if (k->keycode == PRIZMA_KEY_DELETE && caret < len) { int nx = next_char(value, len, caret); memmove(value + caret, value + nx, (size_t)(len - nx) + 1); changed = true; }
    else if (k->keycode == PRIZMA_KEY_ENTER) {
        if (control_is_textarea(n)) {
            char *nv = malloc((size_t)len + 2);
            if (nv) { memcpy(nv, value, (size_t)caret); nv[caret] = '\n'; memcpy(nv + caret + 1, value + caret, (size_t)(len - caret) + 1); free(value); value = nv; caret++; changed = true; }
        } else {
            Node *form = form_owner(n);
            free(value);
            if (form) submit_form(t, form, NULL);
            return true;
        }
    } else if (!ctrl && (unsigned char)k->text[0] >= 32) {
        size_t add = strlen(k->text);
        char *nv = malloc((size_t)len + add + 1);
        if (nv) { memcpy(nv, value, (size_t)caret); memcpy(nv + caret, k->text, add); memcpy(nv + caret + add, value + caret, (size_t)(len - caret) + 1); free(value); value = nv; caret += (int)add; changed = true; }
    } else { free(value); return false; }
    if (changed) control_set_value(n, value);
    d->caret = caret;
    free(value);
    return true;
}

static void paste_text(const char *text, size_t len) {
    Tab *t = current();
    char clean[CLIP_MAX + 1];
    size_t n = 0;
    for (size_t i = 0; i < len && n < sizeof(clean) - 1; i++) clean[n++] = text[i] == '\n' || text[i] == '\r' ? ' ' : text[i];
    clean[n] = 0;
    if (paste_target == PASTE_ADDR) edit_insert(&addr, clean, n);
    else if (paste_target == PASTE_FIND) {
        edit_insert(&find_edit, clean, n);
        if (t && t->page) find_count = page_find(t->page, find_edit.text);
    } else if (paste_target == PASTE_CONTROL && t && t->page && t->page->doc->focus) {
        Node *c = t->page->doc->focus;
        if (control_is_text(c)) {
            const char *keep = control_is_textarea(c) ? text : clean;
            size_t kl = control_is_textarea(c) ? len : n;
            const char *old = control_value(c);
            int oldlen = (int)strlen(old), caret = clamp_i(t->page->doc->caret, 0, oldlen);
            char *nv = malloc((size_t)oldlen + kl + 1);
            if (nv) {
                memcpy(nv, old, (size_t)caret);
                memcpy(nv + caret, keep, kl);
                memcpy(nv + caret + kl, old + caret, (size_t)(oldlen - caret) + 1);
                control_set_value(c, nv);
                t->page->doc->caret = caret + (int)kl;
                free(nv);
            }
        }
    }
    paste_target = PASTE_NONE;
}

/* ---------------------------------------------------------------- input */

static void open_find(void) {
    find_open = true;
    focus_area = F_FIND;
    find_edit.all = find_edit.len > 0;
    Tab *t = current();
    if (t && t->page) { find_count = find_edit.len ? page_find(t->page, find_edit.text) : 0; }
    if (t) clamp_scroll(t);
}
static void close_find(void) {
    find_open = false;
    find_count = 0;
    focus_area = F_PAGE;
    Tab *t = current();
    if (t && t->page) { page_find(t->page, ""); clamp_scroll(t); }
}
static void find_step(int dir) {
    Tab *t = current();
    if (!t || !t->page || !find_count) return;
    int y = page_find_step(t->page, dir);
    if (y >= 0) {
        Rect cr = content_rect();
        if (y < t->scroll + 10 || y > t->scroll + cr.h - 60) t->scroll = max_i(0, y - cr.h / 3);
        clamp_scroll(t);
    }
}
static void find_changed(void) {
    Tab *t = current();
    if (!t || !t->page) return;
    find_count = page_find(t->page, find_edit.text);
    if (find_count) { int y = t->page->layout.matches[0].r.y; Rect cr = content_rect(); if (y < t->scroll || y > t->scroll + cr.h - 60) t->scroll = max_i(0, y - cr.h / 3); clamp_scroll(t); }
}

static void focus_address(void) {
    focus_area = F_ADDR;
    addr.all = addr.len > 0;
    addr.caret = addr.len;
}

static void do_back(void) { Tab *t = current(); if (t) go_history(t, -1); }
static void do_forward(void) { Tab *t = current(); if (t) go_history(t, 1); }
static void do_reload(void) { Tab *t = current(); if (t) reload(t); }

static bool on_key(const struct prizma_input_event *k) {
    if (!k->pressed) return false;
    Tab *t = current();
    bool ctrl = k->modifiers & PRIZMA_MOD_CTRL, alt = k->modifiers & PRIZMA_MOD_ALT, shift = k->modifiers & PRIZMA_MOD_SHIFT;
    if (ctrl) {
        switch (k->keycode) {
        case KEY_L: focus_address(); return true;
        case KEY_T: new_tab(START_URL, true); focus_address(); addr.all = false; addr.text[0] = 0; addr.len = addr.caret = 0; return true;
        case KEY_W: if (!close_tab(cur)) exit(0); return true;
        case KEY_F: open_find(); return true;
        case KEY_R: do_reload(); return true;
        case KEY_D: if (t) bookmark_toggle(t); return true;
        case PRIZMA_KEY_TAB: if (ntabs > 1) select_tab(shift ? (cur + ntabs - 1) % ntabs : (cur + 1) % ntabs); return true;
        }
    }
    if (k->keycode == KEY_F5) { do_reload(); return true; }
    if (alt && k->keycode == PRIZMA_KEY_LEFT) { do_back(); return true; }
    if (alt && k->keycode == PRIZMA_KEY_RIGHT) { do_forward(); return true; }

    if (focus_area == F_ADDR) {
        if (k->keycode == PRIZMA_KEY_ENTER) {
            char url[URL_MAX];
            address_to_url(addr.text, url, sizeof(url));
            focus_area = F_PAGE;
            if (t) navigate(t, url, NULL, NAV_PUSH);
            return true;
        }
        if (k->keycode == PRIZMA_KEY_ESC) { sync_address(); focus_area = F_PAGE; return true; }
        if (ctrl && k->keycode == KEY_V) { paste_target = PASTE_ADDR; clipboard_get(&win); return true; }
        edit_key(&addr, k);
        return true;
    }
    if (focus_area == F_FIND) {
        if (k->keycode == PRIZMA_KEY_ESC) { close_find(); return true; }
        if (k->keycode == PRIZMA_KEY_ENTER) { find_step(shift ? -1 : 1); return true; }
        if (ctrl && k->keycode == KEY_V) { paste_target = PASTE_FIND; clipboard_get(&win); return true; }
        if (edit_key(&find_edit, k)) find_changed();
        return true;
    }
    if (!t || !t->page) return false;
    if (t->page->doc->focus && control_key(t, k)) return true;
    int page_h = content_rect().h;
    switch (k->keycode) {
    case PRIZMA_KEY_DOWN: t->scroll += 48; break;
    case PRIZMA_KEY_UP: t->scroll -= 48; break;
    case KEY_PGDN: t->scroll += page_h - 48; break;
    case KEY_PGUP: t->scroll -= page_h - 48; break;
    case KEY_SPACE: t->scroll += shift ? -(page_h - 48) : page_h - 48; break;
    case PRIZMA_KEY_HOME: t->scroll = 0; break;
    case PRIZMA_KEY_END: t->scroll = max_scroll(t); break;
    case PRIZMA_KEY_TAB: {
        Node *next = tab_order_next(t->page->doc, t->page->doc->focus, shift);
        t->page->doc->focus = next;
        t->page->doc->caret = next && control_is_text(next) ? (int)strlen(control_value(next)) : 0;
        if (next) scroll_to_node(t, next);
        break;
    }
    case PRIZMA_KEY_ESC: if (find_open) close_find(); break;
    default: return false;
    }
    clamp_scroll(t);
    return true;
}

static void show_page_menu(int x, int y, Node *link) {
    Tab *t = current();
    Menu m;
    menu_begin(&m);
    if (link && page_link_url(t->page, link, menu_url, sizeof(menu_url))) {
        menu_add(&m, "newtab", "Yeni sekmede aç", 0);
        menu_add(&m, "copylink", "Bağlantıyı kopyala", 0);
    }
    uint32_t sep = link ? MENU_SEPARATOR : 0;
    menu_add(&m, "back", "Geri", sep | (t->hpos > 0 ? 0 : MENU_DISABLED));
    menu_add(&m, "forward", "İleri", t->hpos + 1 < t->nhist ? 0 : MENU_DISABLED);
    menu_add(&m, "reload", "Yenile", 0);
    menu_add(&m, "source", "Sayfa kaynağını görüntüle", MENU_SEPARATOR | (starts_with_i(t->url, "ufuk:") || starts_with_i(t->url, "view-source:") ? MENU_DISABLED : 0));
    menu_show(&win, &m, x, y);
}

static void on_pick(const GuiEvent *e) {
    Tab *t = current();
    const char *id = e->p.id;
    if (!strcmp(id, "newtab")) new_tab(menu_url, false);
    else if (!strcmp(id, "copylink")) clipboard_set(&win, menu_url, strlen(menu_url));
    else if (!strcmp(id, "back")) do_back();
    else if (!strcmp(id, "forward")) do_forward();
    else if (!strcmp(id, "reload")) do_reload();
    else if (!strcmp(id, "source") && t) { char url[URL_MAX]; snprintf(url, sizeof(url), "view-source:%s", t->url); new_tab(url, true); }
    else if (!strcmp(id, "closetab")) { if (!close_tab(menu_index)) exit(0); }
    else if (!strcmp(id, "newtab-blank")) new_tab(START_URL, true);
    else if (!strcmp(id, "bm-delete") && menu_index >= 0 && menu_index < nbook) {
        memmove(&books[menu_index], &books[menu_index + 1], sizeof(Bookmark) * (size_t)(nbook - menu_index - 1));
        nbook--;
        bookmarks_save();
        if (t) layout_tab(t);
    } else if (!strncmp(id, "opt", 3) && menu_node) {
        int pick = atoi(id + 3);
        Node *chosen = pick >= 0 && pick < 12 ? menu_options[pick] : NULL;
        if (chosen && t) {
            uint32_t keep = t->page->doc->dirty;
            for (int i = 0; i < 12; i++) if (menu_options[i] && menu_options[i]->parent) dom_remove_attr(menu_options[i], "selected");
            dom_set_attr(chosen, "selected", "");
            t->page->doc->dirty = keep;
        }
        menu_node = NULL;
    }
}

static void update_hover(Tab *t, int x, int y) {
    Rect cr = content_rect();
    char text[URL_MAX];
    text[0] = 0;
    if (t && t->page && contains(cr, x, y) && x < cr.x + cr.w - SCROLL_W) {
        Node *n = page_hit(t->page, x, y - cr.y + t->scroll, NULL);
        if (n && n->tag == TAG_A) page_link_url(t->page, n, text, sizeof(text));
    }
    if (strcmp(text, status) && (text[0] || starts_with_i(status, "http") || strstr(status, ":/"))) snprintf(status, sizeof(status), "%s", text);
}

static void on_click(const GuiEvent *e, int buttons_changed) {
    Tab *t = current();
    int x = e->p.mouse.x, y = e->p.mouse.y;
    bool left = buttons_changed & PRIZMA_MOUSE_LEFT, right = buttons_changed & PRIZMA_MOUSE_RIGHT, middle = buttons_changed & PRIZMA_MOUSE_MIDDLE;
    Rect cr = content_rect();
    /* Tab strip */
    if (y < TAB_H) {
        for (int i = 0; i < ntabs; i++) {
            if (!contains(tab_rect(i), x, y)) continue;
            if (right) {
                menu_index = i;
                Menu m;
                menu_begin(&m);
                menu_add(&m, "newtab-blank", "Yeni sekme", 0);
                menu_add(&m, "closetab", "Sekmeyi kapat", 0);
                menu_show(&win, &m, x, y);
            } else if (middle || (left && contains(tab_close_rect(i), x, y))) { if (!close_tab(i)) exit(0); }
            else if (left) select_tab(i);
            return;
        }
        if (left && ntabs < MAX_TABS && contains(newtab_rect(), x, y)) { new_tab(START_URL, true); focus_address(); addr.all = false; addr.text[0] = 0; addr.len = addr.caret = 0; }
        return;
    }
    if (!left && !right && !middle) return;
    if (y < TAB_H + TOOL_H) {
        if (!left) return;
        if (contains(back_rect(), x, y)) do_back();
        else if (contains(forward_rect(), x, y)) do_forward();
        else if (contains(reload_rect(), x, y)) do_reload();
        else if (contains(star_rect(), x, y)) { if (t) bookmark_toggle(t); }
        else if (contains(addr_rect(), x, y)) {
            bool was = focus_area == F_ADDR;
            focus_area = F_ADDR;
            if (!was) { addr.all = addr.len > 0; addr.caret = addr.len; }
            else {
                /* A click places the caret. */
                Rect a = addr_rect();
                int rel = x - a.x - 12, best = 0;
                for (int i = 0; i <= addr.len; i = next_char(addr.text, addr.len, i)) {
                    char tmp[URL_MAX];
                    snprintf(tmp, i + 1 < (int)sizeof(tmp) ? i + 1 : (int)sizeof(tmp), "%s", addr.text);
                    if (text_width(BODY, tmp) > rel) break;
                    best = i;
                    if (i == addr.len) break;
                }
                addr.all = false;
                addr.caret = best;
            }
        }
        return;
    }
    if (nbook && y < TAB_H + TOOL_H + BOOK_H) {
        for (int i = 0; i < nbook; i++) {
            if (!contains(book_rect(i), x, y)) continue;
            if (right) { menu_index = i; Menu m; menu_begin(&m); menu_add(&m, "bm-delete", "Yer imini sil", 0); menu_show(&win, &m, x, y); }
            else if (middle) new_tab(books[i].url, false);
            else if (left && t) navigate(t, books[i].url, NULL, NAV_PUSH);
            return;
        }
        return;
    }
    if (find_open && contains(find_bar_rect(), x, y)) {
        if (!left) return;
        if (contains(find_input_rect(), x, y)) focus_area = F_FIND;
        else if (contains(find_prev_rect(), x, y)) find_step(-1);
        else if (contains(find_next_rect(), x, y)) find_step(1);
        else if (contains(find_close_rect(), x, y)) close_find();
        return;
    }
    if (y >= cr.y + cr.h) return;
    if (!t || !t->page) return;
    /* Scrollbar */
    int total = page_height(t->page);
    if (left && x >= cr.x + cr.w - SCROLL_W && total > cr.h) {
        int th = max_i(30, (int)((int64_t)cr.h * cr.h / total));
        int ty = cr.y + (int)((int64_t)t->scroll * (cr.h - th) / max_i(1, total - cr.h));
        if (y >= ty && y < ty + th) { scroll_drag = true; drag_grab = y - ty; }
        else { t->scroll += y < ty ? -(cr.h - 48) : cr.h - 48; clamp_scroll(t); }
        return;
    }
    focus_area = F_PAGE;
    int px = x, py = y - cr.y + t->scroll;
    Rect hot;
    Node *n = page_hit(t->page, px, py, &hot);
    Document *d = t->page->doc;
    if (right) { show_page_menu(x, y, n && n->tag == TAG_A ? n : NULL); return; }
    if (!n) { if (d->focus) d->focus = NULL; return; }
    if (n->tag == TAG_A) {
        d->focus = NULL;
        open_link(n, middle);
        return;
    }
    if (!left) return;
    if (control_is_text(n)) focus_control(n, control_caret_at(n, hot, px, py));
    else { d->focus = NULL; activate_control(t, n, x, y); }
}

/* Returns true when something visible changed. */
static bool on_mouse(const GuiEvent *e) {
    Tab *t = current();
    int changed = e->p.mouse.changed & e->p.mouse.buttons; /* buttons that went down */
    if (e->p.mouse.wheel && t && t->page) {
        t->scroll -= e->p.mouse.wheel * 64;
        clamp_scroll(t);
        return true;
    }
    if (changed) { on_click(e, changed); return true; }
    if (!(e->p.mouse.buttons & PRIZMA_MOUSE_LEFT)) scroll_drag = false;
    if (scroll_drag && t && t->page) {
        Rect cr = content_rect();
        int total = page_height(t->page), th = max_i(30, (int)((int64_t)cr.h * cr.h / max_i(1, total)));
        int span = max_i(1, cr.h - th);
        t->scroll = (int)((int64_t)clamp_i(e->p.mouse.y - cr.y - drag_grab, 0, span) * (total - cr.h) / span);
        clamp_scroll(t);
        return true;
    }
    char before[sizeof(status)];
    snprintf(before, sizeof(before), "%s", status);
    update_hover(t, e->p.mouse.x, e->p.mouse.y);
    return strcmp(before, status) != 0;
}

int main(int argc, char **argv) {
    if (!window_create(&win, "Ufuk", 1000, 660, ICON_BROWSER)) return 1;
    window_action(&win, "reload", "Yenile");
    window_action(&win, "back", "Geri");
    window_action(&win, "forward", "İleri");
    window_action(&win, "new_tab", "Yeni sekme");
    window_action(&win, "find", "Sayfada bul");
    if (!webfont_load()) { printf("ufuk: web.pzf yazı tipi yüklenemedi\n"); window_destroy(&win); return 1; }
    bookmarks_load();
    new_tab(argc > 1 ? argv[1] : START_URL, true);
    draw_all();
    GuiEvent e;
    for (;;) {
        Tab *t = current();
        bool images = t && t->page && page_pending_images(t->page) > 0;
        int rc = window_next(&win, &e, images ? 0 : -1);
        if (rc < 0) break;
        if (rc == 0) {
            /* Nothing to handle: fetch one pending image, then lay out again. */
            if (page_fetch_next_image(t->page)) { page_layout(t->page, vw(), content_rect().h); clamp_scroll(t); draw_all(); }
            continue;
        }
        if (e.p.type == D_CLOSE) break;
        bool redraw = true;
        switch (e.p.type) {
        case D_RESIZE: for (int i = 0; i < ntabs; i++) tabs[i]->laid_w = -1; if (t) layout_tab(t); break;
        case D_KEY: redraw = on_key(&e.p.key); break;
        case D_MOUSE: redraw = on_mouse(&e); break;
        case D_INVOKE:
            if (invoked(&e, "reload")) do_reload();
            else if (invoked(&e, "back")) do_back();
            else if (invoked(&e, "forward")) do_forward();
            else if (invoked(&e, "new_tab")) { new_tab(START_URL, true); focus_address(); addr.all = false; addr.text[0] = 0; addr.len = addr.caret = 0; }
            else if (invoked(&e, "find")) open_find();
            break;
        case D_MENU_PICK: on_pick(&e); break;
        case D_CLIP_DATA: { const char *text; size_t n; if (clipboard_text(&e, &text, &n)) paste_text(text, n); break; }
        case D_FOCUS: case D_BLUR: break;
        default: redraw = false;
        }
        if (redraw) draw_all();
    }
    while (ntabs) free_tab(tabs[--ntabs]);
    window_destroy(&win);
    return 0;
}
