#include <gui.h>

void label(Canvas c, Rect r, Font f, Color color, const char *s) {
    text(clipped(c,r),r.x,r.y+r.h/2+(f == HEADING ? 7 : 5),f,color,s);
}
void button(Canvas c, Rect r, const char *s, bool primary) {
    rounded(c,r,5,primary ? ACCENT : WHITE,primary ? ACCENT : STROKE);
    text(clipped(c,r),r.x+(r.w-text_width(TITLE,s))/2,r.y+r.h/2+5,TITLE,primary ? WHITE : INK,s);
}
void list_row(Canvas c, Rect r, bool selected) {
    if (selected) {
        rounded(c,r,5,SELECTED,SELECTED);
        rounded(c,BOX(r.x,r.y+8,3,r.h-16),1,ACCENT,ACCENT);
    }
}
void text_input(Canvas c, Rect r, const char *value, const char *hint) {
    rounded(c,r,5,SURFACE,STROKE);
    fill(c,BOX(r.x+3,r.y+r.h-2,r.w-6,2),ACCENT);
    label(c,BOX(r.x+12,r.y,r.w-24,r.h),BODY,*value ? INK : MUTED,*value ? value : hint);
}
void scroll_by(Scroll *s, int delta) {
    s->first = clamp_i(s->first+clamp_i(delta,-1000000,1000000),0,s->count-s->visible);
}
void scrollbar(Canvas c, Rect r, Scroll s) {
    if (s.count <= s.visible || s.visible <= 0) return;
    int h = max_i(18,(int64_t)r.h*s.visible/s.count);
    int y = (int64_t)s.first*(r.h-h)/(s.count-s.visible);
    rounded(c,BOX(r.x,r.y+y,r.w,h),2,0x999999,0x999999);
}
void app_icon(Canvas c, int x, int y, enum AppIcon icon) {
    static const Color colors[] = {0x303030,0xa16a00,ACCENT,0x107c10,0x616161,0x0e7a8a};
    Color bg = colors[icon];
    rounded(c,BOX(x,y,22,22),5,bg,bg);
    switch (icon) {
    case ICON_FILES:
        fill(c,BOX(x+4,y+6,6,3),WHITE); fill(c,BOX(x+4,y+8,14,9),WHITE); break;
    case ICON_TERMINAL:
        line(c,x+5,y+7,x+9,y+11,WHITE); line(c,x+9,y+11,x+5,y+15,WHITE);
        fill(c,BOX(x+11,y+15,6,1),WHITE); break;
    case ICON_MONITOR:
        for (int i=0;i<3;i++) fill(c,BOX(x+5+i*5,y+12-i*3,3,5+i*3),WHITE);
        break;
    case ICON_EDITOR:
        fill(c,BOX(x+6,y+4,10,14),WHITE);
        for (int i=0;i<3;i++) fill(c,BOX(x+8,y+7+i*3,6,1),bg);
        break;
    case ICON_SETTINGS:
        for (int i=0;i<2;i++) {
            fill(c,BOX(x+4,y+7+i*7,14,1),WHITE);
            fill(c,BOX(x+7+i*5,y+5+i*7,3,5),WHITE);
        }
        break;
    case ICON_BROWSER:
        /* A half sun on a horizon line. */
        rounded(c,BOX(x+6,y+6,10,10),5,WHITE,WHITE);
        fill(c,BOX(x+5,y+12,12,6),bg);
        fill(c,BOX(x+3,y+12,16,2),WHITE);
        fill(c,BOX(x+7,y+16,8,1),WHITE);
        break;
    default: break;
    }
}
