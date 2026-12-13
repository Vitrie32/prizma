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

static bool allocate_surface(Window *w, size_t pixels) {
    int id = shm_create((TILE*TILE+pixels)*sizeof(Color));
    if (id <= 0) return false;
    intptr_t addr = shm_map(id);
    if (addr <= 0) return false;
    int old = w->shm;
    if (old) shm_unmap(old);
    w->shm=id; w->page=(Color *)addr; w->capacity=pixels;
    return true;
}

static bool resize(Window *w, const DisplayPacket *p) {
    int width = p->size.w, height = p->size.h;
    if (width <= 0 || height <= 0 || width > MAX_WIDTH || height > MAX_HEIGHT) return false;
    size_t pixels=(size_t)width*height;
    if (pixels>w->capacity && !allocate_surface(w,pixels)) return false;
    Color *saved=realloc(w->previous.pixels,pixels*sizeof(Color));
    if (!saved) return false;
    w->previous=canvas(saved,width,height,width);
    w->surface=canvas(w->page+TILE*TILE,width,height,width);
    w->epoch = p->size.epoch;
    w->tiles = ((width+31)/32)*((height+31)/32);
    w->cursor = 0;
    memset(w->dirty,0,w->tiles);
    memset(w->valid,0,w->tiles);
    w->us = p->size.us;
    return true;
}

bool window_create(Window *w, const char *title, int width, int height, enum AppIcon icon) {
    memset(w,0,sizeof(*w));
    w->server = service_lookup("display");
    if (w->server <= 0 || !fonts_load()) return false;
    if (width<=0 || height<=0 || width>MAX_WIDTH || height>MAX_HEIGHT ||
        !allocate_surface(w,(size_t)width*height)) return false;
    DisplayPacket p = {.type=D_CREATE,.create={w->shm,width,height,icon,""}};
    snprintf(p.create.title,sizeof(p.create.title),"%s",title);
    window_send(w,&p);
    int64_t end = uptime()+5000;
    struct prizma_msg raw;
    while (uptime() < end && !msg_recv(&raw,max_i(0,(int)(end-uptime())))) {
        if (raw.sender != (uint32_t)w->server || !display_decode(&raw,&p)) continue;
        if (p.type == D_REJECT) break;
        if (p.type == D_READY) return resize(w,&p);
    }
    return false;
}

Canvas window_buffer(Window *w) { return w->surface; }

static void upload(Window *w) {
    if (w->pending) return;
    for (int n = 0; n < w->tiles; n++) {
        int index = w->cursor++;
        if (w->cursor == w->tiles) w->cursor = 0;
        if (!w->dirty[index]) continue;
        w->dirty[index] = 0;
        int cols = (w->surface.w+31)/32;
        Rect r = intersection(w->surface.clip,BOX(index%cols*TILE,index/cols*TILE,TILE,TILE));
        bool different=!w->valid[index];
        for (int y=r.y; !different && y<r.y+r.h; y++)
            different=memcmp(w->surface.pixels+y*w->surface.stride+r.x,
                             w->previous.pixels+y*w->previous.stride+r.x,r.w*sizeof(Color))!=0;
        if (!different) continue;
        blit(w->previous,r.x,r.y,w->surface,r);
        w->valid[index]=1;
        blit(canvas(w->page,r.w,r.h,r.w),0,0,w->surface,r);
        DisplayPacket p = {.type=D_DAMAGE,.damage={w->epoch,++w->ticket,w->shm,r}};
        window_send(w,&p);
        w->pending = true;
        return;
    }
}

void window_present(Window *w, Rect damage) {
    Rect r = intersection(damage,w->surface.clip);
    if (!r.w || !r.h) return;
    int cols = (w->surface.w+31)/32;
    for (int y = r.y/TILE; y <= (r.y+r.h-1)/TILE; y++)
        for (int x = r.x/TILE; x <= (r.x+r.w-1)/TILE; x++) w->dirty[y*cols+x] = 1;
    upload(w);
}

void window_destroy(Window *w) {
    window_send(w,&(DisplayPacket){.type=D_DESTROY});
    shm_unmap(w->shm);
    free(w->previous.pixels);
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
