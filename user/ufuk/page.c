/* A Page ties the parts together: document, style sheets, images, layout; plus the form logic
 * (control values, submission) and the blocking resource fetches. */
#include "ufuk.h"
#include "util.h"
#include <stdio.h>

enum { MAX_SHEETS = 24, MAX_IMAGES = 96, MAX_SHEET_BYTES = 1024 * 1024, MAX_IMAGE_BYTES = 12 * 1024 * 1024 };

Page *page_new(const char *url) {
    Page *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    p->url = uf_strdup(url ? url : "");
    return p;
}

void page_free(Page *p) {
    if (!p) return;
    doc_free(p->doc);
    css_free(p->sheets);
    for (int i = 0; i < p->nrefs; i++) free(p->refs[i].url);
    free(p->refs);
    for (Image *im = p->images; im;) { Image *next = im->next; image_free(im); im = next; }
    if (p->layout.arena) { arena_free(p->layout.arena); free(p->layout.arena); }
    free(p->layout.hot);
    free(p->layout.matches);
    free(p->url);
    free(p);
}

static void sheet_append(Page *p, Sheet *s) {
    Sheet **at = &p->sheets;
    while (*at) at = &(*at)->next;
    *at = s;
}

static bool media_is_screen(const Node *n) {
    const char *m = dom_get_attr(n, "media");
    return !m || !*m || !uf_memmem_i(m, strlen(m), "print", 5) || uf_memmem_i(m, strlen(m), "screen", 6) || uf_memmem_i(m, strlen(m), "all", 3);
}

static void collect_sheets(Page *p, Node *n, int depth) {
    for (Node *c = n->first_child; c; c = c->next) {
        if (c->type != NODE_ELEMENT) continue;
        if (c->tag == TAG_STYLE && media_is_screen(c)) {
            char *css = dom_text_content(c);
            Sheet *s = css ? css_parse(css, strlen(css), 1) : NULL;
            free(css);
            if (s) sheet_append(p, s);
        } else if (c->tag == TAG_LINK && p->nrefs < MAX_SHEETS) {
            const char *rel = dom_get_attr(c, "rel"), *href = dom_get_attr(c, "href");
            if (rel && href && *href && uf_memmem_i(rel, strlen(rel), "stylesheet", 10) && !uf_memmem_i(rel, strlen(rel), "alternate", 9) &&
                media_is_screen(c)) {
                Sheet *placeholder = css_parse("", 0, 1);
                SheetRef *refs = realloc(p->refs, sizeof(SheetRef) * (size_t)(p->nrefs + 1));
                if (placeholder && refs) {
                    char url[1100];
                    url_resolve(p->doc->base_url ? p->doc->base_url : p->url, href, url, sizeof(url));
                    p->refs = refs;
                    p->refs[p->nrefs++] = (SheetRef){placeholder, uf_strdup(url)};
                    sheet_append(p, placeholder);
                } else css_free(placeholder);
            }
        }
        if (depth < 8 && c->tag != TAG_STYLE && c->tag != TAG_SCRIPT) collect_sheets(p, c, depth + 1);
    }
}

void page_set_html(Page *p, const char *data, size_t len, const char *content_type) {
    doc_free(p->doc);
    css_free(p->sheets);
    p->sheets = NULL;
    for (int i = 0; i < p->nrefs; i++) free(p->refs[i].url);
    free(p->refs);
    p->refs = NULL;
    p->nrefs = 0;
    p->has_layout = false;
    p->doc = html_parse(data, len, content_type, p->url);
    if (!p->doc) return;
    Node *base = p->doc->head ? dom_first_by_tag(p->doc->head, TAG_BASE) : NULL;
    const char *bh = base ? dom_get_attr(base, "href") : NULL;
    if (bh && *bh) {
        char url[1100];
        url_resolve(p->url, bh, url, sizeof(url));
        free(p->doc->base_url);
        p->doc->base_url = uf_strdup(url);
    }
    collect_sheets(p, p->doc->root, 0);
}

static void sheet_fill(Sheet *slot, Sheet *loaded) {
    if (slot->arena) { arena_free(slot->arena); free(slot->arena); }
    free(slot->rules);
    slot->rules = loaded->rules; slot->count = loaded->count; slot->cap = loaded->cap; slot->arena = loaded->arena;
    free(loaded);
}

void page_fetch_styles(Page *p) {
    int fetched = 0;
    for (int i = 0; i < p->nrefs && fetched < MAX_SHEETS; i++) {
        struct fetch_result r;
        if (net_fetch(p->refs[i].url, &r) < 0 || r.status != 200 || !r.body || r.length > MAX_SHEET_BYTES) { fetch_free(&r); continue; }
        fetched++;
        /* @import sheets come first, like in the cascade they stand before the importing sheet's rules. */
        char **imports = css_imports(r.body, r.length);
        for (int k = 0; imports && imports[k]; k++) {
            if (fetched < MAX_SHEETS) {
                char url[1100];
                url_resolve(p->refs[i].url, imports[k], url, sizeof(url));
                struct fetch_result ir;
                if (net_fetch(url, &ir) == 0 && ir.status == 200 && ir.body && ir.length <= MAX_SHEET_BYTES) {
                    Sheet *imp = css_parse(ir.body, ir.length, 1);
                    if (imp) {
                        Sheet **at = &p->sheets;
                        while (*at && *at != p->refs[i].sheet) at = &(*at)->next;
                        imp->next = *at;
                        *at = imp;
                    }
                    fetched++;
                }
                fetch_free(&ir);
            }
            free(imports[k]);
        }
        free(imports);
        Sheet *s = css_parse(r.body, r.length, 1);
        if (s) sheet_fill(p->refs[i].sheet, s);
        fetch_free(&r);
    }
    if (p->doc) p->doc->dirty |= DIRTY_STYLE | DIRTY_LAYOUT;
}

/* ---------------------------------------------------------------- images */

Image *page_image_for_url(Page *p, const char *url, bool create) {
    Image **at = &p->images;
    int n = 0;
    for (; *at; at = &(*at)->next, n++) if (!strcmp((*at)->url, url)) return *at;
    if (!create || n >= MAX_IMAGES) return NULL;
    Image *im = calloc(1, sizeof(*im));
    if (!im) return NULL;
    im->url = uf_strdup(url);
    *at = im;
    return im;
}

static int b64_val(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    return c == '+' || c == '-' ? 62 : c == '/' || c == '_' ? 63 : -1;
}

/* Decodes the payload of a data: URL. Returns malloc'd bytes. */
static uint8_t *data_url_bytes(const char *url, size_t *len) {
    const char *comma = strchr(url, ',');
    if (!comma) return NULL;
    bool b64 = false;
    for (const char *p = url; p < comma; p++) if (!uf_strncasecmp(p, ";base64", 7)) b64 = true;
    size_t n = strlen(comma + 1);
    uint8_t *out = malloc(n + 1);
    if (!out) return NULL;
    size_t o = 0;
    if (b64) {
        uint32_t acc = 0;
        int bits = 0;
        for (const char *p = comma + 1; *p; p++) {
            int v = b64_val((unsigned char)*p);
            if (v < 0) continue;
            acc = acc << 6 | (uint32_t)v;
            bits += 6;
            if (bits >= 8) { bits -= 8; out[o++] = (uint8_t)(acc >> bits); }
        }
    } else {
        for (const char *p = comma + 1; *p; p++) {
            if (*p == '%' && uf_hex(p[1]) >= 0 && uf_hex(p[2]) >= 0) { out[o++] = (uint8_t)(uf_hex(p[1]) * 16 + uf_hex(p[2])); p += 2; }
            else out[o++] = (uint8_t)*p;
        }
    }
    *len = o;
    return out;
}

int page_pending_images(const Page *p) {
    int n = 0;
    for (const Image *im = p->images; im; im = im->next) if (!im->px && !im->failed && !im->requested) n++;
    return n;
}

bool page_fetch_next_image(Page *p) {
    for (Image *im = p->images; im; im = im->next) {
        if (im->px || im->failed || im->requested) continue;
        im->requested = true;
        if (!uf_strncasecmp(im->url, "data:", 5)) {
            size_t len = 0;
            uint8_t *bytes = data_url_bytes(im->url, &len);
            if (!bytes || !image_decode(im, bytes, len)) im->failed = true;
            free(bytes);
            return true;
        }
        struct fetch_result r;
        if (net_fetch(im->url, &r) < 0 || r.status != 200 || !r.body || r.length > MAX_IMAGE_BYTES || !image_decode(im, r.body, r.length))
            im->failed = true;
        fetch_free(&r);
        return true;
    }
    return false;
}

/* ---------------------------------------------------------------- controls */

int control_kind(const Node *n) {
    if (!n || n->type != NODE_ELEMENT) return CT_NONE;
    if (n->tag == TAG_TEXTAREA) return CT_TEXTAREA;
    if (n->tag == TAG_SELECT) return CT_SELECT;
    if (n->tag != TAG_INPUT) return CT_NONE;
    const char *t = dom_get_attr(n, "type");
    if (!t || !*t) return CT_TEXT;
    if (!uf_strcasecmp(t, "password")) return CT_PASSWORD;
    if (!uf_strcasecmp(t, "submit") || !uf_strcasecmp(t, "image")) return CT_SUBMIT;
    if (!uf_strcasecmp(t, "button")) return CT_BUTTON;
    if (!uf_strcasecmp(t, "reset")) return CT_RESET;
    if (!uf_strcasecmp(t, "checkbox")) return CT_CHECKBOX;
    if (!uf_strcasecmp(t, "radio")) return CT_RADIO;
    if (!uf_strcasecmp(t, "hidden")) return CT_HIDDEN;
    if (!uf_strcasecmp(t, "file")) return CT_FILE;
    return CT_TEXT;
}

bool control_is_text(const Node *n) {
    int k = control_kind(n);
    return k == CT_TEXT || k == CT_PASSWORD || k == CT_TEXTAREA;
}
bool control_is_textarea(const Node *n) { return control_kind(n) == CT_TEXTAREA; }

static Node *next_option(Node *select, Node *after) {
    /* Options may sit directly in the select or inside optgroups. */
    Node *c = after ? after : select->first_child;
    while (c) {
        if (after && c == after) { /* continue after the previous option */
            Node *nx = c->next;
            if (!nx && c->parent != select) nx = c->parent->next;
            c = nx;
            after = NULL;
            if (!c) break;
        }
        if (c->type == NODE_ELEMENT && c->tag == TAG_OPTION) return c;
        if (c->type == NODE_ELEMENT && c->tag == TAG_OPTGROUP && c->first_child) { c = c->first_child; continue; }
        Node *nx = c->next;
        if (!nx && c->parent != select) nx = c->parent->next;
        c = nx;
    }
    return NULL;
}

static Node *selected_option(Node *select) {
    Node *first = next_option(select, NULL), *o = first;
    for (; o; o = next_option(select, o)) if (dom_get_attr(o, "selected")) return o;
    return first;
}

static const char *node_text(const Node *n) {
    for (const Node *c = n->first_child; c; c = c->next) if (c->type == NODE_TEXT && c->text) return c->text;
    return "";
}

const char *control_value(const Node *n) {
    int k = control_kind(n);
    if (k == CT_TEXTAREA) return node_text(n);
    if (k == CT_SELECT) {
        Node *o = selected_option((Node *)n);
        if (!o) return "";
        const char *v = dom_get_attr(o, "value");
        return v ? v : node_text(o);
    }
    const char *v = dom_get_attr(n, "value");
    return v ? v : "";
}

const char *control_label(const Node *n) {
    int k = control_kind(n);
    if (k == CT_SELECT) { Node *o = selected_option((Node *)n); return o ? node_text(o) : ""; }
    const char *v = dom_get_attr(n, "value");
    if (k == CT_SUBMIT || k == CT_BUTTON || k == CT_RESET || k == CT_FILE) {
        if (v && *v) return v;
        return k == CT_SUBMIT ? "Gönder" : k == CT_RESET ? "Sıfırla" : k == CT_FILE ? "Dosya seç" : "";
    }
    return v ? v : "";
}

bool control_checked(const Node *n) { return dom_get_attr(n, "checked") != NULL; }

/* Edits keep the layout: a value change moves nothing, so the dirty bits are restored. */
void control_set_value(Node *n, const char *value) {
    Document *d = n->doc;
    uint32_t keep = d->dirty;
    if (!dom_get_attr(n, "data-pz-orig")) dom_set_attr(n, "data-pz-orig", control_value(n));
    if (control_kind(n) == CT_TEXTAREA) dom_set_text_content(n, value);
    else dom_set_attr(n, "value", value);
    d->dirty = keep;
}

Node *form_owner(Node *c) {
    for (Node *p = c ? c->parent : NULL; p; p = p->parent) if (p->type == NODE_ELEMENT && p->tag == TAG_FORM) return p;
    return NULL;
}

static void walk_controls(Node *n, void (*fn)(Node *, void *), void *arg) {
    for (Node *c = n->first_child; c; c = c->next) {
        if (c->type != NODE_ELEMENT) continue;
        if (control_kind(c) != CT_NONE || c->tag == TAG_BUTTON) fn(c, arg);
        walk_controls(c, fn, arg);
    }
}

typedef struct { const char *name; Node *keep; } RadioGroup;

static void clear_radio(Node *n, void *arg) {
    RadioGroup *g = arg;
    const char *name = dom_get_attr(n, "name");
    if (n != g->keep && control_kind(n) == CT_RADIO && g->name && name && !strcmp(name, g->name)) dom_remove_attr(n, "checked");
}

void control_click(Page *p, Node *c) {
    (void)p;
    int k = control_kind(c);
    Document *d = c->doc;
    uint32_t keep = d->dirty;
    if (k == CT_CHECKBOX) {
        if (control_checked(c)) dom_remove_attr(c, "checked"); else dom_set_attr(c, "checked", "");
    } else if (k == CT_RADIO) {
        Node *scope = form_owner(c);
        RadioGroup g = {dom_get_attr(c, "name"), c};
        walk_controls(scope ? scope : d->root, clear_radio, &g);
        dom_set_attr(c, "checked", "");
    }
    d->dirty = keep;
}

static void restore_text(Node *n, void *arg) {
    (void)arg;
    const char *orig = dom_get_attr(n, "data-pz-orig");
    if (!orig || !control_is_text(n)) return;
    char *copy = uf_strdup(orig);
    if (!copy) return;
    if (control_kind(n) == CT_TEXTAREA) dom_set_text_content(n, copy); else dom_set_attr(n, "value", copy);
    dom_remove_attr(n, "data-pz-orig");
    free(copy);
}

void form_reset(Node *form) {
    Document *d = form->doc;
    uint32_t keep = d->dirty;
    walk_controls(form, restore_text, NULL);
    d->dirty = keep;
}

/* ---------------------------------------------------------------- form submission */

char *url_encode(const char *s, size_t n, bool plus_for_space) {
    Buf b = {0};
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (uf_alnum(c) || c == '-' || c == '.' || c == '_' || c == '~') buf_ch(&b, (char)c);
        else if (c == ' ' && plus_for_space) buf_ch(&b, '+');
        else {
            static const char hex[] = "0123456789ABCDEF";
            char t[3] = {'%', hex[c >> 4], hex[c & 15]};
            buf_add(&b, t, 3);
        }
    }
    if (!b.data) return uf_strdup("");
    return b.data;
}

typedef struct { Buf out; Node *submitter; } FormData;

static void add_pair(FormData *fd, const char *name, const char *value) {
    char *n = url_encode(name, strlen(name), true), *v = url_encode(value, strlen(value), true);
    if (fd->out.len) buf_ch(&fd->out, '&');
    if (n && v) { buf_str(&fd->out, n); buf_ch(&fd->out, '='); buf_str(&fd->out, v); }
    free(n); free(v);
}

static void gather_pair(Node *c, void *arg) {
    FormData *fd = arg;
    const char *name = dom_get_attr(c, "name");
    if (!name || !*name || dom_get_attr(c, "disabled")) return;
    int k = control_kind(c);
    if (c->tag == TAG_BUTTON) {
        const char *type = dom_get_attr(c, "type");
        if ((!type || !uf_strcasecmp(type, "submit")) && c == fd->submitter) add_pair(fd, name, dom_get_attr(c, "value") ? dom_get_attr(c, "value") : "");
        return;
    }
    switch (k) {
    case CT_SUBMIT: if (c == fd->submitter) add_pair(fd, name, control_label(c)); break;
    case CT_CHECKBOX: case CT_RADIO:
        if (control_checked(c)) add_pair(fd, name, dom_get_attr(c, "value") ? dom_get_attr(c, "value") : "on");
        break;
    case CT_BUTTON: case CT_RESET: case CT_FILE: case CT_NONE: break;
    default: add_pair(fd, name, control_value(c)); break;
    }
}

bool form_request(Page *p, Node *form, Node *submitter, char *url, size_t url_size, char **body) {
    *body = NULL;
    const char *method = dom_get_attr(form, "method"), *action = dom_get_attr(form, "action");
    bool post = method && !uf_strcasecmp(method, "post");
    if (action && !uf_strncasecmp(action, "javascript:", 11)) return false;
    const char *base = p->doc && p->doc->base_url ? p->doc->base_url : p->url;
    char target[1100];
    url_resolve(base, action ? action : "", target, sizeof(target));
    FormData fd = {{0}, submitter};
    walk_controls(form, gather_pair, &fd);
    if (post) {
        snprintf(url, url_size, "%s", target);
        *body = fd.out.data ? fd.out.data : uf_strdup("");
        return true;
    }
    for (char *q = target; *q; q++) if (*q == '#' || *q == '?') { *q = 0; break; }
    snprintf(url, url_size, "%s%s%s", target, fd.out.len ? "?" : "", fd.out.data ? fd.out.data : "");
    free(fd.out.data);
    return true;
}

bool page_link_url(const Page *p, const Node *n, char *out, size_t size) {
    const char *href = n && n->type == NODE_ELEMENT ? dom_get_attr(n, "href") : NULL;
    if (!href) { out[0] = 0; return false; }
    url_resolve(p->doc && p->doc->base_url ? p->doc->base_url : p->url, href, out, size);
    return true;
}
