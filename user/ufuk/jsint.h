#pragma once
/* Internal to the scripting layer (js.c and jsnative.c). */
#include "quickjs.h"
#include "jsapi.h"
#include "util.h"
#include "jsio.h"

typedef struct {
    int id;
    JSValue fn;
    JSValue *args;
    int nargs;
    int64_t due;
    int interval;               /* ms for setInterval, 0 for one shot */
    bool raf;
} Timer;

struct JsPage {
    JSRuntime *rt;
    JSContext *ctx;
    Page *page;
    char url[1100];
    char origin[200];
    bool local;                 /* the page itself is a local file: it may read local files */
    JsDialogs dialogs;
    JsOutcome out;
    JSValue tagprotos;          /* object: tag name -> prototype */
    JSValue dispatch_fn, current_script, on_error;
    Timer *timers;
    int ntimers, timer_cap, next_timer_id;
    int64_t deadline;
    bool interrupted, running_scripts;
    JsConsoleLine *lines;
    int nlines;
    uint32_t wants;
    int vw, vh, sx, sy;
    Node **queue;               /* script elements waiting to run */
    int nqueue, queue_cap;
    int task_depth;
};


void js_log(JsPage *js, int level, const char *text);
void js_report_exception(JsPage *js);
void js_task_begin(JsPage *js);
void js_task_end(JsPage *js);
JSValue js_call(JsPage *js, JSValueConst fn, JSValueConst self, int argc, JSValueConst *argv);
JSValue js_make_natives(JsPage *js);             /* the private object the prelude receives */
JSValue js_wrap_node(JsPage *js, Node *n);
void js_enqueue_script(JsPage *js, Node *script);
char *js_fetch_text(JsPage *js, const char *url, size_t *len, char *final, size_t final_size, int *status);
void js_free_node_bindings(JsPage *js);
