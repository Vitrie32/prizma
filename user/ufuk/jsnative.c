/* The native side of the page bindings: one object of low-level functions handed to the prelude.
 * Everything a page can do to the browser goes through here, so this is also where the rules sit:
 * no file access except for local pages, nothing beyond the page's own DOM, network, cookies and storage. */
#include "jsint.h"
#include <stdio.h>

static JSClassID node_class;

/* ---------------------------------------------------------------- node wrappers */

JSValue js_wrap_node(JsPage *js, Node *n) {
    if (!n) return JS_NULL;
    JSContext *ctx = js->ctx;
    if (n->user) return JS_DupValue(ctx, *(JSValue *)n->user);
    const char *key = n->type == NODE_ELEMENT ? n->name : n->type == NODE_TEXT ? "#text" : n->type == NODE_COMMENT ? "#comment" :
                      n->type == NODE_FRAGMENT ? "#fragment" : "#document";
    JSValue proto = JS_GetPropertyStr(ctx, js->tagprotos, key);
    if (JS_IsUndefined(proto) && n->type == NODE_ELEMENT) proto = JS_GetPropertyStr(ctx, js->tagprotos, "*");
    JSValue obj = JS_NewObjectProtoClass(ctx, JS_IsUndefined(proto) ? JS_NULL : proto, node_class);
    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj)) return obj;
    JS_SetOpaque(obj, n);
    JSValue *slot = malloc(sizeof(JSValue));
    if (!slot) return obj;
    *slot = JS_DupValue(ctx, obj); /* the document keeps one reference: node identity lasts as long as the page */
    n->user = slot;
    return obj;
}

void js_free_node_bindings(JsPage *js) {
    if (!js->page->doc) return;
    for (Node *n = js->page->doc->all; n; n = n->all_next) {
        if (!n->user) continue;
        JS_FreeValue(js->ctx, *(JSValue *)n->user);
        free(n->user);
        n->user = NULL;
    }
}

static Node *node_arg(JSValueConst v) { return JS_GetOpaque(v, node_class); }

static JSValue str(JSContext *ctx, const char *s) { return JS_NewString(ctx, s ? s : ""); }
static JSValue str_or_null(JSContext *ctx, const char *s) { return s ? JS_NewString(ctx, s) : JS_NULL; }

/* A string argument as lower-case C string (names of attributes and tags). */
static char *lower_arg(JSContext *ctx, JSValueConst v) {
    const char *s = JS_ToCString(ctx, v);
    if (!s) return NULL;
    char *o = uf_strdup(s);
    JS_FreeCString(ctx, s);
    for (char *p = o; o && *p; p++) *p = (char)uf_lower((unsigned char)*p);
    return o;
}

/* ---------------------------------------------------------------- cookies and storage */

typedef struct { char origin[200]; char *name[32], *value[32]; int n; } CookieJar;
static CookieJar jars[16];

static CookieJar *jar_for(const char *origin) {
    CookieJar *free_slot = NULL;
    for (int i = 0; i < 16; i++) {
        if (jars[i].origin[0] && !strcmp(jars[i].origin, origin)) return &jars[i];
        if (!jars[i].origin[0] && !free_slot) free_slot = &jars[i];
    }
    if (free_slot) snprintf(free_slot->origin, sizeof(free_slot->origin), "%s", origin);
    return free_slot;
}

static void cookie_set(const char *origin, const char *text) {
    CookieJar *j = jar_for(origin);
    if (!j) return;
    char *copy = uf_strdup(text);
    if (!copy) return;
    char *attrs = (char *)strchr(copy, ';');
    bool expire = false;
    if (attrs) {
        *attrs++ = 0;
        const char *ma = uf_memmem_i(attrs, strlen(attrs), "max-age=", 8);
        if (ma && atoi(ma + 8) <= 0) expire = true;
        if (uf_memmem_i(attrs, strlen(attrs), "expires=thu, 01 jan 1970", 24)) expire = true;
    }
    char *eq = (char *)strchr(copy, '=');
    if (!eq) { free(copy); return; }
    *eq = 0;
    char *name = copy, *value = eq + 1;
    while (uf_space(*name)) name++;
    for (int i = 0; i < j->n; i++) if (!strcmp(j->name[i], name)) {
        free(j->name[i]); free(j->value[i]);
        j->n--;
        j->name[i] = j->name[j->n]; j->value[i] = j->value[j->n];
        break;
    }
    if (!expire && j->n < 32) { j->name[j->n] = uf_strdup(name); j->value[j->n] = uf_strdup(value); j->n++; }
    free(copy);
}

typedef struct { char origin[200]; char **key, **value; int n, cap; bool loaded; } Store;
static Store stores[16];

static void store_path(const char *origin, char *out, size_t size) {
    char safe[200];
    size_t k = 0;
    for (const char *p = origin; *p && k + 1 < sizeof(safe); p++) safe[k++] = uf_alnum(*p) || *p == '.' || *p == '-' ? *p : '_';
    safe[k] = 0;
    snprintf(out, size, "Ev:/.ufuk/depolama/%s", safe);
}

static void store_unescape(char *s) {
    char *o = s;
    for (; *s; s++) {
        if (*s == '\\' && s[1] == 'n') { *o++ = '\n'; s++; }
        else if (*s == '\\' && s[1] == 't') { *o++ = '\t'; s++; }
        else if (*s == '\\' && s[1] == '\\') { *o++ = '\\'; s++; }
        else *o++ = *s;
    }
    *o = 0;
}

static void store_add(Store *st, const char *k, const char *v) {
    for (int i = 0; i < st->n; i++) if (!strcmp(st->key[i], k)) {
        char *nv = uf_strdup(v);
        if (nv) { free(st->value[i]); st->value[i] = nv; }
        return;
    }
    if (st->n == st->cap) {
        int cap = st->cap ? st->cap * 2 : 8;
        char **nk = realloc(st->key, sizeof(char *) * (size_t)cap);
        if (nk) st->key = nk;
        char **nv = realloc(st->value, sizeof(char *) * (size_t)cap);
        if (nv) st->value = nv;
        if (!nk || !nv) return;
        st->cap = cap;
    }
    st->key[st->n] = uf_strdup(k);
    st->value[st->n] = uf_strdup(v);
    st->n++;
}

static Store *store_for(const char *origin) {
    Store *slot = NULL;
    for (int i = 0; i < 16; i++) {
        if (stores[i].origin[0] && !strcmp(stores[i].origin, origin)) return &stores[i];
        if (!stores[i].origin[0] && !slot) slot = &stores[i];
    }
    if (!slot) return NULL;
    snprintf(slot->origin, sizeof(slot->origin), "%s", origin);
    char path[400];
    store_path(origin, path, sizeof(path));
    size_t len;
    char *data = uf_file_read(path, &len);
    for (char *line = data; data && *line;) {
        char *nl = (char *)strchr(line, '\n');
        if (nl) *nl = 0;
        char *tab = (char *)strchr(line, '\t');
        if (tab) { *tab = 0; char *k = uf_strdup(line), *v = uf_strdup(tab + 1); if (k && v) { store_unescape(k); store_unescape(v); store_add(slot, k, v); } free(k); free(v); }
        if (!nl) break;
        line = nl + 1;
    }
    free(data);
    slot->loaded = true;
    return slot;
}

static void store_save(Store *st) {
    Buf b = {0};
    for (int i = 0; i < st->n; i++) {
        for (int pass = 0; pass < 2; pass++) {
            for (const char *p = pass ? st->value[i] : st->key[i]; *p; p++) {
                if (*p == '\n') buf_str(&b, "\\n"); else if (*p == '\t') buf_str(&b, "\\t"); else if (*p == '\\') buf_str(&b, "\\\\"); else buf_ch(&b, *p);
            }
            buf_ch(&b, pass ? '\n' : '\t');
        }
    }
    char path[400];
    store_path(st->origin, path, sizeof(path));
    uf_make_dir("Ev:/.ufuk");
    uf_make_dir("Ev:/.ufuk/depolama");
    uf_file_write(path, b.data ? b.data : "", b.len);
    free(b.data);
}

static size_t store_size(const Store *st) {
    size_t n = 0;
    for (int i = 0; i < st->n; i++) n += strlen(st->key[i]) + strlen(st->value[i]);
    return n;
}

/* ---------------------------------------------------------------- helpers for the natives */

static void ensure_layout(JsPage *js) {
    Document *d = js->page->doc;
    if (d && (d->dirty & (DIRTY_STYLE | DIRTY_LAYOUT))) page_layout(js->page, js->vw, js->vh);
}

static void rgb_string(char *out, size_t size, uint32_t c, bool has) {
    if (!has) snprintf(out, size, "rgba(0, 0, 0, 0)");
    else snprintf(out, size, "rgb(%d, %d, %d)", (int)(c >> 16 & 255), (int)(c >> 8 & 255), (int)(c & 255));
}

static JSValue computed_style(JsPage *js, Node *n) {
    JSContext *ctx = js->ctx;
    ensure_layout(js);
    JSValue o = JS_NewObject(ctx);
    const Style *st = n->style;
    if (!st) return o;
    static const char *const displays[] = {"none", "inline", "block", "inline-block", "list-item", "table", "table-row-group", "table-row",
                                           "table-cell", "table-caption", "none"};
    char buf[64];
    #define SET(name, text) JS_SetPropertyStr(ctx, o, name, str(ctx, text))
    SET("display", displays[st->display < 11 ? st->display : 0]);
    SET("visibility", st->hidden ? "hidden" : "visible");
    rgb_string(buf, sizeof(buf), st->color, true); SET("color", buf);
    rgb_string(buf, sizeof(buf), st->bg, st->has_bg); SET("backgroundColor", buf);
    snprintf(buf, sizeof(buf), "%gpx", (double)st->font_size); SET("fontSize", buf);
    SET("fontWeight", st->bold ? "700" : "400");
    SET("fontStyle", st->italic ? "italic" : "normal");
    SET("textAlign", st->text_align == A_CENTER ? "center" : st->text_align == A_RIGHT ? "right" : st->text_align == A_JUSTIFY ? "justify" : "left");
    SET("position", st->fixed ? "fixed" : "static");
    SET("opacity", "1");
    SET("overflow", st->overflow_hidden ? "hidden" : "visible");
    static const char *const sides[4] = {"Top", "Right", "Bottom", "Left"};
    for (int i = 0; i < 4; i++) {
        char key[40];
        snprintf(key, sizeof(key), "margin%s", sides[i]);
        snprintf(buf, sizeof(buf), "%gpx", st->margin[i].kind == L_PX ? (double)st->margin[i].v : 0.0); JS_SetPropertyStr(ctx, o, key, str(ctx, buf));
        snprintf(key, sizeof(key), "padding%s", sides[i]);
        snprintf(buf, sizeof(buf), "%gpx", st->padding[i].kind == L_PX ? (double)st->padding[i].v : 0.0); JS_SetPropertyStr(ctx, o, key, str(ctx, buf));
        snprintf(key, sizeof(key), "border%sWidth", sides[i]);
        snprintf(buf, sizeof(buf), "%dpx", st->border_w[i]); JS_SetPropertyStr(ctx, o, key, str(ctx, buf));
    }
    Rect r;
    if (page_node_rect(js->page, n, &r)) {
        snprintf(buf, sizeof(buf), "%dpx", r.w); SET("width", buf);
        snprintf(buf, sizeof(buf), "%dpx", r.h); SET("height", buf);
    } else { SET("width", "auto"); SET("height", "auto"); }
    #undef SET
    return o;
}

/* Collects script elements in a subtree that is about to be inserted. */
static void collect_script_nodes(Node *n, Node **list, int *count, int cap, int depth) {
    if (n->type == NODE_ELEMENT && n->tag == TAG_SCRIPT && *count < cap) list[(*count)++] = n;
    if (depth < 200) for (Node *c = n->first_child; c; c = c->next) collect_script_nodes(c, list, count, cap, depth + 1);
}

static void select_option(Node *select, const char *value) {
    Document *d = select->doc;
    uint32_t keep = d->dirty;
    bool found = false;
    for (Node *c = select->first_child; c; c = c->next) {
        Node *group = c->tag == TAG_OPTGROUP ? c->first_child : c;
        for (Node *o = group; o; o = c->tag == TAG_OPTGROUP ? o->next : NULL) {
            if (o->tag != TAG_OPTION) continue;
            const char *v = dom_get_attr(o, "value");
            char *text = v ? NULL : dom_text_content(o);
            bool match = !found && !strcmp(v ? v : text, value);
            free(text);
            if (match) { dom_set_attr(o, "selected", ""); found = true; } else dom_remove_attr(o, "selected");
        }
    }
    d->dirty = keep;
}

/* ---------------------------------------------------------------- network */

static JSValue do_fetch(JsPage *js, JSContext *ctx, int argc, JSValueConst *argv) {
    const char *url = JS_ToCString(ctx, argv[0]), *method = JS_ToCString(ctx, argv[1]), *headers = JS_ToCString(ctx, argv[2]);
    const char *body = argc > 3 && !JS_IsNull(argv[3]) && !JS_IsUndefined(argv[3]) ? JS_ToCString(ctx, argv[3]) : NULL;
    JSValue result = JS_UNDEFINED;
    char full[1100];
    if (!url) goto done;
    url_resolve(js->page->doc && js->page->doc->base_url ? js->page->doc->base_url : js->url, url, full, sizeof(full));
    bool http = uf_prefix_i(full, "http://") || uf_prefix_i(full, "https://");
    if (!http && (!js->local || strstr(full, "://") || uf_prefix_i(full, "javascript:") || uf_prefix_i(full, "data:"))) {
        result = JS_ThrowTypeError(ctx, "Failed to fetch");
        goto done;
    }
    if (!http) for (char *q = full; *q; q++) if (*q == '?' || *q == '#') { *q = 0; break; }
    struct fetch_result r;
    int64_t t0 = uf_now_ms();
    bool post = method && uf_strcasecmp(method, "GET") && uf_strcasecmp(method, "HEAD");
    int rc;
    if (post && http) {
        char type[200] = "text/plain;charset=UTF-8";
        for (const char *h = headers ? headers : ""; *h;) {
            if (uf_prefix_i(h, "content-type:")) {
                const char *v = uf_skip_space(h + 13);
                size_t k = 0;
                while (v[k] && v[k] != '\n' && k + 1 < sizeof(type)) { type[k] = v[k]; k++; }
                type[k] = 0;
            }
            const char *nl = (char *)strchr(h, '\n');
            if (!nl) break;
            h = nl + 1;
        }
        rc = net_post(full, type, body ? body : "", body ? strlen(body) : 0, &r);
    } else rc = net_fetch(full, &r);
    js->deadline += uf_now_ms() - t0;
    if (rc < 0 || r.status == 0) { fetch_free(&r); result = JS_ThrowTypeError(ctx, "Failed to fetch"); goto done; }
    result = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, result, "status", JS_NewInt32(ctx, r.status));
    JS_SetPropertyStr(ctx, result, "url", str(ctx, r.final_url[0] ? r.final_url : full));
    JS_SetPropertyStr(ctx, result, "type", str(ctx, r.content_type));
    JS_SetPropertyStr(ctx, result, "text", JS_NewStringLen(ctx, r.body ? r.body : "", r.length));
    JS_SetPropertyStr(ctx, result, "buf", JS_NewArrayBufferCopy(ctx, (const uint8_t *)(r.body ? r.body : ""), r.length));
    fetch_free(&r);
done:
    JS_FreeCString(ctx, url); JS_FreeCString(ctx, method); JS_FreeCString(ctx, headers); JS_FreeCString(ctx, body);
    return result;
}

/* ---------------------------------------------------------------- the dispatcher */

#define NATIVE_LIST(X) \
    X(TYPE,"type",1) X(NAME,"name",1) X(PARENT,"parent",1) X(FIRST,"first",1) X(LAST,"last",1) X(NEXT,"next",1) X(PREV,"prev",1) \
    X(DATA,"data",1) X(SETDATA,"setData",2) X(TEXT,"text",1) X(SETTEXT,"setText",2) X(GETATTR,"getAttr",2) X(SETATTR,"setAttr",3) \
    X(RMATTR,"rmAttr",2) X(ATTRS,"attrs",1) X(CREATE,"create",2) X(INSERT,"insert",3) X(REMOVE,"remove",2) X(CLONE,"clone",2) \
    X(INNER,"inner",1) X(SETINNER,"setInner",2) X(OUTER,"outer",1) X(QUERY,"query",3) X(MATCHES,"matches",2) X(CLOSEST,"closest",2) \
    X(BYID,"byId",1) X(CONTAINS,"contains",2) X(CONNECTED,"connected",1) X(RECT,"rect",1) X(VALUE,"value",1) X(SETVALUE,"setValue",2) \
    X(FOCUS,"focus",2) X(ACTIVE,"active",0) X(COMPUTED,"computed",1) X(DOCPART,"docPart",1) X(SETTITLE,"setTitle",1) X(TIMER,"timer",4) \
    X(CLEAR,"clearTimer",1) X(RAF,"raf",1) X(LOG,"log",2) X(FETCH,"fetch",4) X(COOKIEGET,"cookieGet",0) X(COOKIESET,"cookieSet",1) \
    X(STORAGE,"storage",4) X(NAVIGATE,"navigate",2) X(HISTORY,"history",1) X(PUSHSTATE,"pushState",2) X(DIALOG,"dialog",3) X(SCROLL,"scroll",1) \
    X(OPEN,"open",1) X(ACTIVATE,"activate",1) X(SUBMIT,"submit",1) X(RESET,"reset",1) X(LISTEN,"listen",1) X(NOW,"now",0) X(VIEWPORT,"viewport",0) \
    X(LOCATION,"location",0) X(PROTO,"proto",2) X(SCROLLINTO,"scrollInto",1) X(ORIGIN,"origin",0) X(CHECKED,"checked",1) \
    X(RESOLVE,"resolve",2) X(CURRENT,"currentScript",0)

enum {
#define X(e, n, a) N_##e,
    NATIVE_LIST(X)
#undef X
    N_COUNT
};

static void query_all(Node *root, const SelectorList *sel, bool first, JSContext *ctx, JsPage *js, JSValue arr, uint32_t *count, JSValue *found, int depth) {
    for (Node *c = root->first_child; c && depth < 500; c = c->next) {
        if (c->type != NODE_ELEMENT) continue;
        if (css_selectors_match(sel, c)) {
            if (first) { if (JS_IsNull(*found)) *found = js_wrap_node(js, c); return; }
            JS_SetPropertyUint32(ctx, arr, (*count)++, js_wrap_node(js, c));
        }
        query_all(c, sel, first, ctx, js, arr, count, found, depth + 1);
        if (first && !JS_IsNull(*found)) return;
    }
}

/* Resolves url for a navigation. A remote page may only go to the web: sending it to a local path
 * (or another internal address) is refused. */
static bool resolve_into(JsPage *js, const char *url, char *out, size_t size) {
    url_resolve(js->page->doc && js->page->doc->base_url ? js->page->doc->base_url : js->url, url, out, size);
    bool http = uf_prefix_i(out, "http://") || uf_prefix_i(out, "https://");
    if (!js->local && !http) {
        js_log(js, 3, "Yerel adreslere yönlendirmeye bu sayfanın izni yok.");
        out[0] = 0;
        return false;
    }
    return true;
}

static JSValue native(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv, int magic) {
    (void)this_val;
    JsPage *js = JS_GetContextOpaque(ctx);
    Document *doc = js->page->doc;
    Node *n = argc > 0 ? node_arg(argv[0]) : NULL;
    Node *m = argc > 1 ? node_arg(argv[1]) : NULL;
    #define NEED_NODE if (!n) return JS_ThrowTypeError(ctx, "geçersiz düğüm")
    switch (magic) {
    case N_TYPE: NEED_NODE; return JS_NewInt32(ctx, n->type == NODE_ELEMENT ? 1 : n->type == NODE_TEXT ? 3 : n->type == NODE_COMMENT ? 8 : n->type == NODE_FRAGMENT ? 11 : 9);
    case N_NAME: NEED_NODE; return str(ctx, n->name);
    case N_PARENT: NEED_NODE; return js_wrap_node(js, n->parent);
    case N_FIRST: NEED_NODE; return js_wrap_node(js, n->first_child);
    case N_LAST: NEED_NODE; return js_wrap_node(js, n->last_child);
    case N_NEXT: NEED_NODE; return js_wrap_node(js, n->next);
    case N_PREV: NEED_NODE; return js_wrap_node(js, n->prev);
    case N_DATA: NEED_NODE; return str(ctx, n->text);
    case N_SETDATA: {
        NEED_NODE;
        const char *s = JS_ToCString(ctx, argv[1]);
        if (s) dom_set_text_content(n, s);
        JS_FreeCString(ctx, s);
        return JS_UNDEFINED;
    }
    case N_TEXT: { NEED_NODE; char *t = dom_text_content(n); JSValue v = str(ctx, t); free(t); return v; }
    case N_SETTEXT: {
        NEED_NODE;
        const char *s = JS_ToCString(ctx, argv[1]);
        if (s) dom_set_text_content(n, s);
        JS_FreeCString(ctx, s);
        return JS_UNDEFINED;
    }
    case N_GETATTR: {
        NEED_NODE;
        char *name = lower_arg(ctx, argv[1]);
        JSValue v = name && strncmp(name, "data-pz-", 8) ? str_or_null(ctx, dom_get_attr(n, name)) : JS_NULL;
        free(name);
        return v;
    }
    case N_SETATTR: {
        NEED_NODE;
        char *name = lower_arg(ctx, argv[1]);
        const char *value = JS_ToCString(ctx, argv[2]);
        if (name && value && n->type == NODE_ELEMENT && strncmp(name, "data-pz-", 8)) dom_set_attr(n, name, value);
        free(name);
        JS_FreeCString(ctx, value);
        return JS_UNDEFINED;
    }
    case N_RMATTR: { NEED_NODE; char *name = lower_arg(ctx, argv[1]); if (name) dom_remove_attr(n, name); free(name); return JS_UNDEFINED; }
    case N_ATTRS: {
        NEED_NODE;
        JSValue arr = JS_NewArray(ctx);
        uint32_t i = 0;
        for (Attr *a = n->attrs; a; a = a->next) if (strncmp(a->name, "data-pz-", 8)) JS_SetPropertyUint32(ctx, arr, i++, str(ctx, a->name));
        return arr;
    }
    case N_CREATE: {
        int kind = 0;
        JS_ToInt32(ctx, &kind, argv[0]);
        const char *s = JS_ToCString(ctx, argv[1]);
        Node *c = NULL;
        if (kind == 0) { char *name = lower_arg(ctx, argv[1]); c = name ? dom_create_element(doc, name) : NULL; free(name); }
        else if (kind == 1) c = dom_create_text(doc, s ? s : "", s ? strlen(s) : 0);
        else if (kind == 2) c = dom_create_comment(doc, s ? s : "", s ? strlen(s) : 0);
        else { c = dom_create_element(doc, "div"); if (c) c->type = NODE_FRAGMENT; }
        JS_FreeCString(ctx, s);
        return c ? js_wrap_node(js, c) : JS_ThrowInternalError(ctx, "bellek yetmedi");
    }
    case N_INSERT: {
        NEED_NODE;
        if (!m) return JS_ThrowTypeError(ctx, "geçersiz düğüm");
        Node *ref = argc > 2 ? node_arg(argv[2]) : NULL;
        if (m->type == NODE_DOCUMENT || (n->type != NODE_ELEMENT && n->type != NODE_DOCUMENT && n->type != NODE_FRAGMENT) || dom_contains(m, n))
            return JS_ThrowTypeError(ctx, "bu düğüm buraya eklenemez");
        Node *scripts[16];
        int nscripts = 0;
        if (m->type == NODE_FRAGMENT) { for (Node *c = m->first_child; c; c = c->next) collect_script_nodes(c, scripts, &nscripts, 16, 0); }
        else collect_script_nodes(m, scripts, &nscripts, 16, 0);
        dom_insert_before(n, m, ref);
        if (dom_is_connected(n)) for (int i = 0; i < nscripts; i++) js_enqueue_script(js, scripts[i]);
        return JS_UNDEFINED;
    }
    case N_REMOVE: NEED_NODE; if (m) dom_remove_child(n, m); return JS_UNDEFINED;
    case N_CLONE: { NEED_NODE; Node *c = dom_clone(n, JS_ToBool(ctx, argv[1]) > 0); return c ? js_wrap_node(js, c) : JS_NULL; }
    case N_INNER: { NEED_NODE; Buf b = {0}; dom_serialize(n, &b, false); JSValue v = str(ctx, b.data); free(b.data); return v; }
    case N_OUTER: { NEED_NODE; Buf b = {0}; dom_serialize(n, &b, true); JSValue v = str(ctx, b.data); free(b.data); return v; }
    case N_SETINNER: {
        NEED_NODE;
        size_t len;
        const char *s = JS_ToCStringLen(ctx, &len, argv[1]);
        if (!s) return JS_EXCEPTION;
        while (n->first_child) dom_remove_child(n, n->first_child);
        if (n->tag == TAG_SCRIPT || n->tag == TAG_STYLE || n->tag == TAG_TEXTAREA || n->tag == TAG_TITLE) dom_set_text_content(n, s);
        else html_parse_fragment(doc, n, s, len);
        JS_FreeCString(ctx, s);
        return JS_UNDEFINED;
    }
    case N_QUERY: {
        NEED_NODE;
        const char *text = JS_ToCString(ctx, argv[1]);
        SelectorList *sel = text ? css_selectors_parse(text) : NULL;
        if (!sel) { JSValue e = JS_ThrowSyntaxError(ctx, "geçersiz seçici: %s", text ? text : ""); JS_FreeCString(ctx, text); return e; }
        JS_FreeCString(ctx, text);
        bool first = JS_ToBool(ctx, argv[2]) > 0;
        JSValue arr = first ? JS_UNDEFINED : JS_NewArray(ctx), found = JS_NULL;
        uint32_t count = 0;
        query_all(n, sel, first, ctx, js, arr, &count, &found, 0);
        css_selectors_free(sel);
        return first ? found : arr;
    }
    case N_MATCHES: case N_CLOSEST: {
        NEED_NODE;
        const char *text = JS_ToCString(ctx, argv[1]);
        SelectorList *sel = text ? css_selectors_parse(text) : NULL;
        if (!sel) { JSValue e = JS_ThrowSyntaxError(ctx, "geçersiz seçici: %s", text ? text : ""); JS_FreeCString(ctx, text); return e; }
        JS_FreeCString(ctx, text);
        JSValue r = magic == N_MATCHES ? JS_NewBool(ctx, css_selectors_match(sel, n)) : JS_NULL;
        if (magic == N_CLOSEST) for (Node *p = n; p; p = p->parent) if (css_selectors_match(sel, p)) { r = js_wrap_node(js, p); break; }
        css_selectors_free(sel);
        return r;
    }
    case N_BYID: {
        const char *id = JS_ToCString(ctx, argv[0]);
        Node *r = id ? dom_get_element_by_id(doc, id) : NULL;
        JS_FreeCString(ctx, id);
        return js_wrap_node(js, r);
    }
    case N_CONTAINS: NEED_NODE; return JS_NewBool(ctx, m && dom_contains(n, m));
    case N_CONNECTED: NEED_NODE; return JS_NewBool(ctx, dom_is_connected(n));
    case N_RECT: {
        NEED_NODE;
        ensure_layout(js);
        Rect r;
        if (!page_node_rect(js->page, n, &r)) return JS_NULL;
        JSValue a = JS_NewArray(ctx);
        JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, r.x)); JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, r.y));
        JS_SetPropertyUint32(ctx, a, 2, JS_NewInt32(ctx, r.w)); JS_SetPropertyUint32(ctx, a, 3, JS_NewInt32(ctx, r.h));
        return a;
    }
    case N_VALUE: NEED_NODE; return str(ctx, control_kind(n) != CT_NONE ? control_value(n) : dom_get_attr(n, "value"));
    case N_SETVALUE: {
        NEED_NODE;
        const char *v = JS_ToCString(ctx, argv[1]);
        if (v) {
            if (control_kind(n) == CT_SELECT) select_option(n, v);
            else if (control_kind(n) != CT_NONE) control_set_value(n, v);
            else dom_set_attr(n, "value", v);
        }
        JS_FreeCString(ctx, v);
        return JS_UNDEFINED;
    }
    case N_CHECKED: NEED_NODE; return JS_NewBool(ctx, control_checked(n));
    case N_FOCUS: {
        NEED_NODE;
        bool on = JS_ToBool(ctx, argv[1]) > 0;
        if (on && control_kind(n) != CT_NONE && control_kind(n) != CT_HIDDEN) { doc->focus = n; doc->caret = control_is_text(n) ? (int)strlen(control_value(n)) : 0; }
        else if (!on && doc->focus == n) doc->focus = NULL;
        return JS_UNDEFINED;
    }
    case N_ACTIVE: return js_wrap_node(js, doc->focus);
    case N_COMPUTED: NEED_NODE; return computed_style(js, n);
    case N_DOCPART: {
        int which = 0;
        JS_ToInt32(ctx, &which, argv[0]);
        if (which == 3) return str(ctx, doc->title);
        return js_wrap_node(js, which == 0 ? doc->html : which == 1 ? doc->head : which == 2 ? doc->body : doc->root);
    }
    case N_SETTITLE: {
        const char *t = JS_ToCString(ctx, argv[0]);
        if (!t) return JS_EXCEPTION;
        free(doc->title);
        doc->title = uf_strdup(t);
        Node *te = doc->head ? dom_first_by_tag(doc->head, TAG_TITLE) : NULL;
        if (!te && doc->head) { te = dom_create_element(doc, "title"); if (te) dom_append_child(doc->head, te); }
        if (te) dom_set_text_content(te, t);
        JS_FreeCString(ctx, t);
        return JS_UNDEFINED;
    }
    case N_TIMER: case N_RAF: {
        if (!JS_IsFunction(ctx, argv[0])) return JS_ThrowTypeError(ctx, "geri çağrı bir işlev olmalı");
        if (js->ntimers == js->timer_cap) {
            int cap = js->timer_cap ? js->timer_cap * 2 : 16;
            Timer *t = realloc(js->timers, sizeof(Timer) * (size_t)cap);
            if (!t) return JS_ThrowInternalError(ctx, "bellek yetmedi");
            js->timers = t;
            js->timer_cap = cap;
        }
        Timer *t = &js->timers[js->ntimers++];
        memset(t, 0, sizeof(*t));
        t->id = js->next_timer_id++;
        t->fn = JS_DupValue(ctx, argv[0]);
        int64_t now = uf_now_ms();
        if (magic == N_RAF) { t->raf = true; t->due = now + 16; }
        else {
            double delay = 0;
            JS_ToFloat64(ctx, &delay, argv[1]);
            if (!(delay >= 0)) delay = 0;
            if (delay > 2147483647.0) delay = 2147483647.0;
            bool repeat = JS_ToBool(ctx, argv[2]) > 0;
            t->due = now + (int64_t)delay;
            if (repeat) t->interval = delay < 4 ? 4 : (int)delay;
            uint32_t len = 0;
            if (argc > 3 && JS_IsArray(ctx, argv[3])) {
                JSValue l = JS_GetPropertyStr(ctx, argv[3], "length");
                JS_ToUint32(ctx, &len, l);
                JS_FreeValue(ctx, l);
                if (len > 16) len = 16;
                t->args = len ? malloc(sizeof(JSValue) * len) : NULL;
                t->nargs = t->args ? (int)len : 0;
                for (int i = 0; i < t->nargs; i++) t->args[i] = JS_GetPropertyUint32(ctx, argv[3], (uint32_t)i);
            }
        }
        return JS_NewInt32(ctx, t->id);
    }
    case N_CLEAR: {
        int id = 0;
        JS_ToInt32(ctx, &id, argv[0]);
        for (int i = 0; i < js->ntimers; i++) if (js->timers[i].id == id) {
            Timer t = js->timers[i];
            memmove(&js->timers[i], &js->timers[i + 1], sizeof(Timer) * (size_t)(--js->ntimers - i));
            JS_FreeValue(ctx, t.fn);
            for (int k = 0; k < t.nargs; k++) JS_FreeValue(ctx, t.args[k]);
            free(t.args);
            break;
        }
        return JS_UNDEFINED;
    }
    case N_LOG: {
        int level = 0;
        JS_ToInt32(ctx, &level, argv[0]);
        const char *s = JS_ToCString(ctx, argv[1]);
        js_log(js, level, s ? s : "");
        JS_FreeCString(ctx, s);
        return JS_UNDEFINED;
    }
    case N_FETCH: return do_fetch(js, ctx, argc, argv);
    case N_COOKIEGET: {
        CookieJar *j = jar_for(js->origin);
        Buf b = {0};
        for (int i = 0; j && i < j->n; i++) { if (i) buf_str(&b, "; "); buf_str(&b, j->name[i]); buf_ch(&b, '='); buf_str(&b, j->value[i]); }
        JSValue v = str(ctx, b.data);
        free(b.data);
        return v;
    }
    case N_COOKIESET: { const char *s = JS_ToCString(ctx, argv[0]); if (s) cookie_set(js->origin, s); JS_FreeCString(ctx, s); return JS_UNDEFINED; }
    case N_STORAGE: {
        const char *op = JS_ToCString(ctx, argv[0]), *key = argc > 1 && !JS_IsUndefined(argv[1]) ? JS_ToCString(ctx, argv[1]) : NULL;
        const char *val = argc > 2 && !JS_IsUndefined(argv[2]) ? JS_ToCString(ctx, argv[2]) : NULL;
        Store *st = store_for(js->origin);
        JSValue r = JS_NULL;
        if (!op || !st) { r = JS_NULL; goto storage_done; }
        if (!strcmp(op, "get")) { for (int i = 0; key && i < st->n; i++) if (!strcmp(st->key[i], key)) { r = str(ctx, st->value[i]); break; } }
        else if (!strcmp(op, "set")) {
            if (key && val && store_size(st) + strlen(key) + strlen(val) < 1024 * 1024) { store_add(st, key, val); store_save(st); r = JS_TRUE; } else r = JS_FALSE;
        } else if (!strcmp(op, "remove")) {
            for (int i = 0; key && i < st->n; i++) if (!strcmp(st->key[i], key)) {
                free(st->key[i]); free(st->value[i]);
                st->n--;
                st->key[i] = st->key[st->n]; st->value[i] = st->value[st->n];
                store_save(st);
                break;
            }
        } else if (!strcmp(op, "clear")) {
            for (int i = 0; i < st->n; i++) { free(st->key[i]); free(st->value[i]); }
            st->n = 0;
            store_save(st);
        } else if (!strcmp(op, "length")) r = JS_NewInt32(ctx, st->n);
        else if (!strcmp(op, "key")) { int i = 0; if (key) i = atoi(key); if (i >= 0 && i < st->n) r = str(ctx, st->key[i]); }
storage_done:
        JS_FreeCString(ctx, op); JS_FreeCString(ctx, key); JS_FreeCString(ctx, val);
        return r;
    }
    case N_NAVIGATE: {
        const char *u = JS_ToCString(ctx, argv[0]);
        int mode = 1;
        JS_ToInt32(ctx, &mode, argv[1]);
        if (u && !uf_prefix_i(u, "javascript:")) {
            if (mode == JS_NAV_RELOAD) { js->out.nav = mode; js->out.nav_url[0] = 0; }
            else if (resolve_into(js, u, js->out.nav_url, sizeof(js->out.nav_url))) js->out.nav = mode;
            free(js->out.nav_post);
            js->out.nav_post = NULL;
        }
        JS_FreeCString(ctx, u);
        return JS_UNDEFINED;
    }
    case N_HISTORY: { int d = 0; JS_ToInt32(ctx, &d, argv[0]); js->out.history_delta = d; return JS_UNDEFINED; }
    case N_PUSHSTATE: {
        const char *u = JS_ToCString(ctx, argv[0]);
        int replace = 0;
        JS_ToInt32(ctx, &replace, argv[1]);
        if (u && resolve_into(js, u, js->out.push_url, sizeof(js->out.push_url))) {
            js->out.push_mode = replace ? 2 : 1;
            snprintf(js->url, sizeof(js->url), "%s", js->out.push_url);
        }
        JS_FreeCString(ctx, u);
        return JS_UNDEFINED;
    }
    case N_DIALOG: {
        int kind = 0;
        JS_ToInt32(ctx, &kind, argv[0]);
        const char *msg = JS_ToCString(ctx, argv[1]), *init = argc > 2 && !JS_IsUndefined(argv[2]) ? JS_ToCString(ctx, argv[2]) : NULL;
        char out[600] = "";
        int64_t t0 = uf_now_ms();
        if (js->dialogs.dialog) js->dialogs.dialog(js->dialogs.ctx, kind, msg ? msg : "", init ? init : "", out, sizeof(out));
        else snprintf(out, sizeof(out), kind == 2 ? "\x01" : "0");
        js->deadline += uf_now_ms() - t0; /* the user's thinking time is not the script's */
        JS_FreeCString(ctx, msg); JS_FreeCString(ctx, init);
        if (kind == 0) return JS_UNDEFINED;
        if (kind == 1) return JS_NewBool(ctx, out[0] == '1');
        return out[0] == '\x01' ? JS_NULL : str(ctx, out);
    }
    case N_SCROLL: { int y = 0; JS_ToInt32(ctx, &y, argv[0]); js->out.scroll_y = y; js->out.scroll_set = true; js->sy = y; return JS_UNDEFINED; }
    case N_SCROLLINTO: NEED_NODE; js->out.scroll_into_view = n; return JS_UNDEFINED;
    case N_OPEN: {
        const char *u = JS_ToCString(ctx, argv[0]);
        if (u && *u && !uf_prefix_i(u, "javascript:")) resolve_into(js, u, js->out.open_url, sizeof(js->out.open_url));
        JS_FreeCString(ctx, u);
        return JS_UNDEFINED;
    }
    case N_ACTIVATE: NEED_NODE; js->out.activate = n; return JS_UNDEFINED;
    case N_SUBMIT: {
        NEED_NODE;
        char url[1100];
        char *body = NULL;
        if (form_request(js->page, n, NULL, url, sizeof(url), &body) && (js->local || uf_prefix_i(url, "http"))) {
            js->out.nav = JS_NAV_ASSIGN;
            snprintf(js->out.nav_url, sizeof(js->out.nav_url), "%s", url);
            free(js->out.nav_post);
            js->out.nav_post = body;
        }
        return JS_UNDEFINED;
    }
    case N_RESET: NEED_NODE; form_reset(n); return JS_UNDEFINED;
    case N_LISTEN: {
        const char *t = JS_ToCString(ctx, argv[0]);
        if (t) {
            if (!strcmp(t, "mousemove") || !strcmp(t, "mouseover") || !strcmp(t, "mouseout") || !strcmp(t, "mouseenter") || !strcmp(t, "mouseleave")) js->wants |= JSEV_MOUSEMOVE;
            else if (!strncmp(t, "key", 3)) js->wants |= JSEV_KEY;
            else if (!strcmp(t, "scroll")) js->wants |= JSEV_SCROLL;
            else if (!strcmp(t, "resize")) js->wants |= JSEV_RESIZE;
            else if (!strcmp(t, "click") || !strcmp(t, "mousedown") || !strcmp(t, "mouseup") || !strcmp(t, "dblclick")) js->wants |= JSEV_MOUSE;
        }
        JS_FreeCString(ctx, t);
        return JS_UNDEFINED;
    }
    case N_NOW: return JS_NewFloat64(ctx, (double)uf_now_ms());
    case N_VIEWPORT: {
        JSValue a = JS_NewArray(ctx);
        JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, js->vw)); JS_SetPropertyUint32(ctx, a, 1, JS_NewInt32(ctx, js->vh));
        JS_SetPropertyUint32(ctx, a, 2, JS_NewInt32(ctx, js->sx)); JS_SetPropertyUint32(ctx, a, 3, JS_NewInt32(ctx, js->sy));
        return a;
    }
    case N_LOCATION: return str(ctx, js->url);
    case N_CURRENT: return JS_DupValue(ctx, js->current_script);
    case N_RESOLVE: {
        const char *base = JS_ToCString(ctx, argv[0]), *ref = JS_ToCString(ctx, argv[1]);
        char out[1100];
        url_resolve(base ? base : "", ref ? ref : "", out, sizeof(out));
        JS_FreeCString(ctx, base); JS_FreeCString(ctx, ref);
        return str(ctx, out);
    }
    case N_ORIGIN: return str(ctx, js->origin);
    case N_PROTO: {
        const char *name = JS_ToCString(ctx, argv[0]);
        if (name && !strcmp(name, "#dispatch")) { JS_FreeValue(ctx, js->dispatch_fn); js->dispatch_fn = JS_DupValue(ctx, argv[1]); }
        else if (name) JS_SetPropertyStr(ctx, js->tagprotos, name, JS_DupValue(ctx, argv[1]));
        JS_FreeCString(ctx, name);
        return JS_UNDEFINED;
    }
    }
    #undef NEED_NODE
    return JS_UNDEFINED;
}

JSValue js_make_natives(JsPage *js) {
    JSContext *ctx = js->ctx;
    if (!node_class) JS_NewClassID(&node_class);
    JSClassDef def = {.class_name = "Node"};
    if (JS_NewClass(js->rt, node_class, &def) < 0) return JS_ThrowInternalError(ctx, "sınıf oluşturulamadı");
    JSValue o = JS_NewObject(ctx);
    static const char *const names[] = {
#define X(e, n, a) n,
        NATIVE_LIST(X)
#undef X
    };
    static const int args[] = {
#define X(e, n, a) a,
        NATIVE_LIST(X)
#undef X
    };
    for (int i = 0; i < N_COUNT; i++)
        JS_SetPropertyStr(ctx, o, names[i], JS_NewCFunctionMagic(ctx, native, names[i], args[i], JS_CFUNC_generic_magic, i));
    return o;
}
