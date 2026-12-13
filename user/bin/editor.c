/* Metin düzenleyici: a plain UTF-8 text editor.
 * The document is one byte buffer; the cursor is a byte offset that always sits on a character
 * boundary. Lines are not wrapped; the view scrolls to keep the cursor visible.
 * Ctrl+S saves. Closing the window saves unsaved changes (the desktop gives a closing app only
 * a moment, so there is no time to ask). System files open read-only. */
#include <gui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { TOP = 56, BOTTOM = 32, LINE = 24, LEFT = 20, MAX_DOC = 4 * 1024 * 1024 };
#define KEY_S 0x1F
#define KEY_A 0x1E
#define KEY_C 0x2E
#define KEY_X 0x2D
#define KEY_V 0x2F
#define SELECTION 0xcce4f7

static Window win;
static char path[PRIZMA_PATH_MAX];
static char *doc;
static size_t len, cap, cur, anchor; /* the selection runs between anchor and cur */
static int first_line, first_col_px;
static bool modified, readonly;
static char status[128];

static bool reserve(size_t need) {
    if (need <= cap) return true;
    if (need > MAX_DOC) return false;
    size_t next = cap ? cap : 4096;
    while (next < need) next *= 2;
    char *p = realloc(doc, next);
    if (!p) return false;
    doc = p;
    cap = next;
    return true;
}

static size_t line_start(size_t pos) { while (pos && doc[pos - 1] != '\n') pos--; return pos; }
static size_t line_end(size_t pos) { while (pos < len && doc[pos] != '\n') pos++; return pos; }
static size_t next_char(size_t pos) { if (pos < len) pos++; while (pos < len && (doc[pos] & 0xC0) == 0x80) pos++; return pos; }
static size_t prev_char(size_t pos) { if (pos) pos--; while (pos && (doc[pos] & 0xC0) == 0x80) pos--; return pos; }

static int line_of(size_t pos) {
    int n = 0;
    for (size_t i = 0; i < pos; i++) n += doc[i] == '\n';
    return n;
}

static size_t start_of_line(int line) {
    size_t pos = 0;
    while (line > 0 && pos < len) { if (doc[pos++] == '\n') line--; }
    return pos;
}

/* Pixel width of doc[from, to) in the editor font. */
static int width_of(size_t from, size_t to) {
    int w = 0;
    const char *p = doc + from;
    while (p < doc + to) {
        const char *start = p;
        uint32_t cp = utf8_next(&p);
        char s[5] = { 0 };
        memcpy(s, start, (size_t)(p - start));
        w += cp == '\t' ? 4 * text_width(MONO, " ") : text_width(MONO, s);
    }
    return w;
}

/* The character boundary on line `line` closest to pixel x. */
static size_t pos_at(int line, int x) {
    size_t pos = start_of_line(line), end = line_end(pos);
    int w = 0;
    while (pos < end) {
        size_t next = next_char(pos);
        int cw = width_of(pos, next);
        if (w + cw / 2 >= x) break;
        w += cw;
        pos = next;
    }
    return pos;
}

static void set_title(void) {
    DisplayPacket t = { .type = D_TITLE };
    const char *base = path;
    for (const char *p = path; *p; p++) if (*p == '/') base = p + 1;
    snprintf(t.title, sizeof(t.title), "%s%s · Metin düzenleyici", modified ? "• " : "", base);
    window_send(&win, &t);
}

static void load(void) {
    struct prizma_stat st;
    if (stat(path, &st) < 0) { snprintf(status, sizeof(status), "Yeni dosya"); return; }
    if (st.type != PRIZMA_TYPE_FILE || st.size > MAX_DOC) {
        snprintf(status, sizeof(status), "Bu dosya açılamıyor");
        readonly = true;
        return;
    }
    int fd = open(path);
    if (fd < 0 || !reserve(st.size + 1)) { snprintf(status, sizeof(status), "Dosya açılamadı: %s", strerror_tr(fd)); readonly = true; return; }
    int64_t n;
    while (len < st.size && (n = read(fd, doc + len, st.size - len)) > 0) len += (size_t)n;
    close(fd);
    for (size_t i = 0; i < len; i++) {
        unsigned ch = (unsigned char)doc[i];
        if (ch < 32 && ch != '\n' && ch != '\r' && ch != '\t') {
            snprintf(status, sizeof(status), "Bu dosya düz metin değil; salt okunur açıldı");
            readonly = true;
            break;
        }
    }
    int probe = open_flags(path, PRIZMA_O_WRITE);
    if (probe < 0) { readonly = true; if (!status[0]) snprintf(status, sizeof(status), "Salt okunur: %s", strerror_tr(probe)); }
    else close(probe);
}

static bool save(void) {
    if (readonly) return false;
    int fd = open_flags(path, PRIZMA_O_WRITE | PRIZMA_O_CREATE | PRIZMA_O_TRUNC);
    if (fd < 0) { snprintf(status, sizeof(status), "Kaydedilemedi: %s", strerror_tr(fd)); return false; }
    int64_t w = len ? write(fd, doc, len) : 0;
    close(fd);
    if (w != (int64_t)len) { snprintf(status, sizeof(status), "Kaydedilemedi: %s", strerror_tr(w < 0 ? w : -PRIZMA_ENOSPC)); return false; }
    modified = false;
    snprintf(status, sizeof(status), "Kaydedildi");
    set_title();
    return true;
}

static bool has_selection(void) { return anchor != cur; }
static size_t sel_start(void) { return anchor < cur ? anchor : cur; }
static size_t sel_end(void) { return anchor < cur ? cur : anchor; }
static void erase(size_t from, size_t to);

static void insert(const char *s, size_t n) {
    if (readonly) return;
    if (has_selection()) erase(sel_start(), sel_end());
    if (!reserve(len + n + 1)) return;
    memmove(doc + cur + n, doc + cur, len - cur);
    memcpy(doc + cur, s, n);
    len += n;
    cur += n;
    anchor = cur;
    if (!modified) { modified = true; set_title(); }
    status[0] = 0;
}

static void erase(size_t from, size_t to) {
    if (readonly || from >= to) return;
    memmove(doc + from, doc + to, len - to);
    len -= to - from;
    cur = anchor = from;
    if (!modified) { modified = true; set_title(); }
    status[0] = 0;
}

static int visible_lines(void) { return max_i(1, (win.surface.h - TOP - BOTTOM - 8) / LINE); }

static void keep_cursor_visible(void) {
    int line = line_of(cur), vis = visible_lines();
    if (line < first_line) first_line = line;
    if (line >= first_line + vis) first_line = line - vis + 1;
    int x = width_of(line_start(cur), cur), room = win.surface.w - LEFT * 2 - 12;
    if (x < first_col_px) first_col_px = max_i(0, x - room / 3);
    if (x > first_col_px + room) first_col_px = x - room + room / 3;
}

static Rect save_button(void) { return BOX(win.surface.w - 116, 10, 100, 36); }

static void draw(void) {
    Canvas c = window_buffer(&win);
    fill(c, c.clip, WHITE);
    fill(c, BOX(0, 0, c.w, TOP - 1), SURFACE);
    fill(c, BOX(0, TOP - 1, c.w, 1), STROKE);
    label(c, BOX(LEFT, 0, c.w - 160, TOP - 1), TITLE, INK, path);
    if (!readonly) button(c, save_button(), "Kaydet", modified);

    Canvas body = clipped(c, BOX(0, TOP, c.w - 8, c.h - TOP - BOTTOM));
    int vis = visible_lines(), cur_line = line_of(cur);
    size_t pos = start_of_line(first_line);
    for (int row = 0; row < vis && pos <= len; row++) {
        int line = first_line + row, y = TOP + 6 + row * LINE, x = LEFT - first_col_px;
        size_t end = line_end(pos);
        if (line == cur_line && !readonly && !has_selection()) fill(body, BOX(0, y, c.w, LINE), 0xf3f7fb);
        if (has_selection() && sel_start() <= end && sel_end() >= pos) {
            size_t a = sel_start() > pos ? sel_start() : pos, b = sel_end() < end ? sel_end() : end;
            int sx = LEFT - first_col_px + width_of(pos, a), sw = width_of(a, b);
            if (sel_end() > end) sw += text_width(MONO, " "); /* the line break is part of the selection */
            fill(body, BOX(sx, y + 2, sw, LINE - 4), SELECTION);
        }
        const char *p = doc + pos;
        while (p < doc + end) {
            uint32_t cp = utf8_next(&p);
            if (cp == '\r') continue;
            if (cp == '\t') { x += 4 * text_width(MONO, " "); continue; }
            x += glyph(body, x, y + 17, MONO, INK, cp);
        }
        if (line == cur_line && !readonly) {
            int cx = LEFT - first_col_px + width_of(pos, cur);
            fill(body, BOX(cx, y + 3, 2, LINE - 6), ACCENT);
        }
        if (end >= len) break;
        pos = end + 1;
    }
    int lines = line_of(len) + 1;
    Scroll s = { first_line, lines, vis };
    scrollbar(c, BOX(c.w - 7, TOP + 4, 4, c.h - TOP - BOTTOM - 8), s);

    fill(c, BOX(0, c.h - BOTTOM, c.w, 1), STROKE);
    char info[160];
    if (readonly) snprintf(info, sizeof(info), "%s", status[0] ? status : "Salt okunur");
    else snprintf(info, sizeof(info), "Satır %d, Sütun %d%s%s", cur_line + 1,
                  (int)(cur - line_start(cur)) + 1, status[0] ? "  ·  " : "", status);
    label(c, BOX(LEFT, c.h - BOTTOM, c.w - 2 * LEFT, BOTTOM), SMALL, MUTED, info);
    window_present(&win, c.clip);
}

static void copy_selection(bool cut) {
    if (!has_selection()) return;
    clipboard_set(&win, doc + sel_start(), sel_end() - sel_start());
    if (cut) erase(sel_start(), sel_end());
}

static void key(const struct prizma_input_event *k) {
    if (!k->pressed) return;
    bool ctrl = k->modifiers & PRIZMA_MOD_CTRL, shift = k->modifiers & PRIZMA_MOD_SHIFT;
    bool moving = k->keycode == PRIZMA_KEY_LEFT || k->keycode == PRIZMA_KEY_RIGHT || k->keycode == PRIZMA_KEY_UP ||
                  k->keycode == PRIZMA_KEY_DOWN || k->keycode == PRIZMA_KEY_HOME || k->keycode == PRIZMA_KEY_END;
    if (ctrl && k->keycode == KEY_A) { anchor = 0; cur = len; keep_cursor_visible(); return; }
    if (ctrl && k->keycode == KEY_C) { copy_selection(false); return; }
    if (ctrl && k->keycode == KEY_X) { copy_selection(true); keep_cursor_visible(); return; }
    if (ctrl && k->keycode == KEY_V) { if (!readonly) clipboard_get(&win); return; }
    if (has_selection() && (k->keycode == PRIZMA_KEY_BACKSPACE || k->keycode == PRIZMA_KEY_DELETE)) {
        erase(sel_start(), sel_end());
        keep_cursor_visible();
        return;
    }
    switch (k->keycode) {
    case PRIZMA_KEY_LEFT: cur = prev_char(cur); break;
    case PRIZMA_KEY_RIGHT: cur = next_char(cur); break;
    case PRIZMA_KEY_HOME: cur = ctrl ? 0 : line_start(cur); break;
    case PRIZMA_KEY_END: cur = ctrl ? len : line_end(cur); break;
    case PRIZMA_KEY_UP: case PRIZMA_KEY_DOWN: {
        int line = line_of(cur) + (k->keycode == PRIZMA_KEY_UP ? -1 : 1);
        if (line < 0 || line > line_of(len)) break;
        cur = pos_at(line, width_of(line_start(cur), cur));
        break;
    }
    case PRIZMA_KEY_BACKSPACE: erase(prev_char(cur), cur); break;
    case PRIZMA_KEY_DELETE: erase(cur, next_char(cur)); break;
    case PRIZMA_KEY_ENTER: insert("\n", 1); break;
    case PRIZMA_KEY_TAB: insert("    ", 4); break;
    default:
        if (ctrl && k->keycode == KEY_S) { save(); break; }
        if (!ctrl && (unsigned char)k->text[0] >= 32) insert(k->text, strlen(k->text));
        else return;
    }
    if (moving && !shift) anchor = cur;
    keep_cursor_visible();
}

int main(int argc, char **argv) {
    if (argc > 1) snprintf(path, sizeof(path), "%s", argv[1]);
    else {
        /* A new, not yet existing file in the home folder. */
        struct prizma_stat st;
        for (int i = 1; i < 1000; i++) {
            snprintf(path, sizeof(path), i == 1 ? "/home/Yeni metin.txt" : "/home/Yeni metin %d.txt", i);
            if (stat(path, &st) < 0) break;
        }
    }
    if (!reserve(1)) return 1;
    load();
    if (!window_create(&win, "Metin düzenleyici", 700, 420, ICON_EDITOR)) return 1;
    set_title();
    window_action(&win, "save", "Kaydet");
    window_action(&win, "top", "Başa git");
    draw();
    GuiEvent e;
    while (window_next(&win, &e, -1) > 0) {
        if (e.p.type == D_CLOSE) {
            if (modified) save();
            break;
        }
        if (e.p.type == D_RESIZE) keep_cursor_visible();
        else if (e.p.type == D_KEY) key(&e.p.key);
        else if (invoked(&e, "save") || (!readonly && clicked(&e, save_button()))) save();
        else if (invoked(&e, "top")) { cur = 0; keep_cursor_visible(); }
        else if (e.p.type == D_MOUSE && e.p.mouse.wheel) {
            first_line = clamp_i(first_line - 3 * e.p.mouse.wheel, 0, max_i(0, line_of(len)));
        } else if (right_clicked(&e, BOX(0, TOP, win.surface.w, win.surface.h - TOP - BOTTOM))) {
            Menu m;
            menu_begin(&m);
            uint32_t no_sel = has_selection() ? 0 : MENU_DISABLED, ro = readonly ? MENU_DISABLED : 0;
            menu_add(&m, "cut", "Kes", no_sel | ro);
            menu_add(&m, "copy", "Kopyala", no_sel);
            menu_add(&m, "paste", "Yapıştır", ro);
            menu_add(&m, "all", "Tümünü seç", MENU_SEPARATOR);
            menu_add(&m, "save", "Kaydet", MENU_SEPARATOR | ro);
            menu_show(&win, &m, e.p.mouse.x, e.p.mouse.y);
            continue;
        } else if (picked(&e, "cut")) copy_selection(true);
        else if (picked(&e, "copy")) { copy_selection(false); continue; }
        else if (picked(&e, "paste")) { if (!readonly) clipboard_get(&win); continue; }
        else if (picked(&e, "all")) { anchor = 0; cur = len; }
        else if (picked(&e, "save")) save();
        else if (e.p.type == D_CLIP_DATA) {
            const char *text;
            size_t n;
            if (clipboard_text(&e, &text, &n) && n && !readonly) insert(text, n);
            keep_cursor_visible();
        } else if (e.p.type == D_MOUSE && (e.p.mouse.buttons & 1) &&
                   contains(BOX(0, TOP - LINE, win.surface.w, win.surface.h - TOP - BOTTOM + 2 * LINE), e.p.mouse.x, e.p.mouse.y)) {
            int line = clamp_i(first_line + (e.p.mouse.y - TOP - 6) / LINE, 0, line_of(len));
            cur = pos_at(line, e.p.mouse.x - LEFT + first_col_px);
            /* A fresh press starts a new selection; moving with the button held extends it. */
            if (e.p.mouse.changed & 1) anchor = cur;
            keep_cursor_visible();
        } else continue;
        draw();
    }
    window_destroy(&win);
    return 0;
}
