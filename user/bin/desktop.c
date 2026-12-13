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

/* Preserve reliable control messages across a full receiver queue. Never block the compositor. */
static void notify(int slot,DisplayPacket p) {
    Client *w=&desk.clients[slot];
    if (w->disconnected) return;
    if (!w->queued) {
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
static void remove_window(int slot) {
    Client *w=&desk.clients[slot];
    Rect old=w->frame;
    shm_unmap(w->shm);
    free(w->image.pixels);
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
static bool set_frame(int slot,Rect frame) {
    Client *w=&desk.clients[slot];
    int width=frame.w-2,height=frame.h-CAPTION-1;
    Color *pixels=malloc((size_t)width*height*sizeof(Color));
    if (!pixels) return false;
    Canvas image=canvas(pixels,width,height,width);
    fill(image,image.clip,WHITE);
    if (w->image.pixels) blit(image,0,0,w->image,w->image.clip);
    free(w->image.pixels);
    w->image=image;
    w->frame=frame;
    w->epoch=++next_epoch;
    return true;
}
static void configure(int slot,int type) {
    Client *w=&desk.clients[slot];
    notify(slot,(DisplayPacket){.type=type,.size={w->epoch,w->image.w,w->image.h,w->maximized,desk.us}});
}
static bool available_shm(int id) {
    if (id<=0) return false;
    for (int i=0;i<WINDOW_LIMIT;i++) if (desk.clients[i].shm==id) return false;
    return true;
}
static void create(int pid,const DisplayPacket *p) {
    int slot=slot_for(0);
    if (slot<0 || p->create.w<1 || p->create.w>MAX_WIDTH || p->create.h<1 ||
        p->create.h>MAX_HEIGHT || p->create.shm<=0 ||
        p->create.icon<0 || p->create.icon>=ICON_COUNT) goto reject;
    if (!available_shm(p->create.shm)) goto reject;
    int width=clamp_i(p->create.w+2,220,desk.back.w);
    int height=clamp_i(p->create.h+CAPTION+1,100,bar_box().y);
    int x=clamp_i((desk.back.w-width)/2-94+(desk.count%5)*58,0,desk.back.w-width);
    int y=clamp_i(42+(desk.count%6)*54,0,bar_box().y-height);
    intptr_t addr=shm_map(p->create.shm);
    if (addr<=0) goto reject;
    if (!set_frame(slot,BOX(x,y,width,height))) { shm_unmap(p->create.shm); goto reject; }
    Client *w=&desk.clients[slot];
    w->pid=pid; w->page=(const Color *)addr; w->shm=p->create.shm; w->icon=p->create.icon;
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
    Rect target=w->maximized?w->restore:BOX(0,0,desk.back.w,bar_box().y);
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
#define SETTINGS_PATH "/home/.ayarlar"
static void save_settings(void) {
    int fd=open_flags(SETTINGS_PATH,PRIZMA_O_WRITE|PRIZMA_O_CREATE|PRIZMA_O_TRUNC);
    if (fd<0) return;
    const char *line=desk.us?"klavye=us\n":"klavye=tr\n";
    write(fd,line,strlen(line));
    close(fd);
}
static bool saved_layout_us(void) {
    char buf[64]={0};
    int fd=open(SETTINGS_PATH);
    if (fd<0) return false;
    read(fd,buf,sizeof(buf)-1);
    close(fd);
    for (const char *p=buf;*p;p++) if (!strncmp(p,"klavye=us",9)) return true;
    return false;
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
    x=clamp_i(x,0,desk.back.w-w);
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

static void message(int pid,const DisplayPacket *p) {
    int slot=slot_for(pid);
    if (slot<0) {
        if (p->type==D_CREATE) create(pid,p);
        return;
    }
    Client *w=&desk.clients[slot];
    switch (p->type) {
    case D_DAMAGE: {
        Rect r=p->damage.rect;
        if (w->epoch==p->damage.epoch && r.w>0 && r.w<=TILE && r.h>0 && r.h<=TILE &&
            r.x>=0 && r.x<=w->image.w-r.w && r.y>=0 && r.y<=w->image.h-r.h) {
            if (p->damage.shm!=w->shm) {
                intptr_t addr=available_shm(p->damage.shm)?shm_map(p->damage.shm):-1;
                if (addr<=0) {
                    notify(slot,(DisplayPacket){.type=D_ACK,.value=p->damage.ticket});
                    break;
                }
                shm_unmap(w->shm);
                w->shm=p->damage.shm; w->page=(const Color *)addr;
            }
            Canvas tile=canvas((Color *)w->page,r.w,r.h,r.w);
            blit(w->image,r.x,r.y,tile,tile.clip);
            if (!w->hidden) paint(BOX(w->frame.x+1+r.x,w->frame.y+CAPTION+r.y,r.w,r.h));
        }
        notify(slot,(DisplayPacket){.type=D_ACK,.value=p->damage.ticket});
        break;
    }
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
        desk.mx=clamp_i(e->x,0,desk.back.w-1);
        desk.my=clamp_i(e->y,0,desk.back.h-1);
    } else {
        desk.mx=clamp_i(ox+clamp_i(e->dx,-MAX_WIDTH,MAX_WIDTH),0,desk.back.w-1);
        desk.my=clamp_i(oy+clamp_i(e->dy,-MAX_HEIGHT,MAX_HEIGHT),0,desk.back.h-1);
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
        if (desk.grab_x) r.w=clamp_i(x-r.x+desk.grab_x,320,desk.back.w-r.x);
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
        w->frame.x=clamp_i(x-desk.grab_x,0,desk.back.w-old.w);
        w->frame.y=clamp_i(y-desk.grab_y,0,bar_box().y-old.h);
        if (old.x!=w->frame.x || old.y!=w->frame.y) { paint(old); paint(w->frame); }
        /* Dragging against a screen edge offers to fill that half (or the whole screen at the top). */
        int s=x<=0?1:x>=desk.back.w-1?2:y<=0?3:0;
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
        if (contains(BOX(desk.back.w-143,bar_box().y+13,40,26),x,y)) { layout(!desk.us); return; }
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
            paint(BOX(desk.back.w-99,bar_box().y,99,BAR));
        } else next_clock=now+60000;
    }
    for (int i=0;i<WINDOW_LIMIT;i++) {
        if (closing[i].pid && now>=closing[i].at) next_sweep=0;
        if (closing[i].pid && closing[i].at<retry) retry=closing[i].at;
        Client *w=&desk.clients[i];
        if (w->disconnected) { remove_window(i); continue; }
        while (w->queued) {
            int rc=display_send(w->pid,w->queue);
            if (rc==-PRIZMA_ESRCH) { remove_window(i); break; }
            if (rc<0) {
                if (now+10<retry) retry=now+10;
                break;
            }
            memmove(w->queue,w->queue+1,--w->queued*sizeof(w->queue[0]));
        }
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
    desk.back=canvas(malloc((size_t)fb.width*fb.height*4),fb.width,fb.height,fb.width);
    if (!desk.back.pixels || service_register("display")<0 || set_layout("tr")<0) return 1;
    if (saved_layout_us() && !set_layout("us")) desk.us=true;
    desk.active=desk.drag=desk.capture=desk.resize=-1;
    desk.mx=fb.width/2; desk.my=fb.height/2;
    paint(desk.back.clip);
    for (;;) {
        struct prizma_msg raw;
        int rc=msg_recv(&raw,timers());
        if (rc==-PRIZMA_ETIMEDOUT) continue;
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
