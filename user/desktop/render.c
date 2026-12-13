#include <brand.h>
#include "desktop.h"
#include <string.h>

const char *const app_titles[]={"Terminal","Dosyalar","Metin düzenleyici","Sistem izleyici","Ayarlar"};
const char *const app_paths[]={"/bin/terminal","/bin/files","/bin/editor","/bin/monitor","/bin/settings"};
Rect bar_box(void) { return BOX(0,desk.back.h-BAR,desk.back.w,BAR); }
Rect menu_box(void) { return BOX(10,bar_box().y-346,min_i(380,desk.back.w-20),338); }
/* 0 = restart, 1 = power off, in the menu's bottom row */
Rect power_box(int i) {
    Rect m=menu_box();
    return i ? BOX(m.x+m.w-14-96,m.y+m.h-48,96,36) : BOX(m.x+m.w-14-96-8-140,m.y+m.h-48,140,36);
}

Rect task_box(int slot) {
    int x=120, space=desk.back.w-280;
    for (int i=0;i<WINDOW_LIMIT;i++) {
        Client *w=&desk.clients[i];
        if (!w->pid) continue;
        int width=min_i(50+text_width(TITLE,w->title),max_i(1,space/max_i(1,desk.count)-2));
        if (slot==i) return BOX(x,bar_box().y+6,width,40);
        x+=width+2;
    }
    return BOX(0,0,0,0);
}

Rect control_box(Rect f,int index) { return BOX(f.x+f.w-126+index*40,f.y+4,40,32); }

static uint32_t folded(uint32_t c) {
    if (c=='I') return 0x131;
    if (c==0x130) return 'i';
    if (c>='A' && c<='Z') return c+32;
    if (c==0x11e || c==0x15e) return c+1;
    if (c==0xc7 || c==0xd6 || c==0xdc) return c+32;
    return c;
}
static bool matches(const char *name) {
    if (!desk.query[0]) return true;
    while (*name) {
        const char *a=name,*b=desk.query;
        while (*a && *b) {
            uint32_t ca=folded(utf8_next(&a)),cb=folded(utf8_next(&b));
            if (ca!=cb) break;
            if (!*b) return true;
        }
        utf8_next(&name);
    }
    return false;
}
int menu_apps(int ids[ICON_COUNT]) {
    int n=0;
    for (int i=0;i<ICON_COUNT;i++) if (matches(app_titles[i])) ids[n++]=i;
    return n;
}

static void window_draw(Canvas c,int slot) {
    Client *w=&desk.clients[slot];
    Rect f=w->frame;
    c=clipped(c,f);
    if (!c.clip.w || !c.clip.h) return;
    rounded(c,f,8,WHITE,STROKE);
    app_icon(c,f.x+13,f.y+9,w->icon);
    label(c,BOX(f.x+45,f.y,f.w-174,CAPTION),TITLE,INK,w->title);
    fill(c,BOX(f.x+1,f.y+CAPTION-1,f.w-2,1),STROKE);
    for (int i=0;i<3;i++) {
        Rect b=control_box(f,i);
        bool hover=hovered_control(desk.mx,desk.my)==3*slot+i;
        if (hover) rounded(c,b,4,i==2?0xc42b1c:SELECTED,i==2?0xc42b1c:SELECTED);
        Color fg=hover && i==2 ? WHITE:MUTED;
        int x=b.x+15,y=b.y+11;
        if (i==0) fill(c,BOX(x,y+6,10,1),fg);
        else if (i==1) {
            if (w->maximized) {
                fill(c,BOX(x+2,y,9,1),fg); fill(c,BOX(x+10,y,1,9),fg);
                y+=2;
            }
            fill(c,BOX(x,y,9,1),fg); fill(c,BOX(x,y+8,9,1),fg);
            fill(c,BOX(x,y,1,9),fg); fill(c,BOX(x+8,y,1,9),fg);
        } else {
            line(c,x,y,x+10,y+10,fg); line(c,x+10,y,x,y+10,fg);
        }
    }
    int x=f.x+1,y=f.y+CAPTION;
    /* Trim client pixels to the inside of the two rounded bottom corners. */
    int width=w->image.w,height=w->image.h;
    blit(c,x,y,w->image,BOX(0,0,width,height-7));
    static const int inset[]={0,0,1,1,2,3,5};
    for (int i=0;i<7;i++) {
        int j=height-7+i;
        blit(c,x+inset[i],y+j,w->image,BOX(inset[i],j,width-2*inset[i],1));
    }
}

static void taskbar(Canvas c) {
    Rect b=bar_box();
    c=clipped(c,b);
    if (!c.clip.h || !c.clip.w) return;
    fill(c,b,0xf0f0f0);
    fill(c,BOX(0,b.y,b.w,1),STROKE);
    rounded(c,BOX(10,b.y+6,105,40),6,ACCENT,ACCENT);
    blit_argb(c,23,b.y+17,BRAND_LOGO_SMALL_W,BRAND_LOGO_SMALL_H,brand_logo_small);
    text(c,47,b.y+31,BOLD,WHITE,"Prizma");
    for (int i=0;i<WINDOW_LIMIT;i++) if (desk.clients[i].pid) {
        Rect t=task_box(i);
        Canvas button_clip=clipped(c,t);
        bool on=desk.active==i;
        if (on) {
            rounded(c,t,6,0xe4e4e4,0xe4e4e4);
            fill(c,BOX(t.x+4,t.y+t.h-3,t.w-8,2),ACCENT);
        }
        app_icon(button_clip,t.x+6,t.y+9,desk.clients[i].icon);
        label(button_clip,BOX(t.x+35,t.y,t.w-38,t.h),TITLE,INK,desk.clients[i].title);
    }
    rounded(c,BOX(b.w-143,b.y+13,40,26),4,SURFACE,STROKE);
    text(c,b.w-133,b.y+31,BOLD,MUTED,desk.us?"US":"TR");
    text(c,b.w-14-text_width(TITLE,desk.clock),b.y+23,TITLE,INK,desk.clock);
    text(c,b.w-14-text_width(SMALL,desk.date),b.y+41,SMALL,MUTED,desk.date);
}

static void start_menu(Canvas c) {
    Rect m=menu_box();
    c=clipped(c,m);
    if (!c.clip.h || !c.clip.w) return;
    rounded(c,m,8,WHITE,STROKE);
    text_input(c,BOX(m.x+14,m.y+14,m.w-28,40),desk.query,"Uygulama ara");
    text(c,m.x+20,m.y+82,BOLD,MUTED,"Uygulamalar");
    int ids[ICON_COUNT],n=menu_apps(ids);
    for (int j=0;j<n;j++) {
        Rect r=BOX(m.x+12,m.y+92+37*j,m.w-24,36);
        list_row(c,r,j==desk.choice);
        app_icon(c,r.x+10,r.y+7,ids[j]);
        label(c,BOX(r.x+44,r.y,r.w-52,r.h),BODY,INK,app_titles[ids[j]]);
    }
    if (!n) text(c,m.x+20,m.y+121,BODY,MUTED,"Eşleşen uygulama yok");
    fill(c,BOX(m.x,m.y+m.h-60,m.w,1),STROKE);
    button(c,power_box(0),"Yeniden başlat",false);
    button(c,power_box(1),"Kapat",false);
}

Rect cursor_box(int x,int y) {
    return BOX(x-BRAND_CURSOR_HOT_X,y-BRAND_CURSOR_HOT_Y,BRAND_CURSOR_W,BRAND_CURSOR_H);
}
static void cursor(Canvas c) {
    Rect r=cursor_box(desk.mx,desk.my);
    blit_argb(c,r.x,r.y,r.w,r.h,brand_cursor);
}

void paint(Rect damage) {
    Canvas c=clipped(desk.back,damage);
    if (!c.clip.w || !c.clip.h) return;
    fill(c,c.clip,0xc9d6e3);
    for (int i=0;i<desk.count;i++) {
        int id=desk.order[i];
        if (!desk.clients[id].hidden) window_draw(c,id);
    }
    taskbar(c);
    if (desk.menu) start_menu(c);
    if (intersection(c.clip,cursor_box(desk.mx,desk.my)).w) cursor(c);
    blit(desk.screen,c.clip.x,c.clip.y,c,c.clip);
}
