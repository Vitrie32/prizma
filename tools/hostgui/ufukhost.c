/* Host test tool for the Ufuk engine, no desktop needed.
 *   ufukhost render page.html out.ppm [width height scroll]   lay out and paint one page
 *   (set PZ_PAGE_URL to give the page an address, PZ_FAKE_WEB=dir to replay a saved site, see tlsstub.c)
 *   ufukhost fuzz seed rounds page.html...                    feed mutated and truncated pages through
 *                                                             parser, CSS, layout, painting and forms
 * Run it from an empty scratch directory (the host kernel stub keeps its mailbox files there) with
 * PZ_HOST_ROOT pointing at the staged Sistem: volume. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "../../user/ufuk/ufuk.h"
#include "../../user/ufuk/jsapi.h"

static char *slurp(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)n + 1);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(buf); return NULL; }
    fclose(f);
    buf[n] = 0;
    *len = (size_t)n;
    return buf;
}

static void stub_dialog(void *ctx, int kind, const char *message, const char *initial, char *out, size_t size) {
    (void)ctx; (void)message;
    snprintf(out, size, "%s", kind == 1 ? "1" : kind == 2 ? initial : "");
}

static Page *load(const char *data, size_t len, int width, int height) {
    Page *p = page_new(getenv("PZ_PAGE_URL") ? getenv("PZ_PAGE_URL") : "Sistem:/Ayarlar/ufuk-test/x.html");
    page_set_html(p, data, len, NULL);
    page_fetch_styles(p);
    page_layout(p, width, height);
    return p;
}

/* Runs the page's scripts and then its timers for up to `ms` of virtual time; console output goes to
 * stdout when `show` is set. The page is laid out again afterwards, like the browser does. */
static JsPage *run_scripts(Page *p, int width, int height, int ms, bool show, bool keep) {
    if (!js_page_needs_runtime(p)) return NULL;
    JsDialogs dialogs = {NULL, stub_dialog};
    JsPage *js = js_page_new(p, &dialogs);
    if (!js) { if (show) printf("(JS çalışma zamanı başlatılamadı)\n"); return NULL; }
    js_set_viewport(js, width, height, 0, 0);
    js_run_page(js);
    for (int waited = 0; waited < ms; waited += 5) {
        int t = js_next_timeout(js, true);
        if (t < 0) break;
        struct timespec ts = {0, 5 * 1000000L};
        nanosleep(&ts, NULL);
        js_tick(js, true);
    }
    page_layout(p, width, height);
    if (show) {
        const JsOutcome *o = js_outcome(js);
        if (o->nav) printf("[yönlendirme] %s\n", o->nav_url);
        if (o->push_mode) printf("[pushState] %s\n", o->push_url);
        for (int i = 0; i < js_console_count(js); i++) {
            static const char *const names[] = {"log", "info", "uyarı", "hata", ">", "="};
            const JsConsoleLine *l = js_console_line(js, i);
            printf("[%s] %s\n", names[l->level], l->text);
        }
    }
    if (keep) return js;
    js_page_free(js);
    return NULL;
}

static int render(int argc, char **argv) {
    if (argc < 4) return 2;
    int w = argc > 4 ? atoi(argv[4]) : 960, h = argc > 5 ? atoi(argv[5]) : 700, scroll = argc > 6 ? atoi(argv[6]) : 0;
    size_t len;
    char *html = slurp(argv[2], &len);
    if (!html) { fprintf(stderr, "cannot read %s\n", argv[2]); return 1; }
    Page *p = load(html, len, w, h);
    run_scripts(p, w, h, 4000, true, false);
    while (page_fetch_next_image(p)) { /* images load from files only on the host */ }
    page_layout(p, w, h);
    Color *px = malloc((size_t)w * h * 4);
    Canvas c = canvas(px, w, h, w);
    page_paint(p, c, BOX(0, 0, w, h), scroll);
    FILE *f = fopen(argv[3], "wb");
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) { unsigned char rgb[3] = {px[i] >> 16, px[i] >> 8, px[i]}; fwrite(rgb, 1, 3, f); }
    fclose(f);
    printf("height %d title \"%s\"\n", page_height(p), p->doc->title ? p->doc->title : "");
    free(px);
    page_free(p);
    free(html);
    return 0;
}

static uint64_t rng_state = 88172645463325252ull;
static uint32_t rnd(void) { rng_state ^= rng_state << 13; rng_state ^= rng_state >> 7; rng_state ^= rng_state << 17; return (uint32_t)(rng_state >> 11); }

/* Everything a browser does with a page, at several sizes. */
static void exercise(const char *data, size_t len) {
    static const int widths[] = {40, 320, 900, 2400};
    Page *p = load(data, len, widths[rnd() % 4], 600);
    JsPage *js = run_scripts(p, 700, 500, 60, false, true);
    for (int i = 0; i < 4; i++) {
        page_layout(p, widths[i], 500);
        Canvas c = canvas(malloc((size_t)widths[i] * 300 * 4), widths[i], 300, widths[i]);
        int scroll = (int)(rnd() % (unsigned)(page_height(p) + 100)) - 20;
        page_paint(p, c, BOX(0, 0, widths[i], 300), scroll);
        page_paint(p, c, BOX(5, 7, widths[i] / 2, 100), 0);
        free(c.pixels);
        page_hit(p, (int)(rnd() % 3000), (int)(rnd() % 5000), NULL);
    }
    if (js) { /* the page's scripts see input: clicks, keys and typing at random elements, then console code */
        Node *all[64];
        int n = 0;
        for (Node *q = p->doc->all; q && n < 64; q = q->all_next) if (q->type == NODE_ELEMENT) all[n++] = q;
        static const char *const types[] = {"click", "mousedown", "keydown", "input", "change", "focus", "submit", "dblclick", "contextmenu", "scroll"};
        JsEventInit init = {.key = "a", .code = "KeyA", .x = 5, .y = 7};
        for (int i = 0; n && i < 12; i++) js_dispatch(js, all[rnd() % (unsigned)n], types[rnd() % 10], &init);
        js_dispatch(js, NULL, "resize", NULL);
        js_console_eval(js, "document.body ? document.body.innerHTML.length : -1");
        js_console_eval(js, "[...document.querySelectorAll('input,button,a')].forEach(function (e) { e.click(); e.focus(); })");
        if (rnd() % 8 == 0) js_console_eval(js, "while (true) {}");
        js_tick(js, true);
        js_outcome_clear(js);
        page_layout(p, 700, 500);
    }
    page_find(p, "a");
    page_find_step(p, 1);
    page_find(p, "zz");
    Document *d = p->doc;
    for (Node *n = d->root->first_child; n; n = n->next) {
        /* Mutate the tree the way a script would, then lay out again. */
        Node *t = dom_create_text(d, "x", 1);
        if (n->type == NODE_ELEMENT) { dom_append_child(n, t); dom_set_attr(n, "style", "display:inline-block;width:50%"); }
    }
    page_layout(p, 700, 500);
    Node *form = dom_first_by_tag(d->root, TAG_FORM);
    if (form) {
        char url[1200];
        char *body;
        if (form_request(p, form, NULL, url, sizeof(url), &body)) free(body);
        form_reset(form);
    }
    Node *input = dom_first_by_tag(d->root, TAG_INPUT);
    if (input) { control_set_value(input, "test"); control_click(p, input); d->focus = input; d->caret = 2; page_layout(p, 700, 500); }
    js_page_free(js);
    page_free(p);
}

static void mutate(char *buf, size_t *len, size_t cap) {
    static const char *const bits[] = {"<table>", "</table>", "<td>", "<div style=\"float:left;margin:-5px auto\">", "</p>", "<span>", "<a href=x>",
        "<style>*{margin:1e9px}</style>", "<li>", "<select><option>", "<textarea>", "<!--", "-->", "&#x", "&amp", "<![CDATA[", "<pre>", "\n", "<br>",
        "<img src=data:image/png;base64,AAAA width=99999 height=3>",
        "<script>document.body.innerHTML='<p>'+document.title+'<b>x</b>';</script>", "<script>var e=document.querySelector('*');if(e.parentNode)e.parentNode.removeChild(e);</script>",
        "<script>for(var i=0;i<1e9;i++);</script>", "<script>document.documentElement.innerHTML='<body><table><tr><td>1';</script>",
        "<script>fetch('x').then(function(r){return r.text()}).then(console.log);</script>",
        "<script>setInterval(function(){document.body.appendChild(document.createElement('div'))},1);</script>",
        "<script>history.pushState(0,'','/x');location.hash='a';localStorage.setItem('a',1);document.cookie='a=b';</script>",
        "<script>document.querySelectorAll('*').forEach(function(n){n.style.color='red';n.className+=' z';n.dataset.a=1;n.getBoundingClientRect();});</script>",
        "<script>var d=document.createElement('script');d.textContent='window.q=1';document.body.appendChild(d);</script>",
        "<script>document.body.addEventListener('click',function(e){e.stopPropagation()});document.body.click();alert(1);</script>",
        "<script>JSON.parse('{');</script>", "<script>x=>x</script>", "<script type=module>import 'x';</script>", "onclick=\"this.remove()\"", "<input type=text name=q>", "<tr><td colspan=999 rowspan=999>", "{", "}", "@media (min-width:1px){", "<h1>"};
    switch (rnd() % 5) {
    case 0: if (*len) *len = rnd() % *len; break; /* truncate */
    case 1: for (int i = 0; i < 8 && *len; i++) buf[rnd() % *len] = (char)rnd(); break;
    case 2: case 3: {
        const char *b = bits[rnd() % (sizeof(bits) / sizeof(*bits))];
        size_t bl = strlen(b), at = *len ? rnd() % *len : 0;
        if (*len + bl < cap) { memmove(buf + at + bl, buf + at, *len - at); memcpy(buf + at, b, bl); *len += bl; }
        break;
    }
    default: { size_t from = *len ? rnd() % *len : 0, n = *len > from ? rnd() % (*len - from) : 0;
               if (*len + n < cap && n) { memmove(buf + from + n, buf + from, *len - from); memmove(buf + from, buf + (rnd() % (*len - n)), n); *len += n; } }
    }
}

static int fuzz(int argc, char **argv) {
    if (argc < 5) return 2;
    rng_state ^= (uint64_t)atoll(argv[2]) * 0x9e3779b97f4a7c15ull;
    int rounds = atoi(argv[3]), runs = 0;
    js_set_time_budget(80); /* endless loops in mutated scripts must not stall the run */
    for (int a = 4; a < argc; a++) {
        size_t len;
        char *orig = slurp(argv[a], &len);
        if (!orig) { fprintf(stderr, "cannot read %s\n", argv[a]); return 1; }
        size_t cap = len * 2 + 65536;
        char *buf = malloc(cap + 1);
        exercise(orig, len); runs++;
        for (int r = 0; r < rounds; r++) {
            memcpy(buf, orig, len);
            size_t n = len;
            int muts = 1 + (int)(rnd() % 4);
            for (int m = 0; m < muts; m++) mutate(buf, &n, cap);
            buf[n] = 0;
            exercise(buf, n); runs++;
        }
        /* Pure garbage of the same size, and every prefix length on a coarse grid. */
        for (size_t i = 0; i < len && i < cap; i++) buf[i] = (char)rnd();
        exercise(buf, len); runs++;
        for (size_t cut = 0; cut < len; cut += len / 24 + 1) { exercise(orig, cut); runs++; }
        free(buf);
        free(orig);
        printf("ok %s\n", argv[a]);
    }
    printf("FUZZ PASS (%d runs)\n", runs);
    return 0;
}

/* The host kernel stub leaves a mailbox pair in the working directory; tidy it up. */
static void remove_mailbox(void) {
    char name[64];
    snprintf(name, sizeof(name), "pid.%d", (int)getpid());
    remove(name);
    snprintf(name, sizeof(name), "out.%d", (int)getpid());
    remove(name);
}

int main(int argc, char **argv) {
    atexit(remove_mailbox);
    setenv("PZ_START", "0", 1);
    if (!getenv("PZ_HOST_ROOT")) setenv("PZ_HOST_ROOT", "/nonexistent", 1);
    if (!getenv("PZ_HOST_BIN")) setenv("PZ_HOST_BIN", "/nonexistent", 1);
    if (!webfont_load()) { fprintf(stderr, "web.pzf not found under PZ_HOST_ROOT\n"); return 1; }
    int rc = argc > 1 && !strcmp(argv[1], "render") ? render(argc, argv) : argc > 1 && !strcmp(argv[1], "fuzz") ? fuzz(argc, argv) : 2;
    if (rc == 2) fprintf(stderr, "usage: ufukhost render in.html out.ppm [w h scroll] | fuzz seed rounds files...\n");
    return rc;
}
