#include <gui.h>
#include <string.h>
#include <stdlib.h>

static Window win;
static Scroll list;
static struct prizma_procinfo *procs;
static size_t capacity;
static struct prizma_sysinfo info;
static int selection;
static char error[80];
enum { FIRST_ROW=130, ROW=33 };

static bool killable(void) {
    if (selection<=1 || selection==win.server) return false;
    for (int i=0;i<list.count;i++)
        if (procs[i].pid==(unsigned)selection) return procs[i].state!=PRIZMA_PROC_ZOMBIE;
    return false;
}
static void refresh(void) {
    if (sysinfo(&info)<0) memset(&info,0,sizeof(info));
    for (;;) {
        if (!capacity) capacity=32;
        void *p=realloc(procs,capacity*sizeof(*procs));
        if (!p) { list.count=0; break; }
        procs=p;
        int n=proclist(procs,capacity);
        list.count=max_i(0,n);
        if (n<(int)capacity) break;
        capacity*=2;
    }
    scroll_by(&list,0);
}
static Rect stop_button(void) { return BOX(win.surface.w-126,win.surface.h-44,108,33); }
static const char *state(unsigned n) {
    switch (n) {
    case PRIZMA_PROC_RUNNING:return "Çalışıyor";
    case PRIZMA_PROC_SLEEPING:return "Uyuyor";
    case PRIZMA_PROC_ZOMBIE:return "Sonlandı";
    default:return "Bilinmiyor";
    }
}
static void draw(void) {
    Canvas c=window_buffer(&win);
    fill(c,c.clip,WHITE);
    int card=(c.w-48)/2;
    char mem[64],up[64];
    uint64_t sec=info.uptime_ms/1000;
    snprintf(mem,sizeof(mem),"%lu / %lu MB",(info.mem_total-info.mem_free)>>20,info.mem_total>>20);
    snprintf(up,sizeof(up),"%lu sa %lu dk %lu sn",sec/3600,sec/60%60,sec%60);
    for (int i=0;i<2;i++) {
        int x=18+i*(card+12);
        rounded(c,BOX(x,14,card,66),6,SURFACE,STROKE);
        text(c,x+14,38,SMALL,MUTED,i?"Çalışma süresi":"Kullanılan bellek");
        text(c,x+14,66,HEADING,INK,i?up:mem);
    }
    int cols[]={20,82,c.w-235,c.w-104,c.w-10};
    const char *heads[]={"PID","Ad","Durum","Bellek"};
    for (int j=0;j<4;j++) label(c,BOX(cols[j],93,cols[j+1]-cols[j]-4,36),TITLE,MUTED,heads[j]);
    fill(c,BOX(0,FIRST_ROW-1,c.w,1),STROKE);
    list.visible=max_i(1,(c.h-FIRST_ROW-52)/ROW);
    scroll_by(&list,0);
    for (int j=0;j<list.visible && j+list.first<list.count;j++) {
        struct prizma_procinfo *p=&procs[j+list.first];
        int y=FIRST_ROW+j*ROW;
        list_row(c,BOX(5,y,c.w-14,ROW),p->pid==(unsigned)selection);
        char pid[16],size[32];
        snprintf(pid,sizeof(pid),"%u",p->pid);
        snprintf(size,sizeof(size),"%lu KB",p->mem_bytes/1024);
        const char *values[]={pid,p->name,state(p->state),size};
        for (int i=0;i<4;i++) label(c,BOX(cols[i],y,cols[i+1]-cols[i]-4,ROW),BODY,INK,values[i]);
    }
    scrollbar(c,BOX(c.w-7,FIRST_ROW,4,ROW*list.visible),list);
    fill(c,BOX(0,c.h-52,c.w,1),STROKE);
    char count[32];
    snprintf(count,sizeof(count),"%d süreç",list.count);
    label(c,BOX(20,c.h-52,c.w-165,52),SMALL,MUTED,*error?error:count);
    Rect stop=stop_button();
    if (killable()) button(c,stop,"Sonlandır",true);
    else {
        rounded(c,stop,5,SURFACE,STROKE);
        text(c,stop.x+17,stop.y+22,TITLE,0x646464,"Sonlandır");
    }
    window_present(&win,c.clip);
}
int main(void) {
    if (!window_create(&win,"Sistem izleyici",650,426,ICON_MONITOR)) return 1;
    window_action(&win,"refresh","Yenile");
    int64_t next=0;
    for (;;) {
        int64_t now=uptime();
        if (now>=next) { refresh(); draw(); next=now+1000; }
        GuiEvent e;
        int rc=window_next(&win,&e,max_i(0,(int)(next-uptime())));
        if (rc<0 || (rc && e.p.type==D_CLOSE)) break;
        if (!rc) continue;
        if (invoked(&e,"refresh")) { next=0; continue; }
        if (clicked(&e,stop_button()) && killable()) {
            int rc=kill(selection);
            if (rc<0) snprintf(error,sizeof(error),"Süreç sonlandırılamadı (%d)",rc);
            else error[0]=0;
            selection=0; next=0; continue;
        } else if (clicked(&e,BOX(0,FIRST_ROW,win.surface.w,list.visible*ROW))) {
            int i=list.first+(e.p.mouse.y-FIRST_ROW)/ROW;
            selection=i<list.count?(int)procs[i].pid:0; error[0]=0;
        } else if (e.p.type==D_MOUSE && e.p.mouse.wheel) scroll_by(&list,-3*e.p.mouse.wheel);
        else if (e.p.type!=D_RESIZE) continue;
        draw();
    }
    window_destroy(&win);
    return 0;
}
