#include <prizma/drivers.h>
#include <prizma/boot.h>
#include <prizma/font.h>
#include <prizma/lib.h>

/* Text console drawn on the Limine framebuffer. Understands a small ANSI subset:
 * ESC[<n>;...m (SGR colors 0, 30-37, 40-47, 90-97, 100-107), ESC[2J (clear), ESC[H (home). */

static const uint32_t palette[16] = {
    0x0c0c0c, 0xc50f1f, 0x13a10e, 0xc19c00, 0x0037da, 0x881798, 0x3a96dd, 0xcccccc,
    0x767676, 0xe74856, 0x16c60c, 0xf9f1a5, 0x3b78ff, 0xb4009e, 0x61d6d6, 0xf2f2f2,
};
#define DEFAULT_FG 15
#define DEFAULT_BG 0

static struct {
    uint8_t *fb;
    uint64_t pitch, width, height;
    uint16_t bpp;
    uint32_t cols, rows, cx, cy;
    uint32_t fg, bg;
    int esc_state;         /* 0 none, 1 got ESC, 2 in CSI */
    int esc_params[8];
    int esc_count;
    uint32_t utf8_cp;      /* code point being decoded */
    int utf8_left;         /* continuation bytes still expected */
    bool ready;
} con;

static inline void put_pixel(uint64_t x, uint64_t y, uint32_t rgb) {
    *(volatile uint32_t *)(con.fb + y * con.pitch + x * 4) = rgb;
}

const uint8_t *font_glyph(uint32_t cp) {
    size_t lo = 0, hi = FONT_GLYPHS;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (font_codepoints[mid] == cp) return font_glyphs[mid];
        if (font_codepoints[mid] < cp) lo = mid + 1; else hi = mid;
    }
    return cp == '?' ? font_glyphs[0] : font_glyph('?');
}

static void draw_glyph(uint32_t col, uint32_t row, uint32_t cp) {
    uint64_t x0 = (uint64_t)col * FONT_WIDTH, y0 = (uint64_t)row * FONT_HEIGHT;
    const uint8_t *g = font_glyph(cp);
    for (int y = 0; y < FONT_HEIGHT; y++) {
        uint32_t *line = (uint32_t *)(con.fb + (y0 + y) * con.pitch) + x0;
        for (int x = 0; x < FONT_WIDTH; x++)
            line[x] = (g[y] & (0x80 >> x)) ? con.fg : con.bg;
    }
}

static void fill_rows(uint32_t from_row, uint32_t to_row) {
    for (uint64_t y = (uint64_t)from_row * FONT_HEIGHT; y < (uint64_t)to_row * FONT_HEIGHT && y < con.height; y++) {
        uint32_t *line = (uint32_t *)(con.fb + y * con.pitch);
        for (uint64_t x = 0; x < con.width; x++) line[x] = con.bg;
    }
}

static void scroll(void) {
    uint64_t row_bytes = con.pitch * FONT_HEIGHT;
    memmove(con.fb, con.fb + row_bytes, row_bytes * (con.rows - 1));
    fill_rows(con.rows - 1, con.rows);
    con.cy = con.rows - 1;
}

void console_init(void) {
    struct limine_framebuffer *fb = boot_framebuffer();
    if (!fb || fb->bpp != 32) return;
    con.fb = fb->address;
    con.pitch = fb->pitch;
    con.width = fb->width;
    con.height = fb->height;
    con.cols = fb->width / FONT_WIDTH;
    con.rows = fb->height / FONT_HEIGHT;
    con.fg = palette[DEFAULT_FG];
    con.bg = palette[DEFAULT_BG];
    con.ready = true;
    console_clear();
}

static bool enabled = true;

bool console_ready(void) { return con.ready && enabled; }

void console_set_enabled(bool on) {
    enabled = on;
    if (on) console_clear();
}

void console_get_size(uint32_t *cols, uint32_t *rows) {
    *cols = con.cols;
    *rows = con.rows;
}

void console_clear(void) {
    if (!console_ready()) return;
    fill_rows(0, con.rows + 1);
    con.cx = con.cy = 0;
}

static void apply_sgr(int p) {
    if (p == 0) { con.fg = palette[DEFAULT_FG]; con.bg = palette[DEFAULT_BG]; }
    else if (p >= 30 && p <= 37) con.fg = palette[p - 30];
    else if (p >= 90 && p <= 97) con.fg = palette[p - 90 + 8];
    else if (p >= 40 && p <= 47) con.bg = palette[p - 40];
    else if (p >= 100 && p <= 107) con.bg = palette[p - 100 + 8];
    else if (p == 39) con.fg = palette[DEFAULT_FG];
    else if (p == 49) con.bg = palette[DEFAULT_BG];
}

static void draw_cursor(bool on) {
    if (con.cx >= con.cols) return;
    uint64_t x0 = (uint64_t)con.cx * FONT_WIDTH, y0 = (uint64_t)con.cy * FONT_HEIGHT;
    for (int y = FONT_HEIGHT - 2; y < FONT_HEIGHT; y++)
        for (int x = 0; x < FONT_WIDTH; x++)
            put_pixel(x0 + x, y0 + y, on ? con.fg : con.bg);
}

void console_putc(char c) {
    if (!console_ready()) return;

    if (con.esc_state == 1) {
        if (c == '[') { con.esc_state = 2; con.esc_count = 0; memset(con.esc_params, 0, sizeof(con.esc_params)); }
        else con.esc_state = 0;
        return;
    }
    if (con.esc_state == 2) {
        if (c >= '0' && c <= '9') {
            if (con.esc_count == 0) con.esc_count = 1;
            con.esc_params[con.esc_count - 1] = con.esc_params[con.esc_count - 1] * 10 + (c - '0');
            return;
        }
        if (c == ';') { if (con.esc_count == 0) con.esc_count = 1; if (con.esc_count < 8) con.esc_count++; return; }
        con.esc_state = 0;
        draw_cursor(false);
        if (c == 'm') {
            if (con.esc_count == 0) apply_sgr(0);
            for (int i = 0; i < con.esc_count; i++) apply_sgr(con.esc_params[i]);
        } else if (c == 'J' && con.esc_params[0] == 2) {
            console_clear();
        } else if (c == 'H') {
            con.cx = con.cy = 0;
        }
        draw_cursor(true);
        return;
    }

    /* UTF-8: collect multi-byte sequences into one code point, one cell wide. */
    uint8_t b = (uint8_t)c;
    uint32_t cp = b;
    if (con.utf8_left) {
        if ((b & 0xC0) == 0x80) {
            con.utf8_cp = (con.utf8_cp << 6) | (b & 0x3F);
            if (--con.utf8_left) return;
            cp = con.utf8_cp;
        } else {
            con.utf8_left = 0; /* malformed: drop the partial sequence, handle this byte normally */
        }
    }
    if (cp == b && b >= 0x80) {
        if ((b & 0xE0) == 0xC0) { con.utf8_cp = b & 0x1F; con.utf8_left = 1; return; }
        if ((b & 0xF0) == 0xE0) { con.utf8_cp = b & 0x0F; con.utf8_left = 2; return; }
        if ((b & 0xF8) == 0xF0) { con.utf8_cp = b & 0x07; con.utf8_left = 3; return; }
        cp = '?';
    }

    draw_cursor(false);
    switch (cp) {
    case '\x1b': con.esc_state = 1; break;
    case '\n': con.cx = 0; con.cy++; break;
    case '\r': con.cx = 0; break;
    case '\t': con.cx = (con.cx + 4) & ~3u; break;
    case '\b':
        if (con.cx > 0) con.cx--;
        else if (con.cy > 0) { con.cy--; con.cx = con.cols - 1; }
        break;
    default:
        if (con.cx >= con.cols) { con.cx = 0; con.cy++; }
        if (con.cy >= con.rows) scroll();
        draw_glyph(con.cx, con.cy, cp);
        con.cx++;
        break;
    }
    if (con.cx > con.cols) { con.cx = 0; con.cy++; }
    if (con.cy >= con.rows) scroll();
    draw_cursor(true);
}
