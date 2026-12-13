#include <gui.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

void window_send(Window *w, const DisplayPacket *p) {
    int rc;
    do {
        rc = display_send(w->server,p);
        if (rc == -PRIZMA_EAGAIN) sleep(1);
    } while (rc == -PRIZMA_EAGAIN);
    if (rc < 0) exit(1);
}

/* Maps the buffer the desktop made for the new geometry and drops the old one. The desktop frees
 * a buffer that was replaced before the client drew into it, so a vanished ID is not an error:
 * a newer D_RESIZE is already queued behind this one. */
static bool resize(Window *w, const DisplayPacket *p) {
    int width = p->size.w, height = p->size.h;
    if (width <= 0 || height <= 0 || width > MAX_WIDTH || height > MAX_HEIGHT || p->size.shm <= 0) return false;
    intptr_t addr = shm_map(p->size.shm);
    if (addr == -PRIZMA_ENOENT) return true;
    if (addr <= 0) return false;
    if (w->shm) shm_unmap(w->shm);
    w->shm = p->size.shm;
    w->surface = canvas((Color *)addr,width,height,width);
    /* Fresh memory is black. Anything the app leaves undrawn should look like an empty window. */
    fill(w->surface,w->surface.clip,WHITE);
    w->epoch = p->size.epoch;
    w->suspended = false;
    w->dirty = BOX(0,0,0,0);
    w->us = p->size.us;
    return true;
}

/* The desktop released the buffer (D_SUSPEND) because nothing changed for a while. Not while
 * damage is unacknowledged: the desktop sees it and keeps the buffer. */
static void suspend(Window *w, uint32_t epoch) {
    if (w->suspended || !w->shm || epoch != w->epoch || w->pending || w->dirty.w) return;
    shm_unmap(w->shm);
    w->shm = 0;
    w->surface.pixels = NULL;
    w->suspended = true;
    window_send(w,&(DisplayPacket){.type=D_RELEASE,.value=epoch});
}

/* Maps the buffer the desktop made again (D_BUFFER). It already holds the window's image. */
static bool restore(Window *w, const DisplayPacket *p) {
    if (!w->suspended) return true;
    if (p->size.epoch != w->epoch || p->size.w != w->surface.w || p->size.h != w->surface.h || p->size.shm <= 0)
        return false;
    intptr_t addr = shm_map(p->size.shm);
    if (addr <= 0) return false;
    w->shm = p->size.shm;
    w->surface.pixels = (Color *)addr;
    w->suspended = false;
    w->us = p->size.us;
    return true;
}

/* Asks for the buffer after a suspend. Between D_RELEASE and the answer the desktop sends nothing
 * but D_BUFFER (it brings the buffer back before any event or resize), so waiting here cannot
 * swallow events. */
static bool wake(Window *w) {
    window_send(w,&(DisplayPacket){.type=D_RESUME,.value=w->epoch});
    int64_t end = uptime()+5000;
    struct prizma_msg raw;
    DisplayPacket p;
    while (w->suspended) {
        int64_t left = end-uptime();
        if (left <= 0 || msg_recv(&raw,left)) return false;
        if (raw.sender == (unsigned)w->server && display_decode(&raw,&p) && p.type == D_BUFFER && !restore(w,&p))
            return false;
    }
    return true;
}

bool window_create(Window *w, const char *title, int width, int height, enum AppIcon icon) {
    memset(w,0,sizeof(*w));
    w->server = service_lookup("display");
    if (w->server <= 0 || !fonts_load()) return false;
    if (width<=0 || height<=0 || width>MAX_WIDTH || height>MAX_HEIGHT) return false;
    DisplayPacket p = {.type=D_CREATE,.create={width,height,icon,""}};
    snprintf(p.create.title,sizeof(p.create.title),"%s",title);
    window_send(w,&p);
    int64_t end = uptime()+5000;
    struct prizma_msg raw;
    while (uptime() < end && !msg_recv(&raw,max_i(0,(int)(end-uptime())))) {
        if (raw.sender != (uint32_t)w->server || !display_decode(&raw,&p)) continue;
        if (p.type == D_REJECT) break;
        if (p.type == D_READY) return resize(w,&p) && w->shm;
    }
    return false;
}

/* The one way to reach the pixels: a suspended window gets its buffer back here, when the app is about
 * to draw, not when an event arrives. */
Canvas window_buffer(Window *w) {
    if (w->suspended && !wake(w)) exit(1);
    return w->surface;
}

/* One rectangle in flight at a time. Whatever is drawn meanwhile accumulates in w->dirty and goes
 * out in a single packet once the desktop has acknowledged the previous one. */
static void upload(Window *w) {
    if (w->pending || !w->dirty.w) return;
    DisplayPacket p = {.type=D_DAMAGE,.damage={w->epoch,++w->ticket,w->dirty}};
    w->dirty = BOX(0,0,0,0);
    window_send(w,&p);
    w->pending = true;
}

void window_present(Window *w, Rect damage) {
    Rect r = intersection(damage,w->surface.clip);
    /* Nothing was drawn since the buffer was released, and the desktop still has the image. */
    if (!r.w || !r.h || w->suspended) return;
    if (w->dirty.w) {
        int x = min_i(w->dirty.x,r.x), y = min_i(w->dirty.y,r.y);
        int right = max_i(w->dirty.x+w->dirty.w,r.x+r.w), bottom = max_i(w->dirty.y+w->dirty.h,r.y+r.h);
        r = BOX(x,y,right-x,bottom-y);
    }
    w->dirty = r;
    upload(w);
}

void window_destroy(Window *w) {
    window_send(w,&(DisplayPacket){.type=D_DESTROY});
    if (w->shm) shm_unmap(w->shm);
}

int window_next(Window *w, GuiEvent *e, int timeout) {
    int64_t deadline = uptime()+timeout;
    for (;;) {
        int64_t left = deadline-uptime();
        int rc = msg_recv(&e->raw,timeout < 0 ? -1 : left > 0 ? left : 0);
        if (rc) return rc == -PRIZMA_ETIMEDOUT ? 0 : -1;
        e->p.type = 0;
        if (e->raw.sender != (unsigned)w->server) return 1;
        if (!display_decode(&e->raw,&e->p)) continue;
        if (e->p.type == D_ACK) {
            if (w->pending && e->p.value == w->ticket) {
                w->pending = false;
                upload(w);
            }
        } else if (e->p.type == D_SUSPEND) suspend(w,e->p.value);
        else if (e->p.type == D_BUFFER) {
            if (!restore(w,&e->p)) return -1;
        } else {
            if (e->p.type == D_RESIZE && !resize(w,&e->p)) return -1;
            if (e->p.type == D_LAYOUT) w->us = e->p.value;
            if (e->p.type == D_FOCUS || e->p.type == D_BLUR) w->focused = e->p.type == D_FOCUS;
            return 1;
        }
        if (timeout >= 0 && uptime() >= deadline) return 0;
    }
}

void window_action(Window *w, const char *id, const char *label_text) {
    DisplayPacket p = {.type=D_ACTION};
    snprintf(p.action.id,sizeof(p.action.id),"%s",id);
    snprintf(p.action.label,sizeof(p.action.label),"%s",label_text);
    window_send(w,&p);
}

bool invoked(const GuiEvent *e, const char *id) {
    return e->p.type == D_INVOKE && !strcmp(e->p.id,id);
}
bool clicked(const GuiEvent *e, Rect r) {
    return e->p.type == D_MOUSE && (e->p.mouse.changed & e->p.mouse.buttons & 1) &&
           contains(r,e->p.mouse.x,e->p.mouse.y);
}
bool keydown(const GuiEvent *e,int code) {
    return e->p.type == D_KEY && e->p.key.pressed && e->p.key.keycode == (unsigned)code;
}

void menu_begin(Menu *m) {
    memset(m,0,sizeof(*m));
    m->p.type = D_MENU;
}
void menu_add(Menu *m, const char *id, const char *label, uint32_t flags) {
    if (m->p.menu.count >= MENU_ITEMS) return;
    MenuItem *it = &m->p.menu.items[m->p.menu.count++];
    snprintf(it->id,sizeof(it->id),"%s",id);
    snprintf(it->label,sizeof(it->label),"%s",label);
    it->flags = flags;
}
void menu_show(Window *w, Menu *m, int x, int y) {
    if (!m->p.menu.count) return;
    m->p.menu.x = x;
    m->p.menu.y = y;
    window_send(w,&m->p);
}
bool picked(const GuiEvent *e, const char *id) {
    return e->p.type == D_MENU_PICK && !strcmp(e->p.id,id);
}
bool right_clicked(const GuiEvent *e, Rect box) {
    return e->p.type == D_MOUSE && (e->p.mouse.changed & e->p.mouse.buttons & PRIZMA_MOUSE_RIGHT) &&
           contains(box,e->p.mouse.x,e->p.mouse.y);
}
void clipboard_set(Window *w, const char *text, size_t len) {
    static DisplayPacket p;
    p.type = D_CLIP_SET;
    p.clip.len = (uint32_t)min_i((int)len,CLIP_MAX);
    memcpy(p.clip.data,text,p.clip.len);
    window_send(w,&p);
}
void clipboard_get(Window *w) {
    window_send(w,&(DisplayPacket){.type=D_CLIP_GET});
}
bool clipboard_text(const GuiEvent *e, const char **text, size_t *len) {
    if (e->p.type != D_CLIP_DATA) return false;
    *text = e->p.clip.data;
    *len = e->p.clip.len;
    return true;
}
