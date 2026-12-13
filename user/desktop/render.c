#include <brand.h>
#include "desktop.h"
#include <string.h>

const char *const app_titles[]={"Terminal","Dosyalar","Metin düzenleyici","Sistem izleyici","Ayarlar","Ufuk"};
const char *const app_paths[]={"Sistem:/Programlar/terminal","Sistem:/Programlar/files","Sistem:/Programlar/editor","Sistem:/Programlar/monitor","Sistem:/Programlar/settings","Sistem:/Programlar/ufuk"};
Rect bar_box(void) { return BOX(0,desk.screen.h-BAR,desk.screen.w,BAR); }
Rect menu_box(void) { return BOX(10,bar_box().y-383,min_i(380,desk.screen.w-20),375); }
/* 0 = restart, 1 = power off, in the menu's bottom row */
Rect power_box(int i) {
    Rect m=menu_box();
    return i ? BOX(m.x+m.w-14-96,m.y+m.h-48,96,36) : BOX(m.x+m.w-14-96-8-140,m.y+m.h-48,140,36);
}

Rect task_box(int slot) {
    int x=120, space=desk.screen.w-280;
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

/* Like blit from the client's image: its buffer, or the compressed copy while the client sleeps. */
static void client_blit(Canvas c,const Client *w,int x,int y,Rect region) {
    if (w->packed.data) pack_blit(c,x,y,&w->packed,region);
    else blit(c,x,y,w->live.pixels,region);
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
    /* Trim client pixels to the inside of the two rounded bottom corners. The buffer can be smaller
     * than the window right after a resize; the copy stops at its edge and the frame's white shows.
     * A sleeping client has no buffer: the pixels come out of the compressed image. */
    int width=f.w-2,height=f.h-CAPTION-1;
    static const int inset[]={0,0,1,1,2,3,5};
    client_blit(c,w,x,y,BOX(0,0,width,height-7));
    for (int i=0;i<7;i++) {
        int j=height-7+i;
        client_blit(c,w,x+inset[i],y+j,BOX(inset[i],j,width-2*inset[i],1));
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
Rect ctx_item_box(int i) {
    int y=desk.ctx.box.y+6;
    for (int j=0;j<i;j++) y+=MENU_ROW+((desk.ctx.items[j+1].flags&MENU_SEPARATOR)?MENU_SEP:0);
    return BOX(desk.ctx.box.x+6,y,desk.ctx.box.w-12,MENU_ROW);
}
static void context_menu(Canvas c) {
    Rect m=desk.ctx.box;
    if (!intersection(c.clip,m).w) return;
    rounded(c,m,8,WHITE,STROKE);
    for (uint32_t i=0;i<desk.ctx.count;i++) {
        Rect r=ctx_item_box(i);
        const MenuItem *it=&desk.ctx.items[i];
        if (i && (it->flags&MENU_SEPARATOR)) fill(c,BOX(m.x+1,r.y-5,m.w-2,1),STROKE);
        bool off=it->flags&MENU_DISABLED;
        if ((int)i==desk.ctx.hover && !off) rounded(c,r,4,SELECTED,SELECTED);
        label(c,BOX(r.x+12,r.y,r.w-20,r.h),BODY,off?0x8a8a8a:INK,it->label);
    }
}
int switch_order(int out[WINDOW_LIMIT]) {
    int n=0;
    for (int i=desk.count-1;i>=0;i--) out[n++]=desk.order[i];
    return n;
}
Rect switch_box(void) {
    int ids[WINDOW_LIMIT],n=switch_order(ids);
    int w=min_i(desk.screen.w-40,max_i(1,n)*132+24);
    return BOX((desk.screen.w-w)/2,(bar_box().y-150)/2,w,150);
}
static void switcher(Canvas c) {
    Rect b=switch_box();
    if (!intersection(c.clip,b).w) return;
    rounded(c,b,10,WHITE,STROKE);
    int ids[WINDOW_LIMIT],n=switch_order(ids);
    for (int i=0;i<n;i++) {
        Rect t=BOX(b.x+12+i*132,b.y+12,124,126);
        Client *w=&desk.clients[ids[i]];
        if (i==desk.sw.index) { rounded(c,t,6,SELECTED,ACCENT); rounded(c,BOX(t.x+1,t.y+1,t.w-2,t.h-2),5,SELECTED,ACCENT); }
        app_icon(c,t.x+52,t.y+30,w->icon);
        label(clipped(c,BOX(t.x+8,t.y+70,t.w-16,40)),BOX(t.x+8,t.y+70,t.w-16,40),BODY,INK,w->title);
    }
}
Rect snap_rect(int snap) {
    int h=bar_box().y,w=desk.screen.w;
    if (snap==1) return BOX(0,0,w/2,h);
    if (snap==2) return BOX(w-w/2,0,w/2,h);
    return BOX(0,0,w,h);
}
static void outline(Canvas c,Rect r) {
    fill(c,BOX(r.x,r.y,r.w,2),ACCENT); fill(c,BOX(r.x,r.y+r.h-2,r.w,2),ACCENT);
    fill(c,BOX(r.x,r.y,2,r.h),ACCENT); fill(c,BOX(r.x+r.w-2,r.y,2,r.h),ACCENT);
}

static void cursor(Canvas c) {
    Rect r=cursor_box(desk.mx,desk.my);
    blit_argb(c,r.x,r.y,r.w,r.h,brand_cursor);
}

/* Damage is collected while input is handled and composited once the queue is empty, so a
 * drag that moves a window (old place + new place + cursor) costs one pass, not three. Nearby
 * rectangles merge; far-apart ones (cursor here, clock there) stay separate. */
enum { DAMAGE_MAX = 8 };
static Rect pending[DAMAGE_MAX];
static int pending_count;

static Rect bounds(Rect a, Rect b) {
    int x0=min_i(a.x,b.x),y0=min_i(a.y,b.y),x1=max_i(a.x+a.w,b.x+b.w),y1=max_i(a.y+a.h,b.y+b.h);
    return BOX(x0,y0,x1-x0,y1-y0);
}
static long area(Rect r) { return (long)r.w*r.h; }

void paint(Rect damage) {
    damage=intersection(damage,desk.screen.clip);
    if (!damage.w || !damage.h) return;
    for (int i=0;i<pending_count;i++) {
        Rect u=bounds(pending[i],damage);
        /* merge when the union wastes little: overlapping or adjacent pieces */
        if (area(u)*3 <= (area(pending[i])+area(damage))*4) {
            pending[i]=u;
            return;
        }
    }
    if (pending_count<DAMAGE_MAX) { pending[pending_count++]=damage; return; }
    for (int i=1;i<pending_count;i++) pending[0]=bounds(pending[0],pending[i]);
    pending[0]=bounds(pending[0],damage);
    pending_count=1;
}

bool paint_pending(void) { return pending_count>0; }

static void compose(Rect damage);
void paint_flush(void) {
    int n=pending_count;
    pending_count=0;
    for (int i=0;i<n;i++) compose(pending[i]);
}

/* Every layer of a tile is drawn into a small buffer first and the finished tile is copied to the
 * screen, so the framebuffer never shows a half-drawn frame and no full-screen copy is kept. The
 * buffer stays in the processor's cache, which makes the drawing itself cheaper. */
enum { TILE_PIXELS=8192, TILE_MAX_WIDTH=256 };
static Color scratch[TILE_PIXELS];

static void compose_tile(Rect t) {
    /* The tile canvas keeps screen coordinates (its pixels pointer is moved back by the tile origin),
     * so none of the drawing code needs to know it is not the screen. */
    Color *origin=(Color *)((uintptr_t)scratch-((uintptr_t)t.y*t.w+t.x)*sizeof(Color));
    Canvas c={origin,desk.screen.w,desk.screen.h,t.w,t};
    fill(c,t,0xc9d6e3);
    for (int i=0;i<desk.count;i++) {
        int id=desk.order[i];
        if (!desk.clients[id].hidden) window_draw(c,id);
    }
    taskbar(c);
    if (desk.snap) outline(c,snap_rect(desk.snap));
    if (desk.resize>=0) outline(c,desk.resize_rect);
    if (desk.menu) start_menu(c);
    if (desk.ctx.open) context_menu(c);
    if (desk.sw.open) switcher(c);
    if (intersection(t,cursor_box(desk.mx,desk.my)).w) cursor(c);
    blit(desk.screen,t.x,t.y,c,t);
}

static void compose(Rect damage) {
    damage=intersection(damage,desk.screen.clip);
    int tw=min_i(damage.w,TILE_MAX_WIDTH),th=min_i(damage.h,tw ? TILE_PIXELS/tw : 0);
    if (tw<1 || th<1) return;
    for (int y=damage.y;y<damage.y+damage.h;y+=th)
        for (int x=damage.x;x<damage.x+damage.w;x+=tw)
            compose_tile(intersection(BOX(x,y,tw,th),damage));
}
