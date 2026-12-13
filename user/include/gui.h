#pragma once
#include <display_proto.h>
#include <prizma.h>

typedef struct {
    Canvas surface; /* the pixels the desktop shows: shared memory, one copy. While the desktop has the
                     * buffer released (an idle window) w and h stay valid but pixels is NULL: reach the
                     * pixels through window_buffer, which brings the buffer back */
    int server, shm;
    Rect dirty;     /* changed since the last D_DAMAGE; empty when w is 0 */
    uint32_t epoch, ticket;
    bool pending, us, focused, suspended;
} Window;
typedef struct {
    DisplayPacket p;
    struct prizma_msg raw; /* Non-display senders for private app IPC. */
} GuiEvent;
bool window_create(Window *w, const char *title, int width, int height, enum AppIcon icon);
Canvas window_buffer(Window *w);
void window_present(Window *w, Rect damage);
void window_destroy(Window *w);
int window_next(Window *w, GuiEvent *event, int timeout);
void window_send(Window *w, const DisplayPacket *p);
void window_action(Window *w, const char *id, const char *label);
bool invoked(const GuiEvent *e, const char *id);
bool clicked(const GuiEvent *e, Rect box);
bool keydown(const GuiEvent *e, int code);
void label(Canvas c, Rect box, Font f, Color color, const char *s);
void button(Canvas c, Rect r, const char *s, bool primary);
void list_row(Canvas c, Rect r, bool selected);
void text_input(Canvas c, Rect r, const char *value, const char *hint);
typedef struct { int first, count, visible; } Scroll;
void scroll_by(Scroll *s, int delta);
void scrollbar(Canvas c, Rect r, Scroll s);
void app_icon(Canvas c, int x, int y, enum AppIcon icon);

/* Context menus, drawn by the desktop. Build with menu_add, show with menu_show at a
 * window-relative point; the choice arrives later as an event for which picked() is true. */
typedef struct { DisplayPacket p; } Menu;
void menu_begin(Menu *m);
void menu_add(Menu *m, const char *id, const char *label, uint32_t flags);
void menu_show(Window *w, Menu *m, int x, int y);
bool picked(const GuiEvent *e, const char *id);
bool right_clicked(const GuiEvent *e, Rect box);

/* Clipboard: text up to CLIP_MAX bytes, kept by the desktop. clipboard_get asks for it; the
 * text arrives as a D_CLIP_DATA event (see clipboard_text). */
void clipboard_set(Window *w, const char *text, size_t len);
void clipboard_get(Window *w);
bool clipboard_text(const GuiEvent *e, const char **text, size_t *len);
