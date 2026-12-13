#include <gui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Dosyalar: browse folders, open files in the editor, and create, rename and delete items.
 * Name entry and delete confirmation happen in the bottom bar, so there are no extra windows. */

static Window win;
static char path[PRIZMA_PATH_MAX]="Ev:/",notice[160];
static struct prizma_dirent *entries;
static Scroll list;
static int selected=-1, last_row=-1;
static int64_t last_click;
static const char *const roots[]={"Ev:/","Geçici:/","Sistem:/","Sistem:/Programlar"};
static const char *const names[]={"Ev","Geçici","Sistem","Programlar"};
enum { SIDE=150, HEAD=86, ROW=36, BAR=44, ROOTS=4 };

/* Bottom bar modes */
enum Mode { BROWSE, NEW_FOLDER, NEW_TEXT, RENAME, CONFIRM_DELETE };
static enum Mode mode;
static char input[PRIZMA_NAME_MAX];

static bool before(const struct prizma_dirent *a,const struct prizma_dirent *b) {
    if ((a->type==PRIZMA_TYPE_DIR)!=(b->type==PRIZMA_TYPE_DIR)) return a->type==PRIZMA_TYPE_DIR;
    return strcmp(a->name,b->name)<0;
}
static bool join(char *out,size_t size,const char *dir,const char *name) {
    size_t n=strlen(dir);
    return snprintf(out,size,"%s%s%s",dir,n && dir[n-1]=='/'?"":"/",name)<(int)size;
}
static void load(void) {
    list.count=0;
    int cap=0,rc;
    struct prizma_dirent e;
    for (uint64_t index=0;!(rc=readdir(path,index,&e));index++) {
        if (e.name[0]=='.') continue; /* dot files hold settings; keep them out of the way */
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
    if (rc!=-PRIZMA_ENOENT) snprintf(notice,sizeof(notice),"Klasör okunamadı: %s",strerror_tr(rc));
    if (selected>=list.count) selected=list.count-1;
}

static void navigate(const char *next) {
    struct prizma_stat st;
    if (stat(next,&st)<0 || st.type!=PRIZMA_TYPE_DIR) {
        snprintf(notice,sizeof(notice),"Klasör açılamadı"); return;
    }
    snprintf(path,sizeof(path),"%s",next);
    selected=last_row=-1;
    list.first=0; notice[0]=0;
    mode=BROWSE;
    load();
}
/* "Ev:/" or "Sistem:/" is the top of a volume. */
static bool at_top(void) {
    size_t n=strlen(path);
    return n>=2 && path[n-1]=='/' && path[n-2]==':';
}
static void up(void) {
    if (at_top()) return;
    char next[sizeof(path)];
    snprintf(next,sizeof(next),"%s",path);
    int i=strlen(next);
    while (i>0 && next[i-1]!='/') i--;
    /* keep the slash after "Vol:" */
    next[(i>=2 && next[i-2]==':')?i:max_i(1,i-1)]=0;
    navigate(next);
}

static void open_file(const char *file) {
    DisplayPacket p={.type=D_OPEN_FILE};
    snprintf(p.path,sizeof(p.path),"%s",file);
    window_send(&win,&p);
}
static void open_item(int row) {
    char next[sizeof(path)];
    struct prizma_dirent *e=&entries[row];
    if (!join(next,sizeof(next),path,e->name)) { snprintf(notice,sizeof(notice),"Dosya yolu çok uzun"); return; }
    if (e->type==PRIZMA_TYPE_DIR) navigate(next);
    else open_file(next);
}
static void select_name(const char *name) {
    for (int i=0;i<list.count;i++) if (!strcmp(entries[i].name,name)) {
        selected=i;
        list.first=clamp_i(list.first,i-list.visible+1,i);
    }
}

/* Deletes a file, or a folder with everything in it. */
static int remove_tree(const char *p) {
    struct prizma_stat st;
    int r=stat(p,&st);
    if (r<0) return r;
    if (st.type==PRIZMA_TYPE_DIR) {
        struct prizma_dirent e;
        char child[PRIZMA_PATH_MAX];
        while (readdir(p,0,&e)==0) {
            if (!join(child,sizeof(child),p,e.name)) return -PRIZMA_ENAMETOOLONG;
            if ((r=remove_tree(child))<0) return r;
        }
    }
    return unlink(p);
}

static void start(enum Mode m) {
    if ((m==RENAME || m==CONFIRM_DELETE) && selected<0) return;
    mode=m;
    notice[0]=0;
    if (m==NEW_FOLDER) snprintf(input,sizeof(input),"Yeni klasör");
    else if (m==NEW_TEXT) snprintf(input,sizeof(input),"Yeni metin.txt");
    else if (m==RENAME) snprintf(input,sizeof(input),"%s",entries[selected].name);
}
static void commit(void) {
    char target[PRIZMA_PATH_MAX],old[PRIZMA_PATH_MAX];
    int r=0;
    enum Mode m=mode;
    mode=BROWSE;
    if (m==CONFIRM_DELETE) {
        if (!join(old,sizeof(old),path,entries[selected].name)) return;
        r=remove_tree(old);
        if (r<0) snprintf(notice,sizeof(notice),"Silinemedi: %s",strerror_tr(r));
        else snprintf(notice,sizeof(notice),"Silindi");
        load();
        return;
    }
    if (!input[0]) return;
    if (!join(target,sizeof(target),path,input)) { snprintf(notice,sizeof(notice),"Ad çok uzun"); return; }
    if (m==NEW_FOLDER) r=mkdir(target);
    else if (m==NEW_TEXT) {
        int fd=open_flags(target,PRIZMA_O_WRITE|PRIZMA_O_CREATE);
        struct prizma_stat st;
        r=fd<0?fd:0;
        if (fd>=0) close(fd);
        if (!r && stat(target,&st)==0 && st.size) r=-PRIZMA_EEXIST; /* never touch an existing file */
    } else if (m==RENAME) {
        if (!join(old,sizeof(old),path,entries[selected].name)) return;
        if (strcmp(old,target)) r=rename(old,target);
    }
    if (r<0) { snprintf(notice,sizeof(notice),"Olmadı: %s",strerror_tr(r)); load(); return; }
    load();
    select_name(input);
    if (m==NEW_TEXT) open_file(target);
}

static Rect tool(int i) {
    /* Right-aligned toolbar: Yeni klasör, Yeni metin, Ad değiştir, Sil */
    static const int widths[]={112,104,112,56};
    int last=selected>=0?3:1; /* rename and delete only show up with a selection */
    int x=win.surface.w-12;
    for (int j=last;j>=i;j--) x-=widths[j]+(j<last?8:0);
    return BOX(x,8,widths[i],34);
}
static const char *const tools[]={"Yeni klasör","Yeni metin","Ad değiştir","Sil"};
static Rect yes_box(void) { return BOX(win.surface.w-200,win.surface.h-BAR+5,90,34); }
static Rect no_box(void) { return BOX(win.surface.w-102,win.surface.h-BAR+5,90,34); }

static void draw(void) {
    Canvas c=window_buffer(&win);
    fill(c,c.clip,WHITE);
    fill(c,BOX(0,0,SIDE,c.h),SURFACE);
    fill(c,BOX(SIDE-1,0,1,c.h),STROKE);
    text(c,16,31,BOLD,MUTED,"Konumlar");
    for (int i=0;i<ROOTS;i++) {
        Rect r=BOX(8,45+38*i,SIDE-16,36);
        bool on=!strcmp(path,roots[i]);
        list_row(c,r,on);
        label(c,BOX(r.x+14,r.y,r.w-20,r.h),on?TITLE:BODY,INK,names[i]);
    }
    bool top=at_top();
    if (!top) button(c,BOX(SIDE+12,9,70,32),"Yukarı",false);
    int x=SIDE+(top?16:94);
    for (int i=0;i<4;i++) {
        bool usable=i<2 || selected>=0;
        if (usable) button(c,tool(i),tools[i],false);
    }
    label(c,BOX(x,4,tool(0).x-x-8,42),TITLE,INK,path);
    int kind=c.w-180,size=c.w-84;
    fill(c,BOX(SIDE,50,c.w-SIDE,35),SURFACE);
    label(c,BOX(SIDE+16,50,kind-SIDE-20,35),TITLE,MUTED,"Ad");
    label(c,BOX(kind,50,88,35),TITLE,MUTED,"Tür");
    label(c,BOX(size,50,80,35),TITLE,MUTED,"Boyut");
    fill(c,BOX(SIDE,85,c.w-SIDE,1),STROKE);
    list.visible=max_i(1,(c.h-HEAD-BAR-1)/ROW);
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
    if (!list.count) label(c,BOX(SIDE+16,HEAD,c.w-SIDE-32,ROW),BODY,MUTED,"Bu klasör boş");
    scrollbar(c,BOX(c.w-6,HEAD,4,list.visible*ROW),list);

    Rect bar=BOX(SIDE,c.h-BAR,c.w-SIDE,BAR);
    fill(c,BOX(bar.x,bar.y,bar.w,1),STROKE);
    if (mode==CONFIRM_DELETE) {
        char q[160];
        snprintf(q,sizeof(q),"\"%s\" silinsin mi?%s",entries[selected].name,
                 entries[selected].type==PRIZMA_TYPE_DIR?" İçindekiler de silinir.":"");
        label(c,BOX(bar.x+16,bar.y,bar.w-240,BAR),BODY,INK,q);
        button(c,yes_box(),"Sil",true);
        button(c,no_box(),"Vazgeç",false);
    } else if (mode!=BROWSE) {
        const char *ask=mode==NEW_FOLDER?"Klasör adı":mode==NEW_TEXT?"Dosya adı":"Yeni ad";
        label(c,BOX(bar.x+16,bar.y,100,BAR),BODY,MUTED,ask);
        text_input(c,BOX(bar.x+116,bar.y+5,bar.w-116-210,34),input,"");
        button(c,yes_box(),"Tamam",true);
        button(c,no_box(),"Vazgeç",false);
    } else {
        char count[32];
        snprintf(count,sizeof(count),"%d öğe",list.count);
        label(c,BOX(bar.x+16,bar.y,bar.w-22,BAR),SMALL,MUTED,*notice?notice:count);
    }
    window_present(&win,c.clip);
}

static bool typing(const GuiEvent *e) {
    if (e->p.type!=D_KEY || !e->p.key.pressed) return false;
    const struct prizma_input_event *k=&e->p.key;
    if (k->keycode==PRIZMA_KEY_ENTER) commit();
    else if (k->keycode==PRIZMA_KEY_ESC) mode=BROWSE;
    else if (mode==CONFIRM_DELETE) return true;
    else if (k->keycode==PRIZMA_KEY_BACKSPACE) utf8_pop(input);
    else if ((unsigned char)k->text[0]>=32 && strlen(input)+strlen(k->text)<sizeof(input))
        memcpy(input+strlen(input),k->text,strlen(k->text)+1);
    return true;
}

int main(int argc,char **argv) {
    if (!window_create(&win,"Dosyalar",840,440,ICON_FILES)) return 1;
    window_action(&win,"up","Yukarı git");
    window_action(&win,"new_folder","Yeni klasör");
    window_action(&win,"new_text","Yeni metin");
    window_action(&win,"refresh","Yenile");
    navigate(argc>1?argv[1]:"Ev:/");
    if (strcmp(path,argc>1?argv[1]:"Ev:/")) navigate("Sistem:/"); /* no such folder: start at the system */
    GuiEvent e;
    draw();
    while (window_next(&win,&e,-1)>0 && e.p.type!=D_CLOSE) {
        if (e.p.type==D_RESIZE) { draw(); continue; }
        if (mode!=BROWSE) {
            if (typing(&e)) { draw(); continue; }
            if (clicked(&e,yes_box())) commit();
            else if (clicked(&e,no_box())) mode=BROWSE;
            else continue;
            draw();
            continue;
        }
        if (right_clicked(&e,BOX(SIDE,HEAD,win.surface.w-SIDE,list.visible*ROW))) {
            int i=list.first+(e.p.mouse.y-HEAD)/ROW;
            Menu m;
            menu_begin(&m);
            if (i<list.count) {
                selected=i;
                menu_add(&m,"open",entries[i].type==PRIZMA_TYPE_DIR?"Aç":"Metin düzenleyicide aç",0);
                menu_add(&m,"rename","Yeniden adlandır",0);
                menu_add(&m,"delete","Sil",0);
                menu_add(&m,"copy_path","Yolu kopyala",MENU_SEPARATOR);
                menu_add(&m,"new_folder","Yeni klasör",MENU_SEPARATOR);
            } else {
                selected=-1;
                menu_add(&m,"new_folder","Yeni klasör",0);
            }
            menu_add(&m,"new_text","Yeni metin",0);
            menu_add(&m,"refresh","Yenile",MENU_SEPARATOR);
            draw();
            menu_show(&win,&m,e.p.mouse.x,e.p.mouse.y);
            continue;
        }
        if (picked(&e,"open") && selected>=0) open_item(selected);
        else if (picked(&e,"rename")) start(RENAME);
        else if (picked(&e,"delete")) start(CONFIRM_DELETE);
        else if (picked(&e,"new_folder")) start(NEW_FOLDER);
        else if (picked(&e,"new_text")) start(NEW_TEXT);
        else if (picked(&e,"refresh")) { notice[0]=0; load(); }
        else if (picked(&e,"copy_path") && selected>=0) {
            char full[PRIZMA_PATH_MAX];
            if (join(full,sizeof(full),path,entries[selected].name)) {
                clipboard_set(&win,full,strlen(full));
                snprintf(notice,sizeof(notice),"Yol panoya kopyalandı");
            }
        }
        else if (keydown(&e,PRIZMA_KEY_BACKSPACE) || invoked(&e,"up") ||
                 (!at_top() && clicked(&e,BOX(SIDE+12,9,70,32)))) up();
        else if (invoked(&e,"new_folder") || clicked(&e,tool(0))) start(NEW_FOLDER);
        else if (invoked(&e,"new_text") || clicked(&e,tool(1))) start(NEW_TEXT);
        else if (selected>=0 && clicked(&e,tool(2))) start(RENAME);
        else if (selected>=0 && (clicked(&e,tool(3)) || keydown(&e,PRIZMA_KEY_DELETE))) start(CONFIRM_DELETE);
        else if (invoked(&e,"refresh")) { notice[0]=0; load(); }
        else if (keydown(&e,PRIZMA_KEY_ENTER) && selected>=0) open_item(selected);
        else if (keydown(&e,PRIZMA_KEY_DOWN)) { selected=min_i(list.count-1,selected+1); select_name(entries[selected].name); }
        else if (keydown(&e,PRIZMA_KEY_UP) && list.count) { selected=max_i(0,selected-1); select_name(entries[selected].name); }
        else if (e.p.type==D_MOUSE && e.p.mouse.wheel) scroll_by(&list,-3*e.p.mouse.wheel);
        else if (clicked(&e,win.surface.clip)) {
            int x=e.p.mouse.x,y=e.p.mouse.y;
            if (x<SIDE) {
                for (int i=0;i<ROOTS;i++) if (contains(BOX(8,45+38*i,SIDE-16,36),x,y)) navigate(roots[i]);
            } else if (y>=HEAD && y<HEAD+list.visible*ROW) {
                int i=list.first+(y-HEAD)/ROW;
                if (i>=list.count) { selected=-1; draw(); continue; }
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
