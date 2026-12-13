#pragma once
/* Page scripting: one QuickJS runtime per page, bound to the page's DOM. The UI talks to it only
 * through this interface (no QuickJS types leak out). Requests a script makes that would replace the
 * page (navigation, history, form submission) are recorded in JsOutcome and carried out by the UI
 * after the script has returned, because they destroy the runtime the script runs in. */
#include "ufuk.h"

typedef struct JsPage JsPage;

enum { JS_NAV_NONE, JS_NAV_ASSIGN, JS_NAV_REPLACE, JS_NAV_RELOAD };
typedef struct {
    int nav;                    /* JS_NAV_* */
    char nav_url[1100];
    char *nav_post;             /* malloc'd form body for a POST */
    int history_delta;          /* history.back() = -1, forward() = 1, go(n) */
    int push_mode;              /* 1 pushState, 2 replaceState */
    char push_url[1100];
    char open_url[1100];        /* window.open */
    int scroll_y;               /* window.scrollTo */
    bool scroll_set;
    Node *activate;             /* element.click(): do the default action of this element */
    Node *scroll_into_view;
    bool console_changed;
} JsOutcome;

/* Modal dialogs: kind 0 alert, 1 confirm, 2 prompt. For confirm, the answer is "1" or "0" in out;
 * for prompt, the text, or "\x01" when cancelled. */
typedef struct {
    void *ctx;
    void (*dialog)(void *ctx, int kind, const char *message, const char *initial, char *out, size_t out_size);
} JsDialogs;

enum { JSEV_MOUSEMOVE = 1, JSEV_KEY = 2, JSEV_SCROLL = 4, JSEV_RESIZE = 8, JSEV_MOUSE = 16 };
enum { JSMOD_CTRL = 1, JSMOD_SHIFT = 2, JSMOD_ALT = 4, JSMOD_META = 8 };
typedef struct {
    const char *key, *code, *input_data;
    int mods, x, y, button, buttons, detail;
} JsEventInit;

typedef struct { int level; char *text; } JsConsoleLine; /* level 0 log, 1 info, 2 warn, 3 error, 4 input, 5 result */

/* True when the page has something to run: a script element or an on* attribute. */
bool js_page_needs_runtime(const Page *p);
JsPage *js_page_new(Page *page, const JsDialogs *dialogs);
void js_page_free(JsPage *js);                     /* before page_free: it releases every node binding */
/* Runs the scripts in document order, then DOMContentLoaded and load. */
void js_run_page(JsPage *js);
/* Dispatches an event to target (NULL = window). Returns false when a handler called preventDefault. */
bool js_dispatch(JsPage *js, Node *target, const char *type, const JsEventInit *init);
/* Milliseconds until the next timer is due (0 = now), -1 when nothing is scheduled. Animation
 * frames only count while visible. */
int js_next_timeout(JsPage *js, bool visible);
bool js_tick(JsPage *js, bool visible);              /* true when a callback ran */
bool js_wants(const JsPage *js, int mask);
void js_set_viewport(JsPage *js, int w, int h, int scroll_x, int scroll_y);
JsOutcome *js_outcome(JsPage *js);
void js_outcome_clear(JsPage *js);
/* Developer console. */
int js_console_count(const JsPage *js);
const JsConsoleLine *js_console_line(const JsPage *js, int i);
void js_console_clear(JsPage *js);
void js_console_eval(JsPage *js, const char *code);
/* Keeps the page's address in sync after history.pushState or a fragment change. */
void js_set_url(JsPage *js, const char *url);
/* Per-task time budget in milliseconds (default 3000); the fuzz harness shortens it. */
void js_set_time_budget(int ms);
