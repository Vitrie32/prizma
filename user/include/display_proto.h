#pragma once
#include <gfx.h>
#include <prizma/abi.h>

/* One top-level window per sender PID. Wire layout is little-endian x86_64. */
enum DisplayType {
    D_CREATE = 0x50330001, D_TITLE, D_DAMAGE, D_DESTROY, D_ACTION, D_LAYOUT_SET,
    D_OPEN_FILE, D_READY, D_REJECT, D_ACK, D_RESIZE, D_CLOSE, D_FOCUS, D_BLUR,
    D_KEY, D_MOUSE, D_INVOKE, D_LAYOUT
};
enum AppIcon { ICON_TERMINAL, ICON_FILES, ICON_EDITOR, ICON_MONITOR, ICON_SETTINGS, ICON_COUNT };
enum { TILE = 32, MAX_WIDTH = 4096, MAX_HEIGHT = 2160, MAX_ACTIONS = 16 };
typedef struct {
    uint32_t type;
    union {
        struct { int32_t shm, w, h, icon; char title[96]; } create;
        char title[96];
        struct { uint32_t epoch, ticket; int32_t shm; Rect rect; } damage;
        struct { uint32_t epoch; int32_t w, h, maximized, us; } size;
        struct { char id[32], label[64]; } action;
        char id[32], path[PRIZMA_PATH_MAX];
        struct prizma_input_event key;
        struct { int32_t x, y, wheel; uint32_t buttons, changed; } mouse;
        uint32_t value;
    };
} DisplayPacket;

size_t display_size(uint32_t type);
bool display_decode(const struct prizma_msg *raw, DisplayPacket *out);
int display_send(int pid, const DisplayPacket *packet);
