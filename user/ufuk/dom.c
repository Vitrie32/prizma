/* DOM: nodes are never freed individually, only with their Document, so a pointer a script
 * engine holds stays valid after the node is removed from the tree. */
#include "ufuk.h"
#include "util.h"

static const char *const tag_names[] = {
    "",
#define X(e, n) n,
    TAG_LIST(X)
#undef X
};

int dom_tag_from_name(const char *name) {
    int lo = 1, hi = TAG_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2, d = strcmp(name, tag_names[mid]);
        if (!d) return mid;
        if (d < 0) hi = mid - 1; else lo = mid + 1;
    }
    return TAG_NONE;
}

Document *doc_new(void) {
    Document *d = calloc(1, sizeof(*d));
    if (!d) return NULL;
    Node *root = calloc(1, sizeof(*root));
    if (!root) { free(d); return NULL; }
    root->type = NODE_DOCUMENT;
    root->doc = d;
    root->all_next = NULL;
    d->root = root;
    d->all = root;
    d->dirty = DIRTY_STYLE | DIRTY_LAYOUT;
    return d;
}

static void attrs_free(Attr *a) {
    while (a) {
        Attr *next = a->next;
        free(a->name); free(a->value); free(a);
        a = next;
    }
}

void doc_free(Document *d) {
    if (!d) return;
    for (Node *n = d->all; n;) {
        Node *next = n->all_next;
        attrs_free(n->attrs);
        free(n->name); free(n->text); free(n->style); free(n);
        n = next;
    }
    free(d->title); free(d->base_url); free(d);
}

static Node *new_node(Document *d, int type) {
    Node *n = calloc(1, sizeof(*n));
    if (!n) return NULL;
    n->type = (uint8_t)type;
    n->doc = d;
    n->all_next = d->all;
    d->all = n;
    return n;
}

Node *dom_create_element(Document *d, const char *name) {
    Node *n = new_node(d, NODE_ELEMENT);
    if (!n) return NULL;
    size_t len = strlen(name);
    n->name = malloc(len + 1);
    if (!n->name) return n;
    for (size_t i = 0; i <= len; i++) n->name[i] = (char)uf_lower((unsigned char)name[i]);
    n->tag = (uint8_t)dom_tag_from_name(n->name);
    return n;
}

Node *dom_create_text(Document *d, const char *text, size_t len) {
    Node *n = new_node(d, NODE_TEXT);
    if (n) n->text = uf_strndup(text, len);
    return n;
}

Node *dom_create_comment(Document *d, const char *text, size_t len) {
    Node *n = new_node(d, NODE_COMMENT);
    if (n) n->text = uf_strndup(text, len);
    return n;
}

void dom_remove_child(Node *parent, Node *child) {
    if (!child || child->parent != parent) return;
    if (child->prev) child->prev->next = child->next; else parent->first_child = child->next;
    if (child->next) child->next->prev = child->prev; else parent->last_child = child->prev;
    child->parent = child->prev = child->next = NULL;
    dom_mark_dirty(parent, DIRTY_STYLE | DIRTY_LAYOUT);
}

void dom_insert_before(Node *parent, Node *child, Node *ref) {
    if (!parent || !child || child == parent) return;
    for (Node *p = parent; p; p = p->parent) if (p == child) return; /* would create a cycle */
    if (child->parent) dom_remove_child(child->parent, child);
    if (ref && ref->parent != parent) ref = NULL;
    child->parent = parent;
    child->next = ref;
    child->prev = ref ? ref->prev : parent->last_child;
    if (child->prev) child->prev->next = child; else parent->first_child = child;
    if (ref) ref->prev = child; else parent->last_child = child;
    dom_mark_dirty(parent, DIRTY_STYLE | DIRTY_LAYOUT);
}

void dom_append_child(Node *parent, Node *child) { dom_insert_before(parent, child, NULL); }

const char *dom_get_attr(const Node *n, const char *name) {
    for (const Attr *a = n ? n->attrs : NULL; a; a = a->next)
        if (!strcmp(a->name, name)) return a->value;
    return NULL;
}

void dom_set_attr(Node *n, const char *name, const char *value) {
    for (Attr *a = n->attrs; a; a = a->next)
        if (!strcmp(a->name, name)) {
            char *v = uf_strdup(value);
            if (!v) return;
            free(a->value);
            a->value = v;
            dom_mark_dirty(n, DIRTY_STYLE | DIRTY_LAYOUT);
            return;
        }
    Attr *a = calloc(1, sizeof(*a));
    if (!a) return;
    a->name = uf_strdup(name);
    a->value = uf_strdup(value);
    if (!a->name || !a->value) { free(a->name); free(a->value); free(a); return; }
    Attr **tail = &n->attrs;
    while (*tail) tail = &(*tail)->next;
    *tail = a;
    dom_mark_dirty(n, DIRTY_STYLE | DIRTY_LAYOUT);
}

void dom_remove_attr(Node *n, const char *name) {
    for (Attr **a = &n->attrs; *a; a = &(*a)->next)
        if (!strcmp((*a)->name, name)) {
            Attr *dead = *a;
            *a = dead->next;
            dead->next = NULL;
            attrs_free(dead);
            dom_mark_dirty(n, DIRTY_STYLE | DIRTY_LAYOUT);
            return;
        }
}

bool dom_has_class(const Node *n, const char *cls) {
    const char *v = dom_get_attr(n, "class");
    size_t len = strlen(cls);
    while (v && *v) {
        v = uf_skip_space(v);
        const char *e = v;
        while (*e && !uf_space(*e)) e++;
        if ((size_t)(e - v) == len && !memcmp(v, cls, len)) return true;
        v = e;
    }
    return false;
}

static Node *find_id(Node *n, const char *id) {
    for (Node *c = n->first_child; c; c = c->next) {
        if (c->type != NODE_ELEMENT) continue;
        const char *v = dom_get_attr(c, "id");
        if (v && !strcmp(v, id)) return c;
        Node *r = find_id(c, id);
        if (r) return r;
    }
    return NULL;
}
Node *dom_get_element_by_id(Document *d, const char *id) { return find_id(d->root, id); }

Node *dom_first_by_tag(Node *root, int tag) {
    for (Node *c = root->first_child; c; c = c->next) {
        if (c->type != NODE_ELEMENT) continue;
        if (c->tag == tag) return c;
        Node *r = dom_first_by_tag(c, tag);
        if (r) return r;
    }
    return NULL;
}

static void text_into(const Node *n, Buf *b) {
    if (n->type == NODE_TEXT) buf_str(b, n->text ? n->text : "");
    for (const Node *c = n->first_child; c; c = c->next) if (c->type != NODE_COMMENT) text_into(c, b);
}
char *dom_text_content(const Node *n) {
    Buf b = {0};
    text_into(n, &b);
    if (!b.data) return uf_strdup("");
    return b.data;
}

void dom_set_text_content(Node *n, const char *text) {
    if (n->type == NODE_TEXT || n->type == NODE_COMMENT) {
        char *t = uf_strdup(text);
        if (!t) return;
        free(n->text);
        n->text = t;
        dom_mark_dirty(n, DIRTY_LAYOUT);
        return;
    }
    while (n->first_child) dom_remove_child(n, n->first_child);
    if (*text) dom_append_child(n, dom_create_text(n->doc, text, strlen(text)));
}

void dom_mark_dirty(Node *n, unsigned flags) {
    if (n && n->doc) n->doc->dirty |= flags;
}
