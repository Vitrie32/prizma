#pragma once
#include <gui.h>
enum { WINDOW_LIMIT=16, BAR=52, CAPTION=40 };
typedef struct {
    int pid, shm, icon;
    uint32_t epoch;
    Rect frame, restore;
    bool hidden, maximized, disconnected;
    Canvas image;
    const Color *page;
    char title[96];
    struct { char id[32], label[64]; } actions[MAX_ACTIONS];
    int action_count;
    DisplayPacket queue[32];
    unsigned queued;
} Client;
typedef struct {
    Canvas back, screen;
    Client clients[WINDOW_LIMIT];
    int order[WINDOW_LIMIT], count, active;
    int mx, my, drag, grab_x, grab_y, capture;
    uint32_t buttons;
    bool menu, us;
    char query[64], clock[12], date[16];
    int choice;
    /* context menu: owner is a window slot, or -1 for the desktop's own menus */
    struct { bool open; int owner, target, hover; Rect box; uint32_t count; MenuItem items[MENU_ITEMS]; } ctx;
    /* Alt+Tab switcher: index into switch_order() */
    struct { bool open; int index; } sw;
    /* edge resize in progress (slot or -1) and its outline; snap preview while dragging */
    int resize; Rect resize_rect;
    int snap; /* 0 none, 1 left half, 2 right half, 3 maximize */
    char clip[CLIP_MAX];
    uint32_t clip_len;
} Desktop;
extern Desktop desk;
extern const char *const app_titles[ICON_COUNT], *const app_paths[ICON_COUNT];
Rect bar_box(void);
Rect menu_box(void);
Rect cursor_box(int x, int y);
Rect power_box(int i);
Rect task_box(int slot);
Rect control_box(Rect frame, int index);
int menu_apps(int ids[ICON_COUNT]);
int hovered_control(int x, int y);
void paint(Rect damage);
enum { MENU_ROW = 36, MENU_SEP = 9 };
Rect ctx_item_box(int i);
int switch_order(int out[WINDOW_LIMIT]);
Rect switch_box(void);
Rect snap_rect(int snap);
