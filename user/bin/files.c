#include <gui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static Window win;
static char path[PRIZMA_PATH_MAX]="/",notice[128];
static struct prizma_dirent *entries;
static Scroll list;
static int selected=-1, last_row=-1;
static int64_t last_click;
static const char *const roots[]={"/","/bin","/etc","/fonts"};
static const char *const names[]={"Ana klasör","Programlar","Sistem","Yazı tipleri"};
enum { SIDE=150, HEAD=86, ROW=36 };

static bool before(const struct prizma_dirent *a,const struct prizma_dirent *b) {
    if ((a->type==PRIZMA_TYPE_DIR)!=(b->type==PRIZMA_TYPE_DIR)) return a->type==PRIZMA_TYPE_DIR;
    return strcmp(a->name,b->name)<0;
}
static void navigate(const char *next) {
    struct prizma_stat st;
    if (stat(next,&st)<0 || st.type!=PRIZMA_TYPE_DIR) {
        snprintf(notice,sizeof(notice),"Klasör açılamadı"); return;
    }
    snprintf(path,sizeof(path),"%s",next);
    selected=last_row=-1;
    list.first=list.count=0; notice[0]=0;
    int cap=0,rc;
    struct prizma_dirent e;
    while (!(rc=readdir(path,list.count,&e))) {
        if (list.count==cap) {
            cap=cap?cap*2:32;
            void *p=realloc(entries,(size_t)cap*sizeof(e));
            if (!p) { rc=-PRIZMA_ENOMEM; break; }
            entries=p;
        }
        int i=list.count++;
        while (i && before(&e,&entries[i-1])) { entries[i]=entries[i-1]; i--; }
        entries[i]=e;
    }
    if (rc!=-PRIZMA_ENOENT) snprintf(notice,sizeof(notice),"Klasör okunamadı (%d)",rc);
}
static void up(void) {
    char next[sizeof(path)];
    snprintf(next,sizeof(next),"%s",path);
    int i=strlen(next);
    while (i>1 && next[i-1]!='/') i--;
    next[max_i(1,i-1)]=0;
    navigate(next);
}
static void open_item(int row) {
    char next[sizeof(path)];
    struct prizma_dirent *e=&entries[row];
    if (snprintf(next,sizeof(next),"%s%s%s",path,strcmp(path,"/")?"/":"",e->name)>=(int)sizeof(next)) {
        snprintf(notice,sizeof(notice),"Dosya yolu çok uzun"); return;
    }
    if (e->type==PRIZMA_TYPE_DIR) { navigate(next); return; }
    DisplayPacket p={.type=D_OPEN_FILE};
    snprintf(p.path,sizeof(p.path),"%s",next);
    window_send(&win,&p);
}
static void draw(void) {
    Canvas c=window_buffer(&win);
    fill(c,c.clip,WHITE);
    fill(c,BOX(0,0,SIDE,c.h),SURFACE);
    fill(c,BOX(SIDE-1,0,1,c.h),STROKE);
    text(c,16,31,BOLD,MUTED,"Konumlar");
    for (int i=0;i<4;i++) {
        Rect r=BOX(8,45+38*i,SIDE-16,36);
        bool on=!strcmp(path,roots[i]);
        list_row(c,r,on);
        label(c,BOX(r.x+14,r.y,r.w-20,r.h),on?TITLE:BODY,INK,names[i]);
    }
    if (strcmp(path,"/")) button(c,BOX(SIDE+12,9,70,32),"Yukarı",false);
    int x=SIDE+(strcmp(path,"/")?94:16);
    label(c,BOX(x,4,c.w-x-12,42),TITLE,INK,path);
    int kind=c.w-180,size=c.w-84;
    fill(c,BOX(SIDE,50,c.w-SIDE,35),SURFACE);
    label(c,BOX(SIDE+16,50,kind-SIDE-20,35),TITLE,MUTED,"Ad");
    label(c,BOX(kind,50,88,35),TITLE,MUTED,"Tür");
    label(c,BOX(size,50,80,35),TITLE,MUTED,"Boyut");
    fill(c,BOX(SIDE,85,c.w-SIDE,1),STROKE);
    list.visible=max_i(1,(c.h-HEAD-33)/ROW);
    scroll_by(&list,0);
    for (int j=0;j<list.visible && j+list.first<list.count;j++) {
        int y=HEAD+j*ROW,i=j+list.first;
        const struct prizma_dirent *e=&entries[i];
        list_row(c,BOX(SIDE+4,y,c.w-SIDE-12,ROW),i==selected);
        bool dir=e->type==PRIZMA_TYPE_DIR;
        if (dir) {
            rounded(c,BOX(SIDE+17,y+9,9,6),2,0xb78700,0xb78700);
            rounded(c,BOX(SIDE+17,y+12,18,13),2,0xc19c00,0xc19c00);
        } else {
            rounded(c,BOX(SIDE+19,y+8,13,18),2,0xe2eaf2,0x677988);
            fill(c,BOX(SIDE+22,y+14,7,1),0x677988);
        }
        label(c,BOX(SIDE+45,y,kind-SIDE-53,ROW),BODY,INK,e->name);
        label(c,BOX(kind,y,size-kind-4,ROW),BODY,MUTED,dir?"Klasör":"Dosya");
        char bytes[32]="-";
        if (!dir) snprintf(bytes,sizeof(bytes),e->size<1024?"%lu B":"%lu KB",
                           e->size<1024?e->size:(e->size+1023)/1024);
        label(c,BOX(size,y,80,ROW),BODY,MUTED,bytes);
    }
    scrollbar(c,BOX(c.w-6,HEAD,4,list.visible*ROW),list);
    fill(c,BOX(SIDE,c.h-32,c.w-SIDE,1),STROKE);
    char count[32];
    snprintf(count,sizeof(count),"%d öğe",list.count);
    label(c,BOX(SIDE+16,c.h-32,c.w-SIDE-22,32),SMALL,MUTED,*notice?notice:count);
    window_present(&win,c.clip);
}
int main(void) {
    if (!window_create(&win,"Dosyalar",670,355,ICON_FILES)) return 1;
    window_action(&win,"up","Yukarı git"); navigate("/");
    GuiEvent e;
    draw();
    while (window_next(&win,&e,-1)>0 && e.p.type!=D_CLOSE) {
        if (e.p.type==D_RESIZE) { draw(); continue; }
        if (keydown(&e,PRIZMA_KEY_BACKSPACE) || invoked(&e,"up") ||
                 (strcmp(path,"/") && clicked(&e,BOX(SIDE+12,9,70,32)))) up();
        else if (e.p.type==D_MOUSE && e.p.mouse.wheel) scroll_by(&list,-3*e.p.mouse.wheel);
        else if (clicked(&e,win.surface.clip)) {
            int x=e.p.mouse.x,y=e.p.mouse.y;
            if (x<SIDE) {
                for (int i=0;i<4;i++) if (contains(BOX(8,45+38*i,SIDE-16,36),x,y)) navigate(roots[i]);
            } else if (y>=HEAD && y<HEAD+list.visible*ROW) {
                int i=list.first+(y-HEAD)/ROW;
                if (i>=list.count) continue;
                selected=i;
                int64_t now=uptime();
                if (last_row==i && now-last_click<450) { last_row=-1; open_item(i); }
                else { last_row=i; last_click=now; }
            }
        } else continue;
        draw();
    }
    window_destroy(&win);
    return 0;
}
