#pragma once
#include <display_proto.h>
#include <prizma.h>

enum { MAX_TILES = ((MAX_WIDTH+31)/32)*((MAX_HEIGHT+31)/32) };
typedef struct {
    Canvas surface;
    int server, shm;
    size_t capacity;
    Canvas previous;
    Color *page;
    uint8_t dirty[MAX_TILES];
    uint8_t valid[MAX_TILES];
    int cursor, tiles;
    uint32_t epoch, ticket;
    bool pending, us, focused;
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
