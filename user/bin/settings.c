#include <brand.h>
#include <gui.h>
#include <string.h>

static Window win;
static Rect layout_button(int us) {
    return BOX(win.surface.w-232+us*106,80,us?82:100,36);
}
static void draw(void) {
    Canvas c=win.surface;
    fill(c,c.clip,WHITE);
    text(c,23,40,HEADING,INK,"Klavye ve dil");
    rounded(c,BOX(22,60,c.w-44,76),6,SURFACE,STROKE);
    text(c,38,91,TITLE,INK,"Klavye düzeni");
    label(c,BOX(38,96,c.w-284,26),SMALL,MUTED,"Fiziksel tuş yerleşimi");
    button(c,layout_button(0),"Türkçe Q",!win.us);
    button(c,layout_button(1),"US",win.us);
    text(c,23,182,HEADING,INK,"Hakkında");
    struct prizma_sysinfo info;
    if (!sysinfo(&info)) {
        char ram[64],up[64];
        snprintf(ram,sizeof(ram),"%lu MB / %lu MB",(info.mem_total-info.mem_free)>>20,info.mem_total>>20);
        uint64_t sec=info.uptime_ms/1000;
        snprintf(up,sizeof(up),"%lu sa %lu dk %lu sn",sec/3600,sec/60%60,sec%60);
        const char *keys[]={"Sürüm","Kullanılan bellek","Çalışma süresi"};
        const char *values[]={info.version,ram,up};
        blit_argb(c,24,202,BRAND_LOGO_LARGE_W,BRAND_LOGO_LARGE_H,brand_logo_large);
        text(c,24+BRAND_LOGO_LARGE_W+16,232,HEADING,INK,"Prizma");
        text(c,24+BRAND_LOGO_LARGE_W+16,256,BODY,MUTED,"Sıfırdan yazılmış bir işletim sistemi");
        rounded(c,BOX(22,280,c.w-44,128),6,SURFACE,STROKE);
        for (int i=0;i<3;i++) {
            int y=281+i*42;
            if (i) fill(c,BOX(38,y,c.w-76,1),STROKE);
            text(c,38,y+27,BODY,MUTED,keys[i]);
            text(c,max_i(175,c.w-38-text_width(TITLE,values[i])),y+27,TITLE,INK,values[i]);
        }
    } else text(c,24,300,BODY,MUTED,"Sistem bilgisi alınamadı");
    window_present(&win,c.clip);
}
int main(void) {
    if (!window_create(&win,"Ayarlar",570,430,ICON_SETTINGS)) return 1;
    window_action(&win,"toggle_layout","Klavye düzenini değiştir");
    draw();
    GuiEvent e;
    while (window_next(&win,&e,-1)>0 && e.p.type!=D_CLOSE) {
        int choice=-1;
        if (invoked(&e,"toggle_layout")) choice=!win.us;
        else for (int i=0;i<2;i++) if (clicked(&e,layout_button(i))) choice=i;
        if (choice>=0) window_send(&win,&(DisplayPacket){.type=D_LAYOUT_SET,.value=choice});
        if (e.p.type==D_LAYOUT || e.p.type==D_RESIZE || e.p.type==D_FOCUS) draw();
    }
    window_destroy(&win);
    return 0;
}
