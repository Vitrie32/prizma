#include <display_proto.h>
#include <prizma.h>
#include <string.h>

#define WIRE(member) (offsetof(DisplayPacket, member)+sizeof(((DisplayPacket *)0)->member))
size_t display_size(uint32_t type) {
    switch (type) {
    case D_CREATE: return WIRE(create);
    case D_TITLE: return WIRE(title);
    case D_DAMAGE: return WIRE(damage);
    case D_ACTION: return WIRE(action);
    case D_OPEN_FILE: return WIRE(path);
    case D_READY: case D_RESIZE: return WIRE(size);
    case D_LAYOUT_SET: case D_LAYOUT: case D_ACK: return WIRE(value);
    case D_KEY: return WIRE(key);
    case D_MOUSE: return WIRE(mouse);
    case D_INVOKE: return WIRE(id);
    case D_FOCUS: case D_BLUR: case D_CLOSE: case D_DESTROY: case D_REJECT: return 4;
    default: return 0;
    }
}

static bool terminated(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) if (!s[i]) return true;
    return false;
}

bool display_decode(const struct prizma_msg *raw, DisplayPacket *p) {
    if (raw->len < 4 || raw->len > sizeof(*p)) return false;
    memcpy(&p->type,raw->data,4);
    if (display_size(p->type) != raw->len) return false;
    memcpy(p,raw->data,raw->len);
    switch (p->type) {
    case D_CREATE: return terminated(p->create.title,sizeof(p->create.title));
    case D_TITLE: return terminated(p->title,sizeof(p->title));
    case D_ACTION: return p->action.id[0] && p->action.label[0] &&
        terminated(p->action.id,sizeof(p->action.id)) && terminated(p->action.label,sizeof(p->action.label));
    case D_INVOKE: return terminated(p->id,sizeof(p->id));
    case D_OPEN_FILE: return p->path[0] == '/' && terminated(p->path,sizeof(p->path));
    case D_KEY: return terminated(p->key.text,sizeof(p->key.text));
    case D_LAYOUT_SET: case D_LAYOUT: return p->value <= 1;
    default: return true;
    }
}

int display_send(int pid, const DisplayPacket *p) {
    size_t n = display_size(p->type);
    return n ? msg_send(pid,p,n) : -PRIZMA_EINVAL;
}
