/* Page scripting core: runtime setup, time budget, timers, console, script execution and the
 * entry points the browser calls. The DOM and network bindings are in jsnative.c, the JavaScript side
 * of the bindings (classes, events, fetch, storage) in the prelude file loaded at startup. */
#include "jsint.h"
#include <stdio.h>

#define PRELUDE_PATH "Sistem:/Ayarlar/ufuk-js/prelude.js"
#define MEMORY_LIMIT (128UL * 1024 * 1024)
#define STACK_LIMIT (4UL * 1024 * 1024 - 512UL * 1024)
#define TASK_BUDGET_MS 3000
static int budget_ms = TASK_BUDGET_MS;
void js_set_time_budget(int ms) { budget_ms = ms; }
#define CONSOLE_MAX 500

static bool is_http(const char *u) { return uf_prefix_i(u, "http://") || uf_prefix_i(u, "https://"); }

/* ---------------------------------------------------------------- console */

void js_log(JsPage *js, int level, const char *text) {
    if (js->nlines == CONSOLE_MAX) {
        free(js->lines[0].text);
        memmove(&js->lines[0], &js->lines[1], sizeof(JsConsoleLine) * (CONSOLE_MAX - 1));
        js->nlines--;
    }
    if (!js->lines) js->lines = calloc(CONSOLE_MAX, sizeof(JsConsoleLine));
    if (!js->lines) return;
    char *copy = uf_strdup(text);
    if (!copy) return;
    js->lines[js->nlines++] = (JsConsoleLine){level, copy};
    js->out.console_changed = true;
}
int js_console_count(const JsPage *js) { return js->nlines; }
const JsConsoleLine *js_console_line(const JsPage *js, int i) { return i >= 0 && i < js->nlines ? &js->lines[i] : NULL; }
void js_console_clear(JsPage *js) {
    for (int i = 0; i < js->nlines; i++) free(js->lines[i].text);
    js->nlines = 0;
    js->out.console_changed = true;
}

void js_report_exception(JsPage *js) {
    JSContext *ctx = js->ctx;
    JSValue ex = JS_GetException(ctx);
    if (js->interrupted) {
        js_log(js, 3, "Betik zaman sınırını (3 saniye) aştığı için durduruldu.");
        JS_FreeValue(ctx, ex);
        return;
    }
    Buf b = {0};
    if (JS_IsError(ctx, ex)) {
        JSValue name = JS_GetPropertyStr(ctx, ex, "name"), msg = JS_GetPropertyStr(ctx, ex, "message"), stack = JS_GetPropertyStr(ctx, ex, "stack");
        const char *n = JS_ToCString(ctx, name), *m = JS_ToCString(ctx, msg);
        buf_str(&b, n ? n : "Error");
        buf_str(&b, ": ");
        buf_str(&b, m ? m : "");
        if (!JS_IsUndefined(stack)) {
            const char *s = JS_ToCString(ctx, stack);
            int lines = 0;
            for (const char *p = s ? s : ""; *p && lines < 3; ) { /* a few frames are enough */
                const char *e = strchr(p, '\n');
                buf_str(&b, "\n    ");
                buf_add(&b, p, e ? (size_t)(e - p) : strlen(p));
                lines++;
                p = e ? e + 1 : p + strlen(p);
            }
            JS_FreeCString(ctx, s);
        }
        JS_FreeCString(ctx, n); JS_FreeCString(ctx, m);
        JS_FreeValue(ctx, name); JS_FreeValue(ctx, msg); JS_FreeValue(ctx, stack);
    } else {
        const char *s = JS_ToCString(ctx, ex);
        buf_str(&b, "Yakalanmamış: ");
        buf_str(&b, s ? s : "?");
        JS_FreeCString(ctx, s);
    }
    js_log(js, 3, b.data ? b.data : "Hata");
    free(b.data);
    JS_FreeValue(ctx, ex);
}

/* ---------------------------------------------------------------- tasks */

static int interrupt_handler(JSRuntime *rt, void *opaque) {
    (void)rt;
    JsPage *js = opaque;
    if (uf_now_ms() <= js->deadline) return 0;
    js->interrupted = true;
    return 1;
}

void js_task_begin(JsPage *js) {
    if (js->task_depth++ == 0) { js->deadline = uf_now_ms() + budget_ms; js->interrupted = false; }
}

static void drain_jobs(JsPage *js) {
    JSContext *c;
    int r;
    while ((r = JS_ExecutePendingJob(js->rt, &c)) > 0) {}
    if (r < 0) js_report_exception(js);
}

static void run_script_element(JsPage *js, Node *s);

void js_task_end(JsPage *js) {
    if (--js->task_depth > 0) return;
    js->task_depth = 1; /* scripts and jobs below run inside this task */
    for (;;) {
        drain_jobs(js);
        if (!js->nqueue || js->running_scripts) break;
        Node *s = js->queue[0];
        memmove(js->queue, js->queue + 1, sizeof(Node *) * (size_t)(--js->nqueue));
        run_script_element(js, s);
    }
    js->task_depth = 0;
}

JSValue js_call(JsPage *js, JSValueConst fn, JSValueConst self, int argc, JSValueConst *argv) {
    JSValue r = JS_Call(js->ctx, fn, self, argc, argv);
    if (JS_IsException(r)) { js_report_exception(js); return JS_UNDEFINED; }
    return r;
}

static void rejection_tracker(JSContext *ctx, JSValueConst promise, JSValueConst reason, JS_BOOL is_handled, void *opaque) {
    (void)promise;
    JsPage *js = opaque;
    if (is_handled) return;
    Buf b = {0};
    buf_str(&b, "Yakalanmamış söz reddi: ");
    const char *s = JS_ToCString(ctx, reason);
    buf_str(&b, s ? s : "?");
    JS_FreeCString(ctx, s);
    JSValue stack = JS_IsObject(reason) ? JS_GetPropertyStr(ctx, reason, "stack") : JS_UNDEFINED;
    if (JS_IsString(stack)) {
        const char *st = JS_ToCString(ctx, stack);
        int lines = 0;
        for (const char *p = st ? st : ""; *p && lines < 3; lines++) {
            const char *e = strchr(p, '\n');
            buf_str(&b, "\n    ");
            buf_add(&b, p, e ? (size_t)(e - p) : strlen(p));
            p = e ? e + 1 : p + strlen(p);
        }
        JS_FreeCString(ctx, st);
    }
    JS_FreeValue(ctx, stack);
    js_log(js, 3, b.data ? b.data : "?");
    free(b.data);
}

/* ---------------------------------------------------------------- fetching text for scripts */

/* Local files are readable only from local pages: a remote page must not see the user's disk. */
char *js_fetch_text(JsPage *js, const char *url, size_t *len, char *final, size_t final_size, int *status) {
    char full[1100];
    url_resolve(js->page->doc && js->page->doc->base_url ? js->page->doc->base_url : js->url, url, full, sizeof(full));
    bool http = is_http(full);
    if (!http && (!js->local || strstr(full, "://") || uf_prefix_i(full, "javascript:") || uf_prefix_i(full, "data:"))) return NULL;
    if (!http) for (char *q = full; *q; q++) if (*q == '?' || *q == '#') { *q = 0; break; }
    struct fetch_result r;
    int64_t t0 = uf_now_ms();
    int rc = net_fetch(full, &r);
    js->deadline += uf_now_ms() - t0; /* waiting for the network is not the script's time */
    if (rc < 0 || r.status == 0 || !r.body) { fetch_free(&r); return NULL; }
    if (status) *status = r.status;
    if (final) snprintf(final, final_size, "%s", r.final_url[0] ? r.final_url : full);
    char *text = uf_strndup(r.body, r.length);
    if (len) *len = r.length;
    fetch_free(&r);
    return text;
}

/* ---------------------------------------------------------------- scripts */

static bool classic_type(const char *t) {
    if (!t || !*t) return true;
    static const char *const ok[] = {"text/javascript", "application/javascript", "text/ecmascript", "application/ecmascript",
        "text/jscript", "application/x-javascript", "text/x-javascript"};
    for (size_t i = 0; i < sizeof(ok) / sizeof(*ok); i++) if (!uf_strcasecmp(t, ok[i])) return true;
    return false;
}

static char *normalize_module(JSContext *ctx, const char *base, const char *name, void *opaque) {
    (void)opaque;
    char out[1100];
    url_resolve(base && *base ? base : "", name, out, sizeof(out));
    char *r = js_malloc(ctx, strlen(out) + 1);
    if (r) memcpy(r, out, strlen(out) + 1);
    return r;
}

static JSModuleDef *load_module(JSContext *ctx, const char *name, void *opaque) {
    JsPage *js = opaque;
    size_t len;
    char *src = js_fetch_text(js, name, &len, NULL, 0, NULL);
    if (!src) { JS_ThrowReferenceError(ctx, "modül yüklenemedi: %s", name); return NULL; }
    JSValue v = JS_Eval(ctx, src, len, name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    free(src);
    if (JS_IsException(v)) return NULL;
    JSModuleDef *m = JS_VALUE_GET_PTR(v);
    JS_FreeValue(ctx, v);
    return m;
}

static void run_script_element(JsPage *js, Node *s) {
    if (dom_get_attr(s, "data-pz-run") || !dom_is_connected(s)) return;
    const char *type = dom_get_attr(s, "type"), *src = dom_get_attr(s, "src");
    bool module = type && !uf_strcasecmp(type, "module");
    if ((!module && !classic_type(type)) || dom_get_attr(s, "nomodule")) return;
    uint32_t keep = s->doc->dirty;
    dom_set_attr(s, "data-pz-run", "1");
    s->doc->dirty = keep;
    char *code = NULL, name[1100];
    size_t len = 0;
    snprintf(name, sizeof(name), "%s", js->url);
    if (src && *src) {
        int status = 0;
        code = js_fetch_text(js, src, &len, name, sizeof(name), &status);
        if (!code || status >= 400) {
            char msg[1300];
            snprintf(msg, sizeof(msg), "Betik yüklenemedi: %s", src);
            js_log(js, 3, msg);
            free(code);
            return;
        }
    } else {
        code = dom_text_content(s);
        len = code ? strlen(code) : 0;
        if (!len) { free(code); return; }
    }
    JSContext *ctx = js->ctx;
    JS_FreeValue(ctx, js->current_script);
    js->current_script = js_wrap_node(js, s);
    JSValue r = JS_Eval(ctx, code, len, name, module ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL);
    free(code);
    if (JS_IsException(r)) js_report_exception(js);
    JS_FreeValue(ctx, r);
    JS_FreeValue(ctx, js->current_script);
    js->current_script = JS_NULL;
}

void js_enqueue_script(JsPage *js, Node *script) {
    if (dom_get_attr(script, "data-pz-run")) return;
    if (js->nqueue == js->queue_cap) {
        int cap = js->queue_cap ? js->queue_cap * 2 : 8;
        Node **q = realloc(js->queue, sizeof(Node *) * (size_t)cap);
        if (!q) return;
        js->queue = q;
        js->queue_cap = cap;
    }
    js->queue[js->nqueue++] = script;
}

static void collect_scripts(JsPage *js, Node *n, int depth) {
    for (Node *c = n->first_child; c && depth < 300; c = c->next) {
        if (c->type != NODE_ELEMENT) continue;
        if (c->tag == TAG_SCRIPT) js_enqueue_script(js, c);
        collect_scripts(js, c, depth + 1);
    }
}

bool js_page_needs_runtime(const Page *p) {
    if (!p->doc) return false;
    for (const Node *n = p->doc->all; n; n = n->all_next) {
        if (n->type != NODE_ELEMENT) continue;
        if (n->tag == TAG_SCRIPT) {
            const char *t = dom_get_attr(n, "type");
            if (!t || !*t || classic_type(t) || !uf_strcasecmp(t, "module")) return true;
        }
        for (const Attr *a = n->attrs; a; a = a->next) if (a->name[0] == 'o' && a->name[1] == 'n') return true;
    }
    return false;
}

/* ---------------------------------------------------------------- lifecycle */

static void set_origin(JsPage *js) {
    js->local = !is_http(js->url);
    if (js->local) { snprintf(js->origin, sizeof(js->origin), "yerel"); return; }
    const char *s = strstr(js->url, "://") + 3, *e = s;
    while (*e && *e != '/' && *e != '?' && *e != '#') e++;
    snprintf(js->origin, sizeof(js->origin), "%.*s%.*s", (int)(s - js->url), js->url, (int)(e - s), s);
}

void js_set_url(JsPage *js, const char *url) {
    if (!js) return;
    snprintf(js->url, sizeof(js->url), "%s", url);
}

JsPage *js_page_new(Page *page, const JsDialogs *dialogs) {
    size_t plen;
    char *prelude = uf_file_read(PRELUDE_PATH, &plen);
    if (!prelude) return NULL;
    JsPage *js = calloc(1, sizeof(*js));
    if (!js) { free(prelude); return NULL; }
    js->page = page;
    snprintf(js->url, sizeof(js->url), "%s", page->url);
    set_origin(js);
    if (dialogs) js->dialogs = *dialogs;
    js->next_timer_id = 1;
    js->current_script = JS_NULL;
    js->vw = page->viewport_w;
    js->vh = page->viewport_h;
    js->rt = JS_NewRuntime();
    if (!js->rt) { free(prelude); free(js); return NULL; }
    JS_SetMemoryLimit(js->rt, MEMORY_LIMIT);
    JS_SetMaxStackSize(js->rt, STACK_LIMIT);
    JS_SetInterruptHandler(js->rt, interrupt_handler, js);
    JS_SetHostPromiseRejectionTracker(js->rt, rejection_tracker, js);
    JS_SetModuleLoaderFunc(js->rt, normalize_module, load_module, js);
    js->ctx = JS_NewContext(js->rt);
    if (!js->ctx) { JS_FreeRuntime(js->rt); free(prelude); free(js); return NULL; }
    JS_SetContextOpaque(js->ctx, js);
    if (page->doc) { page->doc->scripting = true; page->doc->dirty |= DIRTY_STYLE | DIRTY_LAYOUT; }
    js->tagprotos = JS_NewObject(js->ctx);
    js->dispatch_fn = JS_UNDEFINED;
    bool ok = false;
    JSValue natives = js_make_natives(js);
    if (!JS_IsException(natives)) {
        js_task_begin(js);
        JSValue fn = JS_Eval(js->ctx, prelude, plen, PRELUDE_PATH, JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(fn)) js_report_exception(js);
        else {
            JSValue r = JS_Call(js->ctx, fn, JS_UNDEFINED, 1, &natives);
            if (JS_IsException(r)) js_report_exception(js); else ok = true;
            JS_FreeValue(js->ctx, r);
        }
        JS_FreeValue(js->ctx, fn);
        js_task_end(js);
    } else js_report_exception(js);
    JS_FreeValue(js->ctx, natives);
    free(prelude);
    if (!ok) { js_page_free(js); return NULL; }
    return js;
}

static void free_timer(JsPage *js, Timer *t) {
    JS_FreeValue(js->ctx, t->fn);
    for (int i = 0; i < t->nargs; i++) JS_FreeValue(js->ctx, t->args[i]);
    free(t->args);
}

void js_page_free(JsPage *js) {
    if (!js) return;
    for (int i = 0; i < js->ntimers; i++) free_timer(js, &js->timers[i]);
    free(js->timers);
    js_free_node_bindings(js);
    JS_FreeValue(js->ctx, js->tagprotos);
    JS_FreeValue(js->ctx, js->dispatch_fn);
    JS_FreeValue(js->ctx, js->current_script);
    JS_FreeContext(js->ctx);
    JS_FreeRuntime(js->rt);
    js_console_clear(js);
    free(js->lines);
    free(js->queue);
    free(js->out.nav_post);
    free(js);
}

void js_run_page(JsPage *js) {
    if (!js) return;
    collect_scripts(js, js->page->doc->root, 0);
    js->running_scripts = true;
    while (js->nqueue) { /* each script is a task of its own, with its own time budget */
        Node *s = js->queue[0];
        memmove(js->queue, js->queue + 1, sizeof(Node *) * (size_t)(--js->nqueue));
        js_task_begin(js);
        run_script_element(js, s);
        js_task_end(js);
    }
    js->running_scripts = false;
    js_dispatch(js, NULL, "pz:ready", NULL); /* readyState interactive, DOMContentLoaded, complete, load */
}

/* ---------------------------------------------------------------- events */

bool js_dispatch(JsPage *js, Node *target, const char *type, const JsEventInit *init) {
    if (!js || JS_IsUndefined(js->dispatch_fn)) return true;
    JSContext *ctx = js->ctx;
    js_task_begin(js);
    JSValue o = JS_NewObject(ctx);
    if (init) {
        if (init->key) JS_SetPropertyStr(ctx, o, "key", JS_NewString(ctx, init->key));
        if (init->code) JS_SetPropertyStr(ctx, o, "code", JS_NewString(ctx, init->code));
        if (init->input_data) JS_SetPropertyStr(ctx, o, "data", JS_NewString(ctx, init->input_data));
        JS_SetPropertyStr(ctx, o, "ctrlKey", JS_NewBool(ctx, init->mods & JSMOD_CTRL));
        JS_SetPropertyStr(ctx, o, "shiftKey", JS_NewBool(ctx, init->mods & JSMOD_SHIFT));
        JS_SetPropertyStr(ctx, o, "altKey", JS_NewBool(ctx, init->mods & JSMOD_ALT));
        JS_SetPropertyStr(ctx, o, "metaKey", JS_NewBool(ctx, init->mods & JSMOD_META));
        JS_SetPropertyStr(ctx, o, "clientX", JS_NewInt32(ctx, init->x));
        JS_SetPropertyStr(ctx, o, "clientY", JS_NewInt32(ctx, init->y));
        JS_SetPropertyStr(ctx, o, "button", JS_NewInt32(ctx, init->button));
        JS_SetPropertyStr(ctx, o, "buttons", JS_NewInt32(ctx, init->buttons));
        JS_SetPropertyStr(ctx, o, "detail", JS_NewInt32(ctx, init->detail));
    }
    JSValue argv[3] = {target ? js_wrap_node(js, target) : JS_NULL, JS_NewString(ctx, type), o};
    JSValue r = js_call(js, js->dispatch_fn, JS_UNDEFINED, 3, argv);
    bool prevented = JS_IsBool(r) && !JS_ToBool(ctx, r);
    for (int i = 0; i < 3; i++) JS_FreeValue(ctx, argv[i]);
    JS_FreeValue(ctx, r);
    js_task_end(js);
    return !prevented;
}

bool js_wants(const JsPage *js, int mask) { return js && (js->wants & (uint32_t)mask); }
JsOutcome *js_outcome(JsPage *js) { return &js->out; }
void js_outcome_clear(JsPage *js) {
    free(js->out.nav_post);
    bool console = js->out.console_changed;
    memset(&js->out, 0, sizeof(js->out));
    js->out.console_changed = console;
}

void js_set_viewport(JsPage *js, int w, int h, int sx, int sy) {
    if (!js) return;
    js->vw = w; js->vh = h; js->sx = sx; js->sy = sy;
}

/* ---------------------------------------------------------------- timers */

int js_next_timeout(JsPage *js, bool visible) {
    if (!js) return -1;
    int64_t best = -1, now = uf_now_ms();
    for (int i = 0; i < js->ntimers; i++) {
        if (js->timers[i].raf && !visible) continue;
        if (best < 0 || js->timers[i].due < best) best = js->timers[i].due;
    }
    if (best < 0) return -1;
    return best <= now ? 0 : (int)(best - now);
}

bool js_tick(JsPage *js, bool visible) {
    if (!js) return false;
    bool ran = false;
    for (int guard = 0; guard < 40; guard++) {
        int64_t now = uf_now_ms();
        int pick = -1;
        for (int i = 0; i < js->ntimers; i++) {
            Timer *t = &js->timers[i];
            if (t->due > now || (t->raf && !visible)) continue;
            if (pick < 0 || t->due < js->timers[pick].due) pick = i;
        }
        if (pick < 0) return ran;
        ran = true;
        Timer t = js->timers[pick];
        if (t.interval > 0) js->timers[pick].due = (now > t.due + t.interval ? now : t.due) + t.interval;
        else memmove(&js->timers[pick], &js->timers[pick + 1], sizeof(Timer) * (size_t)(--js->ntimers - pick));
        js_task_begin(js);
        JSContext *ctx = js->ctx;
        JSValue g = JS_GetGlobalObject(ctx), fn = JS_DupValue(ctx, t.fn);
        JSValue *args = t.nargs ? malloc(sizeof(JSValue) * (size_t)t.nargs) : NULL;
        for (int i = 0; args && i < t.nargs; i++) args[i] = JS_DupValue(ctx, t.args[i]); /* the callback may clear its own timer */
        JSValue ts = JS_NewFloat64(ctx, (double)now);
        JSValue r = t.raf ? js_call(js, fn, g, 1, &ts) : js_call(js, fn, g, args ? t.nargs : 0, args);
        JS_FreeValue(ctx, r);
        JS_FreeValue(ctx, ts);
        for (int i = 0; args && i < t.nargs; i++) JS_FreeValue(ctx, args[i]);
        free(args);
        JS_FreeValue(ctx, fn);
        JS_FreeValue(ctx, g);
        js_task_end(js);
        if (t.interval <= 0) free_timer(js, &t);
    }
    return ran;
}

/* ---------------------------------------------------------------- developer console */

void js_console_eval(JsPage *js, const char *code) {
    if (!js) return;
    JSContext *ctx = js->ctx;
    js_log(js, 4, code);
    js_task_begin(js);
    JSValue v = JS_Eval(ctx, code, strlen(code), "<konsol>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) js_report_exception(js);
    else {
        JSValue fmt = JS_GetPropertyStr(ctx, js->tagprotos, "#format");
        JSValue s = JS_IsFunction(ctx, fmt) ? js_call(js, fmt, JS_UNDEFINED, 1, &v) : JS_ToString(ctx, v);
        const char *t = JS_ToCString(ctx, s);
        js_log(js, 5, t ? t : "");
        JS_FreeCString(ctx, t);
        JS_FreeValue(ctx, s);
        JS_FreeValue(ctx, fmt);
    }
    JS_FreeValue(ctx, v);
    js_task_end(js);
}
