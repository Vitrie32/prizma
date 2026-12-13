#include <brand.h>
#include <gui.h>
#include <stdio.h>
#include <string.h>

/* Ayarlar: keyboard layout, screen resolution, about. The desktop applies and remembers both
 * settings (Ev:/.ayarlar); this window only asks for them. */

static Window win;
static const struct { int w, h; } modes[] = {
    { 1024, 768 }, { 1280, 720 }, { 1280, 800 }, { 1360, 768 },
    { 1600, 900 }, { 1920, 1080 }, { 1920, 1200 }, { 2560, 1440 },
};
enum { MODES = sizeof(modes) / sizeof(modes[0]), COLS = 4, SCREEN_Y = 166 };
static int screen_w, screen_h;
static char screen_note[96];

static Rect layout_button(int us) {
    return BOX(win.surface.w-232+us*106,80,us?82:100,36);
}
static Rect mode_button(int i) {
    int width=(win.surface.w-44-16-(COLS-1)*8)/COLS;
    return BOX(30+(i%COLS)*(width+8),SCREEN_Y+46+(i/COLS)*44,width,36);
}
static void draw(void) {
    Canvas c=window_buffer(&win);
    fill(c,c.clip,WHITE);
    text(c,23,40,HEADING,INK,"Klavye ve dil");
    rounded(c,BOX(22,60,c.w-44,76),6,SURFACE,STROKE);
    text(c,38,91,TITLE,INK,"Klavye düzeni");
    label(c,BOX(38,96,c.w-284,26),SMALL,MUTED,"Fiziksel tuş yerleşimi");
    button(c,layout_button(0),"Türkçe Q",!win.us);
    button(c,layout_button(1),"US",win.us);

    text(c,23,SCREEN_Y+2,HEADING,INK,"Ekran");
    rounded(c,BOX(22,SCREEN_Y+16,c.w-44,150),6,SURFACE,STROKE);
    char now[64];
    snprintf(now,sizeof(now),screen_w?"Çözünürlük: %d × %d":"Çözünürlük",screen_w,screen_h);
    text(c,38,SCREEN_Y+38,TITLE,INK,now);
    for (int i=0;i<MODES;i++) {
        char name[24];
        snprintf(name,sizeof(name),"%d × %d",modes[i].w,modes[i].h);
        button(c,mode_button(i),name,modes[i].w==screen_w && modes[i].h==screen_h);
    }
    if (screen_note[0]) label(c,BOX(38,SCREEN_Y+138,c.w-76,24),SMALL,MUTED,screen_note);

    int about=SCREEN_Y+196;
    text(c,23,about,HEADING,INK,"Hakkında");
    struct prizma_sysinfo info;
    if (!sysinfo(&info)) {
        char ram[64],up[64];
        snprintf(ram,sizeof(ram),"%lu MB / %lu MB",(info.mem_total-info.mem_free)>>20,info.mem_total>>20);
        uint64_t sec=info.uptime_ms/1000;
        snprintf(up,sizeof(up),"%lu sa %lu dk %lu sn",sec/3600,sec/60%60,sec%60);
        const char *keys[]={"Sürüm","Kullanılan bellek","Çalışma süresi"};
        const char *values[]={info.version,ram,up};
        blit_argb(c,24,about+20,BRAND_LOGO_LARGE_W,BRAND_LOGO_LARGE_H,brand_logo_large);
        text(c,24+BRAND_LOGO_LARGE_W+16,about+50,HEADING,INK,"Prizma");
        text(c,24+BRAND_LOGO_LARGE_W+16,about+74,BODY,MUTED,"Sıfırdan yazılmış bir işletim sistemi");
        rounded(c,BOX(22,about+98,c.w-44,128),6,SURFACE,STROKE);
        for (int i=0;i<3;i++) {
            int y=about+99+i*42;
            if (i) fill(c,BOX(38,y,c.w-76,1),STROKE);
            text(c,38,y+27,BODY,MUTED,keys[i]);
            text(c,max_i(175,c.w-38-text_width(TITLE,values[i])),y+27,TITLE,INK,values[i]);
        }
    } else text(c,24,about+40,BODY,MUTED,"Sistem bilgisi alınamadı");
    window_present(&win,c.clip);
}
int main(void) {
    if (!window_create(&win,"Ayarlar",600,640,ICON_SETTINGS)) return 1;
    window_action(&win,"toggle_layout","Klavye düzenini değiştir");
    window_send(&win,&(DisplayPacket){.type=D_DISPLAY_SET,.display={0,0,0}}); /* ask for the current size */
    draw();
    GuiEvent e;
    while (window_next(&win,&e,-1)>0 && e.p.type!=D_CLOSE) {
        int choice=-1;
        if (invoked(&e,"toggle_layout")) choice=!win.us;
        else for (int i=0;i<2;i++) if (clicked(&e,layout_button(i))) choice=i;
        if (choice>=0) window_send(&win,&(DisplayPacket){.type=D_LAYOUT_SET,.value=choice});
        for (int i=0;i<MODES;i++) if (clicked(&e,mode_button(i))) {
            snprintf(screen_note,sizeof(screen_note),"Değiştiriliyor");
            window_send(&win,&(DisplayPacket){.type=D_DISPLAY_SET,.display={modes[i].w,modes[i].h,0}});
        }
        if (e.p.type==D_DISPLAY) {
            screen_w=e.p.display.w;
            screen_h=e.p.display.h;
            snprintf(screen_note,sizeof(screen_note),"%s",e.p.display.ok ? "" :
                     "Bu çözünürlük bu ekran kartında kullanılamıyor");
        }
        if (e.p.type==D_LAYOUT || e.p.type==D_RESIZE || e.p.type==D_FOCUS || e.p.type==D_DISPLAY) draw();
    }
    window_destroy(&win);
    return 0;
}
