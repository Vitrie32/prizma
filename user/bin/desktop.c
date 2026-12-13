#include "../desktop/desktop.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>

Desktop desk;
static struct { int pid; int64_t at; } closing[WINDOW_LIMIT];
static int64_t next_clock, next_sweep;
static uint32_t next_epoch;
static int last_title=-1, last_x, last_y;
static int64_t last_press;
static bool win_down;
static struct prizma_procinfo *processes;
static size_t proc_capacity;

static int slot_for(int pid) {
    for (int i=0;i<WINDOW_LIMIT;i++) if (desk.clients[i].pid==pid) return i;
    return -1;
}

/* Preserve reliable control messages across a full receiver queue. Never block the compositor.
 * A dozing client may already have released its buffer, so nothing reaches it until it answers. */
static void post(int slot,DisplayPacket p) {
    Client *w=&desk.clients[slot];
    if (w->disconnected) return;
    if (!w->queued && w->sleep!=DOZING) {
        int err=display_send(w->pid,&p);
        if (!err) return;
        if (err==-PRIZMA_ESRCH) { w->disconnected=true; return; }
    }
    if (p.type==D_MOUSE && !p.mouse.changed && !p.mouse.wheel && w->queued) {
        DisplayPacket *tail=&w->queue[w->queued-1];
        if (tail->type==D_MOUSE && !tail->mouse.changed && !tail->mouse.wheel) {
            *tail=p; return;
        }
    }
    if (w->queued<ARRAY_SIZE(w->queue)) { w->queue[w->queued++]=p; return; }
    /* Disconnect a stalled peer. A missing tile acknowledgement must never wedge a live GUI. */
    w->disconnected=true;
}
/* Goes ahead of anything already waiting: a client needs its buffer before the events held for it. */
static void post_first(int slot,DisplayPacket p) {
    Client *w=&desk.clients[slot];
    if (!w->queued) { post(slot,p); return; }
    if (w->queued==ARRAY_SIZE(w->queue)) { w->disconnected=true; return; }
    memmove(w->queue+1,w->queue,w->queued++*sizeof(w->queue[0]));
    w->queue[0]=p;
}
static void send_buffer(int slot) {
    Client *w=&desk.clients[slot];
    post_first(slot,(DisplayPacket){.type=D_BUFFER,.size={w->dozed,w->live.pixels.w,w->live.pixels.h,
        w->maximized,desk.us,w->live.shm}});
}
/* Makes a new buffer for a sleeping client, decodes its image into it and sends it over. */
static bool wake(int slot) {
    Client *w=&desk.clients[slot];
    int width=w->packed.w,height=w->packed.h;
    int id=shm_create((size_t)width*height*sizeof(Color));
    intptr_t addr=id>0 ? shm_map(id) : -1;
    if (addr<=0) {
        if (id>0) shm_unmap(id);
        w->disconnected=true; /* it cannot draw again without its buffer */
        return false;
    }
    Canvas pixels=canvas((Color *)addr,width,height,width);
    pack_blit(pixels,0,0,&w->packed,pixels.clip);
    pack_free(&w->packed);
    w->live=(Buffer){id,pixels};
    w->sleep=AWAKE;
    send_buffer(slot);
    return true;
}
/* Events to the client count as interaction, and a sleeping client gets its buffer before the first. */
static void notify(int slot,DisplayPacket p) {
    Client *w=&desk.clients[slot];
    if (p.type!=D_ACK) {
        w->quiet=uptime();
        if (w->sleep==ASLEEP && !wake(slot)) return;
    }
    post(slot,p);
}
static void focus(int slot) {
    if (slot==desk.active) return;
    int old=desk.active;
    desk.active=slot;
    if (old>=0) {
        notify(old,(DisplayPacket){.type=D_BLUR});
        paint(desk.clients[old].frame);
    }
    if (slot>=0) {
        for (int i=0;i<desk.count;i++) if (desk.order[i]==slot) {
            memmove(desk.order+i,desk.order+i+1,(desk.count-i-1)*sizeof(int));
            break;
        }
        desk.order[desk.count-1]=slot;
        desk.clients[slot].hidden=false;
        notify(slot,(DisplayPacket){.type=D_FOCUS});
        paint(desk.clients[slot].frame);
    }
    paint(bar_box());
}
static void focus_visible(void) {
    int slot=-1;
    for (int i=desk.count-1;i>=0;i--) if (!desk.clients[desk.order[i]].hidden) {
        slot=desk.order[i]; break;
    }
    focus(slot);
}
static void release(Buffer *b) {
    if (b->shm) shm_unmap(b->shm);
    *b=(Buffer){0};
}
static void remove_window(int slot) {
    Client *w=&desk.clients[slot];
    Rect old=w->frame;
    release(&w->live);
    release(&w->next);
    pack_free(&w->packed);
    for (int i=0;i<desk.count;i++) if (desk.order[i]==slot) {
        memmove(desk.order+i,desk.order+i+1,(desk.count-i-1)*sizeof(int));
        break;
    }
    desk.count--;
    memset(w,0,sizeof(*w));
    if (desk.drag==slot) desk.drag=-1;
    if (desk.capture==slot) desk.capture=-1;
    if (last_title==slot) last_title=-1;
    if (desk.active==slot) { desk.active=-1; focus_visible(); }
    paint(old);
    paint(bar_box());
}
/* Gives the client area of the new frame its own buffer. The old frame stays valid if that fails. */
static bool set_frame(int slot,Rect frame) {
    Client *w=&desk.clients[slot];
    if (w->sleep==ASLEEP && !wake(slot)) return false; /* the client maps its old buffer, then the new one */
    int width=frame.w-2,height=frame.h-CAPTION-1;
    int id=shm_create((size_t)width*height*sizeof(Color));
    if (id<=0) return false;
    intptr_t addr=shm_map(id);
    if (addr<=0) { shm_unmap(id); return false; }
    release(&w->next); /* never drawn into: the client has not answered the previous resize */
    w->next=(Buffer){id,canvas((Color *)addr,width,height,width)};
    w->frame=frame;
    w->epoch=++next_epoch;
    return true;
}
static void configure(int slot,int type) {
    Client *w=&desk.clients[slot];
    notify(slot,(DisplayPacket){.type=type,.size={w->epoch,w->next.pixels.w,w->next.pixels.h,
        w->maximized,desk.us,w->next.shm}});
}
static void create(int pid,const DisplayPacket *p) {
    int slot=slot_for(0);
    if (slot<0 || p->create.w<1 || p->create.w>MAX_WIDTH || p->create.h<1 ||
        p->create.h>MAX_HEIGHT || p->create.icon<0 || p->create.icon>=ICON_COUNT) goto reject;
    int width=clamp_i(p->create.w+2,220,desk.screen.w);
    int height=clamp_i(p->create.h+CAPTION+1,100,bar_box().y);
    int x=clamp_i((desk.screen.w-width)/2-94+(desk.count%5)*58,0,desk.screen.w-width);
    int y=clamp_i(42+(desk.count%6)*54,0,bar_box().y-height);
    if (!set_frame(slot,BOX(x,y,width,height))) goto reject;
    Client *w=&desk.clients[slot];
    w->pid=pid; w->icon=p->create.icon;
    snprintf(w->title,sizeof(w->title),"%s",p->create.title);
    desk.order[desk.count++]=slot;
    configure(slot,D_READY);
    focus(slot);
    return;
reject:
    display_send(pid,&(DisplayPacket){.type=D_REJECT});
}
static void maximize(int slot) {
    Client *w=&desk.clients[slot];
    Rect old=w->frame;
    Rect target=w->maximized?w->restore:BOX(0,0,desk.screen.w,bar_box().y);
    if (!set_frame(slot,target)) return;
    if (!w->maximized) w->restore=old;
    w->maximized=!w->maximized;
    configure(slot,D_RESIZE);
    paint(old); paint(target);
}
static void close_request(int slot) {
    if (slot<0) return;
    int pid=desk.clients[slot].pid;
    for (int i=0;i<WINDOW_LIMIT;i++) if (closing[i].pid==pid) return;
    for (int i=0;i<WINDOW_LIMIT;i++) if (!closing[i].pid) {
        closing[i].pid=pid; closing[i].at=uptime()+2000;
        notify(slot,(DisplayPacket){.type=D_CLOSE});
        return;
    }
}
static void launch(int icon,const char *path) {
    const char *args[]={app_paths[icon],path,NULL};
    int pid=spawn(args[0],args);
    if (pid<0) printf("%s başlatılamadı (%d)\n",app_titles[icon],pid);
}
/* Settings that survive a reboot live in one small file on the disk. */
#define SETTINGS_PATH "Ev:/.ayarlar"
static bool resolution_saved; /* only a resolution the user picked is written back */
static void save_settings(void) {
    int fd=open_flags(SETTINGS_PATH,PRIZMA_O_WRITE|PRIZMA_O_CREATE|PRIZMA_O_TRUNC);
    if (fd<0) return;
    char text[64];
    int n=snprintf(text,sizeof(text),"klavye=%s\n",desk.us?"us":"tr");
    if (resolution_saved) n+=snprintf(text+n,sizeof(text)-n,"ekran=%dx%d\n",desk.screen.w,desk.screen.h);
    write(fd,text,n);
    close(fd);
}
/* Reads Ev:/.ayarlar: "klavye=us|tr" and "ekran=WxH". */
static void read_settings(bool *us,int *w,int *h) {
    char buf[128]={0};
    *us=false; *w=*h=0;
    int fd=open(SETTINGS_PATH);
    if (fd<0) return;
    read(fd,buf,sizeof(buf)-1);
    close(fd);
    for (const char *p=buf;*p;p++) {
        if (!strncmp(p,"klavye=us",9)) *us=true;
        if (!strncmp(p,"ekran=",6)) {
            char *end;
            long x=strtol(p+6,&end,10);
            if (*end=='x') { *w=(int)x; *h=(int)strtol(end+1,NULL,10); }
        }
    }
}
static void layout(bool us) {
    if (set_layout(us?"us":"tr")<0) return;
    bool changed=desk.us!=us;
    desk.us=us;
    if (changed) save_settings();
    for (int i=0;i<WINDOW_LIMIT;i++) if (desk.clients[i].pid)
        notify(i,(DisplayPacket){.type=D_LAYOUT,.value=us});
    paint(bar_box());
}
/* Switches the screen resolution and fits every window into the new screen. Nothing is allocated
 * for the screen itself, so a failed mode switch leaves everything as it was. */
static bool set_resolution(int w,int h) {
    if (w==desk.screen.w && h==desk.screen.h) return true;
    if (w<640 || h<480 || w>MAX_WIDTH || h>MAX_HEIGHT) return false;
    struct prizma_fb_info fb;
    if (display_mode((uint32_t)w,(uint32_t)h,&fb)<0 || fb.width!=(uint32_t)w || fb.height!=(uint32_t)h ||
        fb.pitch%4 || fb.pitch/4<fb.width) return false;
    desk.screen=canvas((Color *)fb.address,w,h,fb.pitch/4);
    desk.menu=false; desk.ctx.open=false; desk.sw.open=false; desk.snap=0;
    desk.drag=desk.resize=-1;
    desk.mx=clamp_i(desk.mx,0,w-1); desk.my=clamp_i(desk.my,0,h-1);
    int area=bar_box().y;
    for (int i=0;i<WINDOW_LIMIT;i++) {
        Client *c=&desk.clients[i];
        if (!c->pid) continue;
        Rect f=c->frame;
        if (c->maximized) f=BOX(0,0,w,area);
        else {
            f.w=min_i(f.w,w); f.h=min_i(f.h,area);
            f.x=clamp_i(f.x,0,w-f.w); f.y=clamp_i(f.y,0,area-f.h);
        }
        if (f.w!=c->frame.w || f.h!=c->frame.h) { if (set_frame(i,f)) configure(i,D_RESIZE); }
        else c->frame=f;
    }
    paint(desk.screen.clip);
    return true;
}

/* Places a window in half of the screen (1 left, 2 right). Maximize handles the whole screen. */
static void snap(int slot,int side) {
    if (slot<0) return;
    Client *w=&desk.clients[slot];
    if (w->maximized) maximize(slot);
    Rect old=w->frame,target=snap_rect(side);
    if (!set_frame(slot,target)) return;
    w->restore=old;
    configure(slot,D_RESIZE);
    paint(old); paint(target);
}

/* ---- context menus ---- */
enum { CTX_DESKTOP, CTX_TITLE, CTX_TASK };
static void ctx_close(void) {
    if (!desk.ctx.open) return;
    desk.ctx.open=false;
    paint(desk.ctx.box);
}
static void ctx_open(int owner,int target,int x,int y,uint32_t count,const MenuItem *items) {
    ctx_close();
    desk.ctx.owner=owner; desk.ctx.target=target; desk.ctx.hover=-1;
    desk.ctx.count=min_i(count,MENU_ITEMS);
    memcpy(desk.ctx.items,items,desk.ctx.count*sizeof(MenuItem));
    int w=200,h=12;
    for (uint32_t i=0;i<desk.ctx.count;i++) {
        desk.ctx.items[i].id[sizeof(items->id)-1]=desk.ctx.items[i].label[sizeof(items->label)-1]=0;
        w=max_i(w,text_width(BODY,desk.ctx.items[i].label)+48);
        h+=MENU_ROW+(i && (desk.ctx.items[i].flags&MENU_SEPARATOR)?MENU_SEP:0);
    }
    x=clamp_i(x,0,desk.screen.w-w);
    y=clamp_i(y,0,max_i(0,bar_box().y-h));
    desk.ctx.box=BOX(x,y,w,h);
    desk.ctx.open=true;
    paint(desk.ctx.box);
}
static void ctx_server(int kind,int target,int x,int y) {
    MenuItem items[6];
    int n=0;
    #define ITEM(i,l,f) do { snprintf(items[n].id,sizeof(items[n].id),"%s",i); \
        snprintf(items[n].label,sizeof(items[n].label),"%s",l); items[n++].flags=(f); } while (0)
    if (kind==CTX_DESKTOP) {
        ITEM("app0","Terminal",0); ITEM("app1","Dosyalar",0); ITEM("app2","Metin düzenleyici",0);
        ITEM("app4","Ayarlar",MENU_SEPARATOR);
    } else {
        Client *w=&desk.clients[target];
        if (kind==CTX_TASK) ITEM(w->hidden?"show":"min",w->hidden?"Göster":"Küçült",0);
        else ITEM("min","Küçült",0);
        ITEM("max",w->maximized?"Önceki boyut":"Büyüt",0);
        ITEM("left","Sola yasla",0); ITEM("right","Sağa yasla",0);
        ITEM("close","Kapat",MENU_SEPARATOR);
    }
    #undef ITEM
    ctx_open(-1,target,x,y,n,items);
}
static void ctx_pick(int i) {
    const MenuItem *it=&desk.ctx.items[i];
    if (it->flags&MENU_DISABLED) return;
    char id[24];
    memcpy(id,it->id,sizeof(id));
    int owner=desk.ctx.owner,t=desk.ctx.target;
    ctx_close();
    if (owner>=0) {
        DisplayPacket p={.type=D_MENU_PICK};
        memcpy(p.id,id,sizeof(id));
        notify(owner,p);
        return;
    }
    if (!strncmp(id,"app",3)) { launch(id[3]-'0',NULL); return; }
    if (t<0 || !desk.clients[t].pid) return;
    Client *w=&desk.clients[t];
    if (!strcmp(id,"min")) { w->hidden=true; focus_visible(); paint(w->frame); }
    else if (!strcmp(id,"show")) focus(t);
    else if (!strcmp(id,"max")) maximize(t);
    else if (!strcmp(id,"left")) snap(t,1);
    else if (!strcmp(id,"right")) snap(t,2);
    else if (!strcmp(id,"close")) close_request(t);
}

/* The client released its buffer: keep the image compressed and free the pages. If memory is short, an
 * event is waiting for it, or a resize is under way, it gets its buffer back instead. */
static void fall_asleep(int slot) {
    Client *w=&desk.clients[slot];
    w->sleep=AWAKE;
    if (w->queued || w->next.shm || !pack_image(&w->packed,w->live.pixels)) { send_buffer(slot); return; }
    release(&w->live);
    w->sleep=ASLEEP;
}

static void message(int pid,const DisplayPacket *p) {
    int slot=slot_for(pid);
    if (slot<0) {
        if (p->type==D_CREATE) create(pid,p);
        return;
    }
    Client *w=&desk.clients[slot];
    switch (p->type) {
    case D_DAMAGE: {
        /* The buffer is ours, so the rectangle is checked against its real size. An old epoch
         * or an invalid rectangle is ignored; either way the ticket is acknowledged. */
        Rect r=p->damage.rect;
        Canvas c=(w->next.shm?w->next:w->live).pixels; /* empty while the client sleeps */
        if (w->sleep==DOZING) w->sleep=AWAKE; /* it kept its buffer: the damage is why it ignored D_SUSPEND */
        if (w->epoch==p->damage.epoch && r.w>0 && r.h>0 && r.x>=0 && r.y>=0 &&
            r.x<=c.w-r.w && r.y<=c.h-r.h) {
            bool adopt=w->next.shm;
            w->quiet=uptime();
            if (adopt) { release(&w->live); w->live=w->next; w->next=(Buffer){0}; }
            if (!w->hidden) paint(adopt ? BOX(w->frame.x+1,w->frame.y+CAPTION,c.w,c.h) :
                BOX(w->frame.x+1+r.x,w->frame.y+CAPTION+r.y,r.w,r.h));
        }
        notify(slot,(DisplayPacket){.type=D_ACK,.value=p->damage.ticket});
        break;
    }
    case D_RELEASE: /* the answer to D_SUSPEND: the client no longer maps or writes its buffer */
        if (w->sleep==DOZING && p->value==w->dozed) fall_asleep(slot);
        break;
    case D_RESUME:
        if (w->sleep==ASLEEP && p->value==w->dozed) wake(slot);
        break;
    case D_TITLE:
        snprintf(w->title,sizeof(w->title),"%s",p->title);
        paint(BOX(w->frame.x,w->frame.y,w->frame.w,CAPTION)); paint(bar_box()); break;
    case D_DESTROY: remove_window(slot); next_sweep=uptime()+80; break;
    case D_ACTION: {
        int i=0;
        while (i<w->action_count && strcmp(p->action.id,w->actions[i].id)) i++;
        if (i<MAX_ACTIONS) {
            memcpy(&w->actions[i],&p->action,sizeof(p->action));
            if (i==w->action_count) w->action_count++;
        }
        break;
    }
    case D_LAYOUT_SET: layout(p->value); break;
    case D_OPEN_FILE: launch(ICON_EDITOR,p->path); break;
    case D_MENU:
        if (desk.active==slot && !w->hidden)
            ctx_open(slot,slot,w->frame.x+1+p->menu.x,w->frame.y+CAPTION+p->menu.y,p->menu.count,p->menu.items);
        break;
    case D_CLIP_SET:
        desk.clip_len=min_i(p->clip.len,CLIP_MAX);
        memcpy(desk.clip,p->clip.data,desk.clip_len);
        break;
    case D_DISPLAY_SET: {
        bool ok=!p->display.w || set_resolution(p->display.w,p->display.h);
        if (ok && p->display.w) { resolution_saved=true; save_settings(); }
        notify(slot,(DisplayPacket){.type=D_DISPLAY,.display={desk.screen.w,desk.screen.h,ok}});
        break;
    }
    case D_CLIP_GET: {
        static DisplayPacket reply;
        reply.type=D_CLIP_DATA;
        reply.clip.len=desk.clip_len;
        memcpy(reply.clip.data,desk.clip,desk.clip_len);
        notify(slot,reply);
        break;
    }
    default: break;
    }
}
static void menu(bool open) {
    desk.menu=open; desk.choice=0; desk.query[0]=0;
    paint(menu_box());
}
static bool win_used;
static void switch_paint(void) { paint(switch_box()); }
static void key(const struct prizma_input_event *e) {
    if (e->keycode==PRIZMA_KEY_LWIN) {
        if (e->pressed && !win_down) win_used=false;
        /* Like other systems, the start menu opens when the key comes up without a combination. */
        if (!e->pressed && win_down && !win_used) menu(!desk.menu);
        win_down=e->pressed;
        return;
    }
    if (win_down && e->pressed) {
        win_used=true;
        int a=desk.active;
        if (e->keycode==PRIZMA_KEY_LEFT) snap(a,1);
        else if (e->keycode==PRIZMA_KEY_RIGHT) snap(a,2);
        else if (e->keycode==PRIZMA_KEY_UP && a>=0 && !desk.clients[a].maximized) maximize(a);
        else if (e->keycode==PRIZMA_KEY_DOWN && a>=0) {
            if (desk.clients[a].maximized) maximize(a);
            else { desk.clients[a].hidden=true; focus_visible(); paint(desk.clients[a].frame); }
        }
        return;
    }
    if (e->keycode==PRIZMA_KEY_TAB && (e->modifiers&PRIZMA_MOD_ALT)) {
        if (!e->pressed || !desk.count) return;
        int ids[WINDOW_LIMIT],n=switch_order(ids);
        if (!desk.sw.open) { desk.sw.open=true; desk.sw.index=n>1?1:0; }
        else desk.sw.index=(desk.sw.index+((e->modifiers&PRIZMA_MOD_SHIFT)?n-1:1))%n;
        switch_paint();
        return;
    }
    if (desk.sw.open && e->keycode==0x38 && !e->pressed) {
        int ids[WINDOW_LIMIT],n=switch_order(ids);
        Rect b=switch_box();
        desk.sw.open=false;
        paint(b);
        if (desk.sw.index<n) focus(ids[desk.sw.index]);
        return;
    }
    if (desk.ctx.open && e->pressed) {
        int n=(int)desk.ctx.count;
        if (e->keycode==PRIZMA_KEY_ESC) ctx_close();
        else if (e->keycode==PRIZMA_KEY_DOWN) { desk.ctx.hover=(desk.ctx.hover+1)%n; paint(desk.ctx.box); }
        else if (e->keycode==PRIZMA_KEY_UP) { desk.ctx.hover=(desk.ctx.hover+n-1)%n; paint(desk.ctx.box); }
        else if (e->keycode==PRIZMA_KEY_ENTER && desk.ctx.hover>=0) ctx_pick(desk.ctx.hover);
        return;
    }
    if (e->keycode==PRIZMA_KEY_F4 && (e->modifiers&PRIZMA_MOD_ALT)) {
        if (e->pressed) close_request(desk.active);
        return;
    }
    if (desk.menu) {
        if (!e->pressed) return;
        int ids[ICON_COUNT],n=menu_apps(ids);
        switch (e->keycode) {
        case PRIZMA_KEY_ESC: menu(false); return;
        case PRIZMA_KEY_UP: desk.choice=max_i(0,desk.choice-1); break;
        case PRIZMA_KEY_DOWN: desk.choice=clamp_i(desk.choice+1,0,n-1); break;
        case PRIZMA_KEY_ENTER:
            if (desk.choice<n) { launch(ids[desk.choice],NULL); menu(false); }
            return;
        case PRIZMA_KEY_BACKSPACE: utf8_pop(desk.query); desk.choice=0; break;
        default:
            if ((unsigned char)e->text[0]>=32 && strlen(e->text)+strlen(desk.query)<sizeof(desk.query))
                memcpy(desk.query+strlen(desk.query),e->text,strlen(e->text)+1);
            desk.choice=0;
        }
        paint(menu_box());
    } else if (desk.active>=0) {
        Client *w=&desk.clients[desk.active];
        if ((e->modifiers&PRIZMA_MOD_ALT) && e->keycode>=2 && e->keycode<=10 &&
            (int)e->keycode-2<w->action_count) {
            if (e->pressed) {
                DisplayPacket p={.type=D_INVOKE};
                memcpy(p.id,w->actions[e->keycode-2].id,sizeof(p.id));
                notify(desk.active,p);
            }
        } else notify(desk.active,(DisplayPacket){.type=D_KEY,.key=*e});
    }
}
static int hit(int x,int y) {
    for (int i=desk.count-1;i>=0;i--) {
        int id=desk.order[i];
        if (!desk.clients[id].hidden && contains(desk.clients[id].frame,x,y)) return id;
    }
    return -1;
}
int hovered_control(int x,int y) {
    if ((desk.menu && contains(menu_box(),x,y)) || contains(bar_box(),x,y)) return -1;
    int slot=hit(x,y);
    if (slot<0) return -1;
    for (int j=0;j<3;j++) if (contains(control_box(desk.clients[slot].frame,j),x,y)) return 3*slot+j;
    return -1;
}
static void mouse(const struct prizma_input_event *e) {
    int ox=desk.mx,oy=desk.my,old_ctl=hovered_control(ox,oy);
    if (e->absolute) {
        desk.mx=clamp_i(e->x,0,desk.screen.w-1);
        desk.my=clamp_i(e->y,0,desk.screen.h-1);
    } else {
        desk.mx=clamp_i(ox+clamp_i(e->dx,-MAX_WIDTH,MAX_WIDTH),0,desk.screen.w-1);
        desk.my=clamp_i(oy+clamp_i(e->dy,-MAX_HEIGHT,MAX_HEIGHT),0,desk.screen.h-1);
    }
    int x=desk.mx,y=desk.my,ctl=hovered_control(x,y);
    unsigned changed=desk.buttons^e->buttons;
    bool down=changed&e->buttons&1;
    desk.buttons=e->buttons;
    if (old_ctl!=ctl) {
        if (old_ctl>=0) paint(control_box(desk.clients[old_ctl/3].frame,old_ctl%3));
        if (ctl>=0) paint(control_box(desk.clients[ctl/3].frame,ctl%3));
    }
    if (x!=ox || y!=oy) { paint(cursor_box(ox,oy)); paint(cursor_box(x,y)); }
    bool rdown=changed&e->buttons&PRIZMA_MOUSE_RIGHT;
    if (desk.ctx.open) {
        Rect m=desk.ctx.box;
        if (contains(m,x,y)) {
            int hover=-1;
            for (uint32_t i=0;i<desk.ctx.count;i++) if (contains(ctx_item_box(i),x,y)) hover=i;
            if (hover!=desk.ctx.hover) { desk.ctx.hover=hover; paint(m); }
            if ((down || rdown) && hover>=0) ctx_pick(hover);
            return;
        }
        if (!down && !rdown) return;
        ctx_close();
        if (!rdown) return; /* a left click outside only closes the menu */
    }
    if (desk.resize>=0) {
        Client *w=&desk.clients[desk.resize];
        Rect old=desk.resize_rect,r=w->frame;
        if (desk.grab_x) r.w=clamp_i(x-r.x+desk.grab_x,320,desk.screen.w-r.x);
        if (desk.grab_y) r.h=clamp_i(y-r.y+desk.grab_y,180,bar_box().y-r.y);
        if (r.w!=old.w || r.h!=old.h) { desk.resize_rect=r; paint(old); paint(r); }
        if (!(e->buttons&1)) {
            int slot=desk.resize;
            desk.resize=-1;
            Rect before=w->frame;
            if ((r.w!=before.w || r.h!=before.h) && set_frame(slot,r)) configure(slot,D_RESIZE);
            paint(before); paint(r); paint(old);
        }
        return;
    }
    if (desk.drag>=0) {
        Client *w=&desk.clients[desk.drag];
        Rect old=w->frame;
        w->frame.x=clamp_i(x-desk.grab_x,0,desk.screen.w-old.w);
        w->frame.y=clamp_i(y-desk.grab_y,0,bar_box().y-old.h);
        if (old.x!=w->frame.x || old.y!=w->frame.y) { paint(old); paint(w->frame); }
        /* Dragging against a screen edge offers to fill that half (or the whole screen at the top). */
        int s=x<=0?1:x>=desk.screen.w-1?2:y<=0?3:0;
        if (s!=desk.snap) {
            if (desk.snap) paint(snap_rect(desk.snap));
            desk.snap=s;
            if (s) paint(snap_rect(s));
        }
        if (!(e->buttons&1)) {
            int slot=desk.drag;
            desk.drag=-1;
            if (desk.snap) {
                int side=desk.snap;
                paint(snap_rect(side));
                desk.snap=0;
                if (side==3) maximize(slot); else snap(slot,side);
            }
        }
        return;
    }
    if (rdown && desk.capture<0) {
        if (desk.menu) menu(false);
        if (contains(bar_box(),x,y)) {
            for (int i=0;i<WINDOW_LIMIT;i++) if (desk.clients[i].pid && contains(task_box(i),x,y))
                ctx_server(CTX_TASK,i,x,bar_box().y-4-0);
            return;
        }
        int s=hit(x,y);
        if (s<0) { ctx_server(CTX_DESKTOP,-1,x,y); return; }
        if (y<desk.clients[s].frame.y+CAPTION) { focus(s); ctx_server(CTX_TITLE,s,x,y); return; }
    }
    if (desk.capture<0 && contains(bar_box(),x,y)) {
        if (!down) return;
        if (contains(BOX(10,bar_box().y+6,105,40),x,y)) { menu(!desk.menu); return; }
        if (desk.menu) menu(false);
        if (contains(BOX(desk.screen.w-143,bar_box().y+13,40,26),x,y)) { layout(!desk.us); return; }
        for (int i=0;i<WINDOW_LIMIT;i++) if (desk.clients[i].pid && contains(task_box(i),x,y)) {
            if (desk.active==i) { desk.clients[i].hidden=true; focus_visible(); paint(desk.clients[i].frame); }
            else focus(i);
            return;
        }
        return;
    }
    if (desk.menu) {
        Rect m=menu_box();
        if (contains(m,x,y)) {
            int ids[ICON_COUNT],n=menu_apps(ids);
            for (int j=0;j<n;j++) if (contains(BOX(m.x+12,m.y+92+37*j,m.w-24,36),x,y)) {
                if (down) { launch(ids[j],NULL); menu(false); }
                else if (desk.choice!=j) { desk.choice=j; paint(m); }
                break;
            }
            /* Files are written straight to the disk, so nothing is lost by powering off here. */
            if (down && contains(power_box(0),x,y)) power(PRIZMA_POWER_REBOOT);
            if (down && contains(power_box(1),x,y)) power(PRIZMA_POWER_OFF);
            return;
        }
        if (!down) return;
        menu(false);
    }
    int slot=desk.capture>=0?desk.capture:hit(x,y);
    if (slot<0) { if (down) focus(-1); return; }
    Client *w=&desk.clients[slot];
    Rect f=w->frame;
    if (down) focus(slot);
    if (down && desk.capture<0 && !w->maximized && (x>=f.x+f.w-8 || y>=f.y+f.h-8)) {
        desk.resize=slot;
        desk.resize_rect=f;
        desk.grab_x=x>=f.x+f.w-8 ? f.x+f.w-x : 0;  /* reused: distance to the edge being dragged */
        desk.grab_y=y>=f.y+f.h-8 ? f.y+f.h-y : 0;
        return;
    }
    if (desk.capture<0 && y<f.y+CAPTION) {
        if (!down) return;
        if (contains(control_box(f,0),x,y)) { w->hidden=true; focus_visible(); paint(f); }
        else if (contains(control_box(f,1),x,y)) maximize(slot);
        else if (contains(control_box(f,2),x,y)) close_request(slot);
        else {
            int64_t now=uptime();
            if (slot==last_title && now-last_press<450 && x-last_x<=4 && last_x-x<=4 &&
                y-last_y<=4 && last_y-y<=4) { maximize(slot); last_title=-1; }
            else {
                last_title=slot; last_press=now; last_x=x; last_y=y;
                if (!w->maximized) { desk.drag=slot; desk.grab_x=x-f.x; desk.grab_y=y-f.y; }
            }
        }
        return;
    }
    if (down) desk.capture=slot;
    notify(slot,(DisplayPacket){.type=D_MOUSE,.mouse={x-f.x-1,y-f.y-CAPTION,
        clamp_i(e->wheel,-120,120),e->buttons,changed}});
    if (!e->buttons) desk.capture=-1;
}

static void sweep(int64_t now) {
    int n;
    do {
        if (!proc_capacity) proc_capacity=64;
        void *p=realloc(processes,proc_capacity*sizeof(*processes));
        if (!p) return;
        processes=p;
        n=proclist(processes,proc_capacity);
        if (n<0) return;
        if ((size_t)n<proc_capacity) break;
        proc_capacity*=2;
    } while (proc_capacity<=65536);
    if ((size_t)n>=proc_capacity) return;
    for (int i=0;i<WINDOW_LIMIT;i++) if (closing[i].pid) {
        int pid=closing[i].pid,j=0;
        while (j<n && processes[j].pid!=(unsigned)pid) j++;
        if (j==n || processes[j].state==PRIZMA_PROC_ZOMBIE) closing[i].pid=0;
        else if (now>=closing[i].at) {
            kill(pid); closing[i].pid=0;
        }
    }
    int self=getpid();
    for (int i=0;i<n;i++) if (processes[i].ppid==(unsigned)self && processes[i].state==PRIZMA_PROC_ZOMBIE) {
        int status;
        waitpid(processes[i].pid,&status);
    }
    for (int slot=0;slot<WINDOW_LIMIT;slot++) {
        int pid=desk.clients[slot].pid,j=0;
        if (!pid) continue;
        while (j<n && processes[j].pid!=(unsigned)pid) j++;
        if (j==n || processes[j].state==PRIZMA_PROC_ZOMBIE) remove_window(slot);
    }
}
static int64_t timers(void) {
    int64_t now=uptime(),retry=now+60000;
    if (now>=next_clock) {
        struct prizma_time t;
        if (!wall_time(&t)) {
            snprintf(desk.clock,sizeof(desk.clock),"%02u:%02u",t.hour,t.minute);
            snprintf(desk.date,sizeof(desk.date),"%02u.%02u.%04u",t.day,t.month,t.year);
            next_clock=now+1000*(60-min_i(t.second,59));
            paint(BOX(desk.screen.w-99,bar_box().y,99,BAR));
        } else next_clock=now+60000;
    }
    for (int i=0;i<WINDOW_LIMIT;i++) {
        if (closing[i].pid && now>=closing[i].at) next_sweep=0;
        if (closing[i].pid && closing[i].at<retry) retry=closing[i].at;
        Client *w=&desk.clients[i];
        if (w->disconnected) { remove_window(i); continue; }
        while (w->queued && w->sleep!=DOZING) {
            int rc=display_send(w->pid,w->queue);
            if (rc==-PRIZMA_ESRCH) { remove_window(i); break; }
            if (rc<0) {
                if (now+10<retry) retry=now+10;
                break;
            }
            memmove(w->queue,w->queue+1,--w->queued*sizeof(w->queue[0]));
        }
        /* A quiet window with a buffer is asked to give it up. A resize in progress keeps its buffers. */
        if (w->sleep!=AWAKE || !w->live.shm || w->next.shm) continue;
        int64_t due=w->quiet+(w->hidden?MINIMIZED_MS:IDLE_MS);
        if (now<due) { if (due<retry) retry=due; continue; }
        DisplayPacket ask={.type=D_SUSPEND,.value=w->epoch};
        int rc=w->queued ? -PRIZMA_EAGAIN : display_send(w->pid,&ask);
        if (!rc) { w->dozed=w->epoch; w->sleep=DOZING; }
        else if (rc==-PRIZMA_ESRCH) remove_window(i);
        else if (now+10<retry) retry=now+10;
    }
    if (now>=next_sweep) { sweep(now); next_sweep=now+60000; }
    if (next_sweep<retry) retry=next_sweep;
    if (next_clock<retry) retry=next_clock;
    return retry>now ? retry-now : 0;
}
int main(void) {
    struct prizma_fb_info fb;
    if (!fonts_load() || fb_map(&fb)<0 || !fb.address || fb.bpp!=32 ||
        fb.width<320 || fb.width>MAX_WIDTH || fb.height<360 || fb.height>MAX_HEIGHT ||
        fb.pitch%4 || fb.pitch/4<fb.width || fb.pitch/4>INT_MAX/fb.height) return 1;
    desk.screen=canvas((Color *)fb.address,fb.width,fb.height,fb.pitch/4);
    if (service_register("display")<0 || set_layout("tr")<0) return 1;
    bool us; int want_w,want_h;
    read_settings(&us,&want_w,&want_h);
    if (us && !set_layout("us")) desk.us=true;
    desk.active=desk.drag=desk.capture=desk.resize=-1;
    desk.mx=fb.width/2; desk.my=fb.height/2;
    if (want_w && set_resolution(want_w,want_h)) resolution_saved=true;
    paint(desk.screen.clip);
    for (;;) {
        struct prizma_msg raw;
        /* Drain every queued event first, then draw once. */
        int64_t wait=timers();
        int rc=msg_recv(&raw,paint_pending()?0:wait);
        if (rc==-PRIZMA_ETIMEDOUT) { paint_flush(); continue; }
        if (rc<0) return 1;
        if (!raw.sender && raw.len==sizeof(struct prizma_input_event)) {
            struct prizma_input_event e;
            memcpy(&e,raw.data,sizeof(e));
            if (e.type==PRIZMA_INPUT_KEY) { e.text[sizeof(e.text)-1]=0; key(&e); }
            if (e.type==PRIZMA_INPUT_MOUSE) mouse(&e);
        } else if (raw.sender>1 && raw.sender<=INT_MAX) {
            DisplayPacket p;
            if (display_decode(&raw,&p)) message(raw.sender,&p);
        }
    }
}
