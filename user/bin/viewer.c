#include <gui.h>
#include <string.h>
#include <stdlib.h>

static Window win;
static Scroll scroll;
static char *document;
static const char *message;
static uint32_t *starts;
static size_t length,capacity;
static const char *filename;
enum { TOP=68, LINE=25 };

static bool add_line(size_t offset) {
    if ((size_t)scroll.count==capacity) {
        size_t next=capacity?capacity*2:128;
        void *p=realloc(starts,next*sizeof(*starts));
        if (!p) return false;
        starts=p; capacity=next;
    }
    starts[scroll.count++]=offset;
    return true;
}
static void wrap(void) {
    if (!document) return;
    int width=max_i(60,win.surface.w-64);
    scroll.count=0;
    const char *p=document;
    while (*p) {
        if (!add_line(p-document)) { message="Bellek yetersiz"; return; }
        int used=0;
        const char *space=NULL;
        while (*p) {
            if (*p=='\n') { p++; break; }
            const char *start=p;
            uint32_t cp=utf8_next(&p);
            char s[5]={0};
            memcpy(s,start,p-start);
            int advance=cp=='\t'?32:cp=='\r'?0:text_width(BODY,s);
            if (used+advance>width) { p=space?space:start; break; }
            used+=advance;
            if (cp==' ') space=p;
        }
    }
    scroll.visible=max_i(1,(win.surface.h-TOP-32)/LINE);
    scroll_by(&scroll,0);
}

static void load(const char *path) {
    struct prizma_stat st;
    if (stat(path,&st)<0 || st.type!=PRIZMA_TYPE_FILE) { message="Dosya açılamadı"; return; }
    if (st.size>2*1024*1024) { message="Dosya 2 MB sınırını aşıyor"; return; }
    int fd=open(path);
    if (fd<0) { message="Dosya açılamadı"; return; }
    document=malloc(st.size+1);
    while (document && length<st.size) {
        int64_t n=read(fd,document+length,st.size-length);
        if (n<=0) break;
        length+=n;
    }
    close(fd);
    if (!document || length!=st.size) { message="Dosya okunamadı"; free(document); document=NULL; return; }
    document[length]=0;
    for (size_t i=0;i<length;i++) {
        unsigned ch=(unsigned char)document[i];
        if (ch<32 && ch!='\n' && ch!='\r' && ch!='\t') {
            message="Bu dosya düz metin içermiyor"; free(document); document=NULL; return;
        }
    }
    wrap();
}
static void draw(void) {
    Canvas c=win.surface;
    fill(c,c.clip,WHITE);
    fill(c,BOX(0,0,c.w,55),SURFACE);
    fill(c,BOX(0,54,c.w,1),STROKE);
    label(c,BOX(22,0,c.w-44,54),TITLE,INK,filename);
    if (message) text(c,24,TOP+22,BODY,MUTED,message);
    else for (int i=scroll.first;i<min_i(scroll.count,scroll.first+scroll.visible);i++) {
        const char *p=document+starts[i];
        const char *end=document+(i+1<scroll.count?starts[i+1]:length);
        int x=26,y=TOP+18+(i-scroll.first)*LINE;
        while (p<end) {
            uint32_t cp=utf8_next(&p);
            if (cp=='\n' || cp=='\r') continue;
            x+=cp=='\t'?32:glyph(c,x,y,BODY,INK,cp);
        }
    }
    scrollbar(c,BOX(c.w-9,TOP,4,max_i(1,c.h-TOP-36)),scroll);
    fill(c,BOX(0,c.h-32,c.w,1),STROKE);
    text(c,22,c.h-11,SMALL,MUTED,"Salt okunur");
    window_present(&win,c.clip);
}
int main(int argc,char **argv) {
    filename=argc>1?argv[1]:"/README";
    if (!window_create(&win,"Metin görüntüleyici",650,360,ICON_VIEWER)) return 1;
    window_action(&win,"top","Başa git");
    DisplayPacket title={.type=D_TITLE};
    const char *base=filename;
    for (const char *p=filename;*p;p++) if (*p=='/') base=p+1;
    snprintf(title.title,sizeof(title.title),"%s · Metin görüntüleyici",base);
    window_send(&win,&title);
    load(filename); draw();
    GuiEvent e;
    while (window_next(&win,&e,-1)>0 && e.p.type!=D_CLOSE) {
        if (e.p.type==D_RESIZE) wrap();
        else if (invoked(&e,"top") || keydown(&e,PRIZMA_KEY_HOME)) scroll.first=0;
        else if (keydown(&e,PRIZMA_KEY_END)) scroll_by(&scroll,scroll.count);
        else if (keydown(&e,PRIZMA_KEY_UP)) scroll_by(&scroll,-1);
        else if (keydown(&e,PRIZMA_KEY_DOWN)) scroll_by(&scroll,1);
        else if (e.p.type==D_MOUSE && e.p.mouse.wheel) scroll_by(&scroll,-3*e.p.mouse.wheel);
        else continue;
        draw();
    }
    window_destroy(&win);
    return 0;
}
