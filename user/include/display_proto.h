#pragma once
#include <gfx.h>
#include <prizma/abi.h>

/* One top-level window per sender PID. Wire layout is little-endian x86_64.
 * The desktop creates the pixel buffer of each window (D_READY and D_RESIZE carry its shared memory ID,
 * and the epoch names it), so it always knows how large the object is. The client maps it, draws into
 * it and announces changed rectangles with D_DAMAGE. */
enum DisplayType {
    D_CREATE = 0x50330001, D_TITLE, D_DAMAGE, D_DESTROY, D_ACTION, D_LAYOUT_SET,
    D_OPEN_FILE, D_READY, D_REJECT, D_ACK, D_RESIZE, D_CLOSE, D_FOCUS, D_BLUR,
    D_KEY, D_MOUSE, D_INVOKE, D_LAYOUT,
    /* v0.5 */
    D_MENU,       /* client -> server: show a context menu (window coordinates) */
    D_MENU_PICK,  /* server -> client: the chosen item's id */
    D_CLIP_SET,   /* client -> server: put text on the clipboard */
    D_CLIP_GET,   /* client -> server: ask for the clipboard; answered with D_CLIP_DATA */
    D_CLIP_DATA,  /* server -> client: clipboard text */
    D_DISPLAY_SET,/* client -> server: switch the screen to display.w x display.h (0 x 0 only asks) */
    D_DISPLAY,    /* server -> client: the current screen size; display.ok is 0 if a switch failed */
    /* A window that stays unchanged is compressed by the desktop and its pixel buffer is freed. The
     * client drops its mapping on D_SUSPEND and asks for a buffer again (D_RESUME) before it next draws. */
    D_SUSPEND,    /* server -> client: the buffer of this epoch (value) is about to be released */
    D_RELEASE,    /* client -> server: epoch (value) answered D_SUSPEND; the buffer is unmapped and untouched */
    D_RESUME,     /* client -> server: epoch (value) needs its buffer back */
    D_BUFFER      /* server -> client: the buffer for the current epoch; size has the same fields as D_RESIZE */
};
enum { MENU_ITEMS = 12, CLIP_MAX = 3800 };
enum { MENU_SEPARATOR = 1, MENU_DISABLED = 2 }; /* item flags; a separator is drawn above the item */
typedef struct { char id[24], label[40]; uint32_t flags; } MenuItem;
enum AppIcon { ICON_TERMINAL, ICON_FILES, ICON_EDITOR, ICON_MONITOR, ICON_SETTINGS, ICON_BROWSER, ICON_COUNT };
enum { MAX_WIDTH = 4096, MAX_HEIGHT = 2160, MAX_ACTIONS = 16 };
typedef struct {
    uint32_t type;
    union {
        struct { int32_t w, h, icon; char title[96]; } create;
        char title[96];
        struct { uint32_t epoch, ticket; Rect rect; } damage;
        struct { uint32_t epoch; int32_t w, h, maximized, us, shm; } size;
        struct { char id[32], label[64]; } action;
        char id[32], path[PRIZMA_PATH_MAX];
        struct prizma_input_event key;
        struct { int32_t x, y, wheel; uint32_t buttons, changed; } mouse;
        uint32_t value;
        struct { int32_t x, y; uint32_t count; MenuItem items[MENU_ITEMS]; } menu;
        struct { uint32_t len; char data[CLIP_MAX]; } clip;
        struct { int32_t w, h; uint32_t ok; } display;
    };
} DisplayPacket;

size_t display_size(uint32_t type);
bool display_decode(const struct prizma_msg *raw, DisplayPacket *out);
int display_send(int pid, const DisplayPacket *packet);
