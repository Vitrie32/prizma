/* CSS: parser, selector matching, cascade and computed style.
 * Anything not understood is skipped (declarations, rules and at-rules), never fatal. */
#include "ufuk.h"
#include "util.h"

/* ---------------------------------------------------------------- properties */

#define PROP_LIST(X) \
    X(DISPLAY,"display") X(COLOR,"color") X(BG_COLOR,"background-color") X(BACKGROUND,"background") \
    X(FONT_SIZE,"font-size") X(FONT_WEIGHT,"font-weight") X(FONT_STYLE,"font-style") \
    X(FONT_FAMILY,"font-family") X(FONT,"font") X(TEXT_ALIGN,"text-align") \
    X(TEXT_DECORATION,"text-decoration") X(TEXT_DECORATION_LINE,"text-decoration-line") \
    X(TEXT_TRANSFORM,"text-transform") X(TEXT_INDENT,"text-indent") X(MARGIN,"margin") \
    X(MARGIN0,"margin-top") X(MARGIN1,"margin-right") X(MARGIN2,"margin-bottom") X(MARGIN3,"margin-left") \
    X(PADDING,"padding") X(PADDING0,"padding-top") X(PADDING1,"padding-right") \
    X(PADDING2,"padding-bottom") X(PADDING3,"padding-left") X(BORDER,"border") \
    X(BORDER_SIDE0,"border-top") X(BORDER_SIDE1,"border-right") X(BORDER_SIDE2,"border-bottom") \
    X(BORDER_SIDE3,"border-left") X(BORDER_WIDTH,"border-width") X(BORDER_STYLE,"border-style") \
    X(BORDER_COLOR,"border-color") X(BW0,"border-top-width") X(BW1,"border-right-width") \
    X(BW2,"border-bottom-width") X(BW3,"border-left-width") X(BS0,"border-top-style") \
    X(BS1,"border-right-style") X(BS2,"border-bottom-style") X(BS3,"border-left-style") \
    X(BC0,"border-top-color") X(BC1,"border-right-color") X(BC2,"border-bottom-color") \
    X(BC3,"border-left-color") X(WIDTH,"width") X(HEIGHT,"height") X(MAX_WIDTH,"max-width") \
    X(MIN_WIDTH,"min-width") X(MIN_HEIGHT,"min-height") X(LINE_HEIGHT,"line-height") \
    X(WHITE_SPACE,"white-space") X(LIST_STYLE,"list-style") X(LIST_STYLE_TYPE,"list-style-type") \
    X(VALIGN,"vertical-align") X(VISIBILITY,"visibility") X(BORDER_COLLAPSE,"border-collapse") \
    X(BORDER_RADIUS,"border-radius") X(BORDER_SPACING,"border-spacing") X(POSITION,"position") \
    X(INSET0,"top") X(INSET1,"right") X(INSET2,"bottom") X(INSET3,"left") X(INSET,"inset") X(FLEX_DIRECTION,"flex-direction") \
    X(OVERFLOW,"overflow") X(OVERFLOW_X,"overflow-x") X(OVERFLOW_Y,"overflow-y") X(FLOAT,"float") X(CLEAR,"clear") X(Z_INDEX,"z-index") \
    X(BOX_SIZING,"box-sizing") X(MAX_HEIGHT,"max-height") X(FLEX,"flex") X(FLEX_GROW,"flex-grow") X(FLEX_SHRINK,"flex-shrink") \
    X(FLEX_BASIS,"flex-basis") X(FLEX_WRAP,"flex-wrap") X(FLEX_FLOW,"flex-flow") X(JUSTIFY,"justify-content") X(ALIGN_ITEMS,"align-items") \
    X(ALIGN_SELF,"align-self") X(GAP,"gap") X(ROW_GAP,"row-gap") X(COLUMN_GAP,"column-gap") X(ORDER,"order") X(FILL,"fill") \
    X(STROKE,"stroke") X(STROKE_WIDTH,"stroke-width") X(MARGIN_INLINE,"margin-inline") X(MARGIN_BLOCK,"margin-block") \
    X(PADDING_INLINE,"padding-inline") X(PADDING_BLOCK,"padding-block") X(MARGIN_IS,"margin-inline-start") X(MARGIN_IE,"margin-inline-end") \
    X(PADDING_IS,"padding-inline-start") X(PADDING_IE,"padding-inline-end") X(MARGIN_BS,"margin-block-start") X(MARGIN_BE,"margin-block-end") \
    X(PADDING_BS,"padding-block-start") X(PADDING_BE,"padding-block-end") X(BACKGROUND_IMAGE,"background-image") X(BG_POSITION,"background-position") X(BG_REPEAT,"background-repeat") X(BG_SIZE,"background-size")

enum Prop {
    P_NONE = 0,
#define X(e, n) P_##e,
    PROP_LIST(X)
#undef X
    P_COUNT
};
static const char *const prop_names[] = {
    "",
#define X(e, n) n,
    PROP_LIST(X)
#undef X
};

static int prop_from_name(const char *s, size_t n) {
    for (int i = 1; i < P_COUNT; i++)
        if (strlen(prop_names[i]) == n && !memcmp(prop_names[i], s, n)) return i;
    return P_NONE;
}

typedef struct { uint8_t prop, important; const char *value; } Decl;

/* ---------------------------------------------------------------- selectors */

enum { PS_FIRST = 1, PS_LAST = 2, PS_ONLY = 4, PS_LINK = 8, PS_ROOT = 16, PS_EMPTY = 32, PS_NEVER = 64, PS_NTH = 128,
       PS_CHECKED = 256, PS_DISABLED = 512, PS_ENABLED = 1024, PS_FOCUS = 2048 };
enum { AT_EXISTS, AT_EQ, AT_INCLUDES, AT_PREFIX, AT_SUFFIX, AT_SUBSTR, AT_DASH };
typedef struct { const char *name, *value; uint8_t op; } AttrSel;
typedef struct Compound {
    int tag;
    const char *tagname, *id;
    const char **classes;
    int nclasses, nattrs;
    AttrSel *attrs;
    uint16_t pseudo;
    int nth_a, nth_b;
    struct Compound *not;
    char comb;                  /* relation to the previous (left) compound: ' ' '>' '+' '~' */
} Compound;
typedef struct { Compound *parts; int n; uint32_t spec; } Selector;

struct Rule {
    Selector sel;
    const Decl *decls;
    int ndecls;
    uint16_t min_w, max_w;      /* @media width bounds, 0 = none */
    uint8_t origin;
    uint8_t key_kind;           /* 1 tag, 2 id, 3 class, 0 none: cheap pre-filter on the last compound */
    int key_tag;
    const char *key_str;
};

static bool ident_char(int c) { return uf_alnum(c) || c == '-' || c == '_' || (unsigned char)c >= 0x80 || c == '\\'; }

static const char *read_ident(const char *s, const char *e, Arena *a, const char **out) {
    const char *b = s;
    Buf tmp = {0};
    while (s < e && ident_char(*s)) {
        if (*s == '\\' && s + 1 < e) { buf_ch(&tmp, s[1]); s += 2; continue; }
        buf_ch(&tmp, *s++);
    }
    *out = s > b && tmp.data ? arena_strndup(a, tmp.data, tmp.len) : NULL;
    free(tmp.data);
    return s;
}

static bool parse_nth(const char *s, const char *e, int *a_out, int *b_out) {
    char buf[32];
    size_t n = 0;
    for (; s < e && n < sizeof(buf) - 1; s++) if (!uf_space(*s)) buf[n++] = (char)uf_lower((unsigned char)*s);
    buf[n] = 0;
    if (!strcmp(buf, "odd")) { *a_out = 2; *b_out = 1; return true; }
    if (!strcmp(buf, "even")) { *a_out = 2; *b_out = 0; return true; }
    char *np = buf;
    while (*np && *np != 'n') np++;
    if (!*np) { *a_out = 0; *b_out = atoi(buf); return n > 0; }
    *np = 0;
    int a = !buf[0] || !strcmp(buf, "+") ? 1 : !strcmp(buf, "-") ? -1 : atoi(buf);
    *a_out = a;
    *b_out = np[1] ? atoi(np + 1) : 0;
    return true;
}

static const char *parse_compound(const char *s, const char *e, Arena *a, Compound *c, bool *ok) {
    const char *classes[16];
    AttrSel attrs[8];
    bool any = false;
    *ok = true;
    if (s < e && *s == '*') { s++; any = true; }
    else if (s < e && ident_char(*s)) {
        const char *name;
        s = read_ident(s, e, a, &name);
        if (name) {
            char *low = arena_strndup(a, name, strlen(name));
            for (char *p = low; low && *p; p++) *p = (char)uf_lower((unsigned char)*p);
            c->tagname = low;
            c->tag = low ? dom_tag_from_name(low) : 0;
            if (c->tag) c->tagname = NULL;
            any = true;
        }
    }
    while (s < e && *s != ' ' && *s != '>' && *s != '+' && *s != '~' && *s != ',' && *s != '\t' && *s != '\n') {
        if (*s == '#') {
            s = read_ident(s + 1, e, a, &c->id);
            if (!c->id) { *ok = false; return s; }
        } else if (*s == '.') {
            const char *name;
            s = read_ident(s + 1, e, a, &name);
            if (!name || c->nclasses >= 16) { *ok = false; return s; }
            classes[c->nclasses++] = name;
        } else if (*s == '[') {
            const char *close = s;
            while (close < e && *close != ']') close++;
            if (close >= e || c->nattrs >= 8) { *ok = false; return e; }
            const char *p = uf_skip_space(s + 1), *nm;
            p = read_ident(p, close, a, &nm);
            if (!nm) { *ok = false; return close + 1; }
            AttrSel *at = &attrs[c->nattrs++];
            for (char *q = (char *)nm; *q; q++) *q = (char)uf_lower((unsigned char)*q);
            at->name = nm; at->value = NULL; at->op = AT_EXISTS;
            p = uf_skip_space(p);
            if (p < close) {
                static const struct { const char *tok; uint8_t op; } ops[] = {
                    {"~=", AT_INCLUDES}, {"|=", AT_DASH}, {"^=", AT_PREFIX}, {"$=", AT_SUFFIX}, {"*=", AT_SUBSTR}, {"=", AT_EQ}};
                bool found = false;
                for (int i = 0; i < 6 && !found; i++) {
                    size_t l = strlen(ops[i].tok);
                    if (!strncmp(p, ops[i].tok, l)) { at->op = ops[i].op; p += l; found = true; }
                }
                if (!found) { *ok = false; return close + 1; }
                p = uf_skip_space(p);
                if (p < close && (*p == '"' || *p == '\'')) {
                    char q = *p++;
                    const char *vb = p;
                    while (p < close && *p != q) p++;
                    at->value = arena_strndup(a, vb, (size_t)(p - vb));
                } else {
                    const char *vb = p;
                    while (p < close && !uf_space(*p)) p++;
                    at->value = arena_strndup(a, vb, (size_t)(p - vb));
                }
            }
            s = close + 1;
        } else if (*s == ':') {
            if (s + 1 < e && s[1] == ':') { *ok = false; return e; } /* pseudo-elements: no generated content */
            const char *name;
            s = read_ident(s + 1, e, a, &name);
            if (!name) { *ok = false; return s; }
            if (!strcmp(name, "first-child")) c->pseudo |= PS_FIRST;
            else if (!strcmp(name, "last-child")) c->pseudo |= PS_LAST;
            else if (!strcmp(name, "only-child")) c->pseudo |= PS_ONLY;
            else if (!strcmp(name, "link") || !strcmp(name, "any-link")) c->pseudo |= PS_LINK;
            else if (!strcmp(name, "root")) c->pseudo |= PS_ROOT;
            else if (!strcmp(name, "empty")) c->pseudo |= PS_EMPTY;
            else if (!strcmp(name, "checked")) c->pseudo |= PS_CHECKED;
            else if (!strcmp(name, "disabled")) c->pseudo |= PS_DISABLED;
            else if (!strcmp(name, "enabled")) c->pseudo |= PS_ENABLED;
            else if (!strcmp(name, "focus")) c->pseudo |= PS_FOCUS;
            else if (!strcmp(name, "hover") || !strcmp(name, "active") || !strcmp(name, "visited") ||
                     !strcmp(name, "focus-within") || !strcmp(name, "target")) c->pseudo |= PS_NEVER;
            else if (!strcmp(name, "not") || !strcmp(name, "nth-child")) {
                if (s >= e || *s != '(') { *ok = false; return s; }
                const char *close = s;
                int depth = 0;
                for (; close < e; close++) {
                    if (*close == '(') depth++;
                    if (*close == ')' && --depth == 0) break;
                }
                if (close >= e) { *ok = false; return e; }
                if (name[0] == 'n' && name[1] == 'o' && name[2] == 't') {
                    Compound *inner = arena_alloc(a, sizeof(*inner));
                    bool iok;
                    if (!inner) { *ok = false; return e; }
                    const char *after = parse_compound(uf_skip_space(s + 1), close, a, inner, &iok);
                    if (!iok || uf_skip_space(after) != close) { *ok = false; return close + 1; }
                    c->not = inner;
                } else {
                    if (!parse_nth(s + 1, close, &c->nth_a, &c->nth_b)) { *ok = false; return close + 1; }
                    c->pseudo |= PS_NTH;
                }
                s = close + 1;
            } else { *ok = false; return s; }
        } else break;
        any = true;
    }
    if (!any) *ok = false;
    if (c->nclasses) {
        c->classes = arena_alloc(a, sizeof(char *) * (size_t)c->nclasses);
        if (c->classes) memcpy(c->classes, classes, sizeof(char *) * (size_t)c->nclasses);
        else *ok = false;
    }
    if (c->nattrs) {
        c->attrs = arena_alloc(a, sizeof(AttrSel) * (size_t)c->nattrs);
        if (c->attrs) memcpy(c->attrs, attrs, sizeof(AttrSel) * (size_t)c->nattrs);
        else *ok = false;
    }
    return s;
}

static bool parse_selector(Arena *a, const char *s, const char *e, Selector *out) {
    Compound parts[16];
    int n = 0;
    uint32_t ids = 0, classes = 0, tags = 0;
    char comb = 0;
    memset(parts, 0, sizeof(parts));
    s = uf_skip_space(s);
    while (s < e) {
        if (n >= 16) return false;
        bool ok;
        const char *next = parse_compound(s, e, a, &parts[n], &ok);
        if (!ok || next == s) return false;
        parts[n].comb = n ? (comb ? comb : ' ') : 0;
        ids += parts[n].id != NULL;
        classes += (uint32_t)parts[n].nclasses + (uint32_t)parts[n].nattrs + (parts[n].pseudo ? 1u : 0u) + (parts[n].not ? 1u : 0u);
        tags += parts[n].tag || parts[n].tagname;
        n++;
        s = next;
        comb = 0;
        const char *after = uf_skip_space(s);
        if (after < e && (*after == '>' || *after == '+' || *after == '~')) {
            comb = *after;
            after = uf_skip_space(after + 1);
        }
        if (after >= e && comb) return false;
        s = after;
    }
    if (!n) return false;
    out->parts = arena_alloc(a, sizeof(Compound) * (size_t)n);
    if (!out->parts) return false;
    memcpy(out->parts, parts, sizeof(Compound) * (size_t)n);
    out->n = n;
    out->spec = (ids > 255 ? 255 : ids) << 16 | (classes > 255 ? 255 : classes) << 8 | (tags > 255 ? 255 : tags);
    return true;
}

static Node *parent_element(const Node *n) {
    Node *p = n->parent;
    return p && p->type == NODE_ELEMENT ? p : NULL;
}
static Node *prev_element(const Node *n) {
    for (Node *p = n->prev; p; p = p->prev) if (p->type == NODE_ELEMENT) return p;
    return NULL;
}
static Node *next_element(const Node *n) {
    for (Node *p = n->next; p; p = p->next) if (p->type == NODE_ELEMENT) return p;
    return NULL;
}

static bool match_attr(const AttrSel *at, const Node *n) {
    const char *v = dom_get_attr(n, at->name);
    if (!v) return false;
    if (at->op == AT_EXISTS) return true;
    size_t vl = strlen(v), al = strlen(at->value);
    switch (at->op) {
    case AT_EQ: return !strcmp(v, at->value);
    case AT_PREFIX: return al && vl >= al && !memcmp(v, at->value, al);
    case AT_SUFFIX: return al && vl >= al && !memcmp(v + vl - al, at->value, al);
    case AT_SUBSTR: return al && strstr(v, at->value);
    case AT_DASH: return !strcmp(v, at->value) || (vl > al && !memcmp(v, at->value, al) && v[al] == '-');
    case AT_INCLUDES: {
        while (*v) {
            v = uf_skip_space(v);
            const char *w = v;
            while (*v && !uf_space(*v)) v++;
            if ((size_t)(v - w) == al && !memcmp(w, at->value, al)) return true;
        }
        return false;
    }
    }
    return false;
}

static bool match_compound(const Compound *c, const Node *n) {
    if (c->tag ? n->tag != c->tag : (c->tagname && (n->tag || strcmp(n->name, c->tagname)))) return false;
    if (c->id) { const char *v = dom_get_attr(n, "id"); if (!v || strcmp(v, c->id)) return false; }
    for (int i = 0; i < c->nclasses; i++) if (!dom_has_class(n, c->classes[i])) return false;
    for (int i = 0; i < c->nattrs; i++) if (!match_attr(&c->attrs[i], n)) return false;
    if (c->pseudo) {
        if (c->pseudo & PS_NEVER) return false;
        if ((c->pseudo & PS_LINK) && !(n->tag == TAG_A && dom_get_attr(n, "href"))) return false;
        if ((c->pseudo & PS_ROOT) && !(n->parent && n->parent->type == NODE_DOCUMENT)) return false;
        if ((c->pseudo & (PS_FIRST | PS_ONLY)) && prev_element(n)) return false;
        if ((c->pseudo & (PS_LAST | PS_ONLY)) && next_element(n)) return false;
        if ((c->pseudo & PS_EMPTY) && n->first_child) return false;
        if ((c->pseudo & PS_CHECKED) && !dom_get_attr(n, "checked") && !dom_get_attr(n, "selected")) return false;
        if ((c->pseudo & PS_DISABLED) && !dom_get_attr(n, "disabled")) return false;
        if ((c->pseudo & PS_ENABLED) && (dom_get_attr(n, "disabled") || control_kind(n) == CT_NONE)) return false;
        if ((c->pseudo & PS_FOCUS) && n->doc->focus != n) return false;
        if (c->pseudo & PS_NTH) {
            int idx = 1;
            for (const Node *p = prev_element(n); p; p = prev_element(p)) idx++;
            int d = idx - c->nth_b;
            if (c->nth_a == 0 ? d != 0 : (d % c->nth_a != 0 || d / c->nth_a < 0)) return false;
        }
    }
    if (c->not && match_compound(c->not, n)) return false;
    return true;
}

static bool match_from(const Selector *s, int i, const Node *n) {
    if (!match_compound(&s->parts[i], n)) return false;
    if (!i) return true;
    switch (s->parts[i].comb) {
    case '>': { Node *p = parent_element(n); return p && match_from(s, i - 1, p); }
    case '+': { Node *p = prev_element(n); return p && match_from(s, i - 1, p); }
    case '~': for (Node *p = prev_element(n); p; p = prev_element(p)) if (match_from(s, i - 1, p)) return true; return false;
    default: for (Node *p = parent_element(n); p; p = parent_element(p)) if (match_from(s, i - 1, p)) return true; return false;
    }
}

/* ---------------------------------------------------------------- selector lists (querySelector) */

struct SelectorList { Selector *sels; int n; Arena arena; };

SelectorList *css_selectors_parse(const char *text) {
    SelectorList *l = calloc(1, sizeof(*l));
    if (!l) return NULL;
    const char *e = text + strlen(text), *q = text;
    int cap = 0;
    while (q <= e) {
        const char *part = q;
        int paren = 0;
        while (q < e && (*q != ',' || paren)) {
            if (*q == '(' || *q == '[') paren++;
            if (*q == ')' || *q == ']') paren--;
            q++;
        }
        if (l->n == cap) {
            cap = cap ? cap * 2 : 4;
            Selector *s = realloc(l->sels, sizeof(Selector) * (size_t)cap);
            if (!s) { css_selectors_free(l); return NULL; }
            l->sels = s;
        }
        if (!parse_selector(&l->arena, part, q, &l->sels[l->n])) { css_selectors_free(l); return NULL; }
        l->n++;
        q++;
    }
    return l;
}

bool css_selectors_match(const SelectorList *l, const Node *n) {
    if (n->type != NODE_ELEMENT) return false;
    for (int i = 0; i < l->n; i++) if (match_from(&l->sels[i], l->sels[i].n - 1, n)) return true;
    return false;
}

void css_selectors_free(SelectorList *l) {
    if (!l) return;
    arena_free(&l->arena);
    free(l->sels);
    free(l);
}

/* ---------------------------------------------------------------- sheet parsing */

static void *grow_rules(Sheet *sh) {
    if (sh->count < sh->cap) return sh->rules;
    int cap = sh->cap ? sh->cap * 2 : 64;
    Rule *r = realloc(sh->rules, sizeof(Rule) * (size_t)cap);
    if (!r) return NULL;
    sh->rules = r;
    sh->cap = cap;
    return r;
}

static const char *skip_block(const char *s, const char *e) { /* s at '{'; returns after the matching '}' */
    int depth = 0;
    for (; s < e; s++) {
        if (*s == '"' || *s == '\'') {
            char q = *s++;
            while (s < e && *s != q) { if (*s == '\\') s++; s++; }
        } else if (*s == '{') depth++;
        else if (*s == '}' && --depth == 0) return s + 1;
    }
    return e;
}

static int parse_decls(Arena *a, const char *s, const char *e, Decl *out, int cap) {
    int n = 0;
    while (s < e && n < cap) {
        const char *start = s;
        int paren = 0;
        while (s < e && (*s != ';' || paren)) {
            if (*s == '"' || *s == '\'') {
                char q = *s++;
                while (s < e && *s != q) { if (*s == '\\') s++; s++; }
            } else if (*s == '(') paren++;
            else if (*s == ')' && paren) paren--;
            if (s < e) s++;
        }
        const char *end = s;
        if (s < e) s++;
        const char *colon = start;
        while (colon < end && *colon != ':') colon++;
        if (colon >= end) continue;
        const char *nb = uf_skip_space(start), *ne = colon;
        while (ne > nb && uf_space(ne[-1])) ne--;
        char name[40];
        size_t nl = (size_t)(ne - nb);
        if (nl == 0 || nl >= sizeof(name)) continue;
        for (size_t i = 0; i < nl; i++) name[i] = (char)uf_lower((unsigned char)nb[i]);
        int prop = prop_from_name(name, nl);
        if (!prop) continue;
        const char *vb = uf_skip_space(colon + 1), *ve = end;
        while (ve > vb && uf_space(ve[-1])) ve--;
        bool important = false;
        if (ve - vb >= 10) {
            const char *bang = ve - 10;
            while (bang > vb && uf_space(bang[-1])) bang--;
            const char *imp = ve - 9;
            if (ve - vb >= 10 && !uf_strncasecmp(imp, "important", 9) && bang < ve - 9) {
                const char *b2 = ve - 9;
                while (b2 > vb && uf_space(b2[-1])) b2--;
                if (b2 > vb && b2[-1] == '!') { important = true; ve = b2 - 1; while (ve > vb && uf_space(ve[-1])) ve--; }
            }
        }
        if (ve <= vb) continue;
        if (uf_memmem_i(vb, (size_t)(ve - vb), "var(", 4) || uf_memmem_i(vb, (size_t)(ve - vb), "calc(", 5)) continue;
        out[n].prop = (uint8_t)prop;
        out[n].important = important;
        out[n].value = arena_strndup(a, vb, (size_t)(ve - vb));
        if (out[n].value) n++;
    }
    return n;
}

static void add_rule(Sheet *sh, Arena *a, const Selector *sel, const Decl *decls, int nd, int origin, int min_w, int max_w) {
    if (!grow_rules(sh)) return;
    Rule *r = &sh->rules[sh->count++];
    memset(r, 0, sizeof(*r));
    r->sel = *sel;
    r->decls = decls;
    r->ndecls = nd;
    r->origin = (uint8_t)origin;
    r->min_w = (uint16_t)min_w;
    r->max_w = (uint16_t)max_w;
    const Compound *last = &sel->parts[sel->n - 1];
    if (last->id) { r->key_kind = 2; r->key_str = last->id; }
    else if (last->nclasses) { r->key_kind = 3; r->key_str = last->classes[0]; }
    else if (last->tag) { r->key_kind = 1; r->key_tag = last->tag; }
    else if (last->tagname) { r->key_kind = 4; r->key_str = last->tagname; }
    (void)a;
}

static void parse_rules(Sheet *sh, Arena *a, const char *s, const char *e, int origin, int min_w, int max_w, int depth) {
    while (s < e) {
        s = uf_skip_space(s);
        if (s >= e) break;
        if (*s == '}' || *s == ';') { s++; continue; }
        if (*s == '@') {
            const char *name = s + 1, *p = name;
            while (p < e && (uf_alpha(*p) || *p == '-')) p++;
            size_t nl = (size_t)(p - name);
            const char *prelude = p;
            while (p < e && *p != '{' && *p != ';') {
                if (*p == '"' || *p == '\'') { char q = *p++; while (p < e && *p != q) p++; }
                if (p < e) p++;
            }
            if (p >= e || *p == ';') { s = p < e ? p + 1 : e; continue; }
            const char *block_end = skip_block(p, e);
            if (depth < 4 && ((nl == 5 && !uf_strncasecmp(name, "media", 5)) || (nl == 8 && !uf_strncasecmp(name, "supports", 8)))) {
                bool take = true;
                int lo = min_w, hi = max_w;
                if (nl == 5) {
                    size_t pl = (size_t)(p - prelude);
                    bool screenish = !uf_memmem_i(prelude, pl, "print", 5) || uf_memmem_i(prelude, pl, "screen", 6) ||
                                     uf_memmem_i(prelude, pl, "all", 3);
                    if (!screenish || uf_memmem_i(prelude, pl, "prefers-color-scheme: dark", 26) ||
                        uf_memmem_i(prelude, pl, "prefers-color-scheme:dark", 25)) take = false;
                    static const struct { const char *key; bool is_min; } keys[] = {{"min-width", true}, {"max-width", false}};
                    for (int k = 0; k < 2 && take; k++) {
                        const char *f = uf_memmem_i(prelude, pl, keys[k].key, strlen(keys[k].key));
                        if (!f) continue;
                        f += strlen(keys[k].key);
                        f = uf_skip_space(f);
                        if (*f != ':') continue;
                        f = uf_skip_space(f + 1);
                        float v = 0;
                        while (uf_digit(*f)) v = v * 10 + (float)(*f++ - '0');
                        if (*f == '.') { f++; float sc = 0.1f; while (uf_digit(*f)) { v += sc * (float)(*f++ - '0'); sc /= 10; } }
                        if (!uf_strncasecmp(f, "em", 2) || !uf_strncasecmp(f, "rem", 3)) v *= 16;
                        int px = (int)v;
                        if (keys[k].is_min) lo = px > lo ? px : lo;
                        else hi = hi && hi < px ? hi : px;
                    }
                }
                if (take) parse_rules(sh, a, p + 1, block_end > p + 1 ? block_end - 1 : block_end, origin, lo, hi, depth + 1);
            }
            s = block_end;
            continue;
        }
        const char *brace = s;
        while (brace < e && *brace != '{') {
            if (*brace == '"' || *brace == '\'') { char q = *brace++; while (brace < e && *brace != q) brace++; }
            if (brace < e) brace++;
        }
        if (brace >= e) break;
        const char *end = skip_block(brace, e);
        Decl tmp[256];
        int nd = parse_decls(a, brace + 1, end > brace + 1 ? end - 1 : end, tmp, 256);
        Decl *decls = NULL;
        if (nd) {
            decls = arena_alloc(a, sizeof(Decl) * (size_t)nd);
            if (decls) memcpy(decls, tmp, sizeof(Decl) * (size_t)nd);
        }
        /* One rule per selector of the comma list. */
        const char *q = s;
        while (q < brace && decls) {
            const char *part = q;
            int paren = 0;
            while (q < brace && (*q != ',' || paren)) {
                if (*q == '(' || *q == '[') paren++;
                if (*q == ')' || *q == ']') paren--;
                q++;
            }
            Selector sel;
            if (parse_selector(a, part, q, &sel)) add_rule(sh, a, &sel, decls, nd, origin, min_w, max_w);
            if (q < brace) q++;
        }
        s = end;
    }
}

Sheet *css_parse(const char *css, size_t len, int origin) {
    Sheet *sh = calloc(1, sizeof(*sh));
    if (!sh) return NULL;
    Arena *a = calloc(1, sizeof(*a));
    if (!a) { free(sh); return NULL; }
    sh->arena = a;
    /* Comments and the old HTML comment markers become spaces first. */
    char *text = arena_alloc(a, len + 1);
    if (!text) return sh;
    size_t o = 0;
    for (size_t i = 0; i < len; i++) {
        if (css[i] == '/' && i + 1 < len && css[i + 1] == '*') {
            i += 2;
            while (i + 1 < len && !(css[i] == '*' && css[i + 1] == '/')) i++;
            i++;
            text[o++] = ' ';
        } else if (css[i] == '<' && i + 3 < len && !memcmp(css + i, "<!--", 4)) { i += 3; text[o++] = ' '; }
        else if (css[i] == '-' && i + 2 < len && !memcmp(css + i, "-->", 3)) { i += 2; text[o++] = ' '; }
        else text[o++] = css[i];
    }
    parse_rules(sh, a, text, text + o, origin, 0, 0, 0);
    return sh;
}

void css_free(Sheet *s) {
    while (s) {
        Sheet *next = s->next;
        if (s->arena) { arena_free(s->arena); free(s->arena); }
        free(s->rules);
        free(s);
        s = next;
    }
}

char **css_imports(const char *css, size_t len) {
    char **list = calloc(9, sizeof(char *));
    int n = 0;
    const char *p = css, *end = css + len;
    while (list && n < 8 && p < end) {
        const char *f = uf_memmem_i(p, (size_t)(end - p), "@import", 7);
        if (!f) break;
        f = uf_skip_space(f + 7);
        const char *b = NULL, *x = NULL;
        if (!uf_strncasecmp(f, "url(", 4)) {
            b = uf_skip_space(f + 4);
            if (*b == '"' || *b == '\'') { char q = *b++; x = b; while (x < end && *x != q) x++; }
            else { x = b; while (x < end && *x != ')' && !uf_space(*x)) x++; }
        } else if (*f == '"' || *f == '\'') { char q = *f; b = f + 1; x = b; while (x < end && *x != q) x++; }
        if (b && x > b) list[n++] = uf_strndup(b, (size_t)(x - b));
        p = f + 1;
    }
    return list;
}

/* ---------------------------------------------------------------- values */

static const struct { const char *name; uint32_t rgb; } named_colors[] = {
    {"aliceblue",0xf0f8ff},{"antiquewhite",0xfaebd7},{"aqua",0x00ffff},{"aquamarine",0x7fffd4},{"azure",0xf0ffff},
    {"beige",0xf5f5dc},{"bisque",0xffe4c4},{"black",0x000000},{"blanchedalmond",0xffebcd},{"blue",0x0000ff},
    {"blueviolet",0x8a2be2},{"brown",0xa52a2a},{"burlywood",0xdeb887},{"cadetblue",0x5f9ea0},{"chartreuse",0x7fff00},
    {"chocolate",0xd2691e},{"coral",0xff7f50},{"cornflowerblue",0x6495ed},{"cornsilk",0xfff8dc},{"crimson",0xdc143c},
    {"cyan",0x00ffff},{"darkblue",0x00008b},{"darkcyan",0x008b8b},{"darkgoldenrod",0xb8860b},{"darkgray",0xa9a9a9},
    {"darkgreen",0x006400},{"darkgrey",0xa9a9a9},{"darkkhaki",0xbdb76b},{"darkmagenta",0x8b008b},
    {"darkolivegreen",0x556b2f},{"darkorange",0xff8c00},{"darkorchid",0x9932cc},{"darkred",0x8b0000},
    {"darksalmon",0xe9967a},{"darkseagreen",0x8fbc8f},{"darkslateblue",0x483d8b},{"darkslategray",0x2f4f4f},
    {"darkslategrey",0x2f4f4f},{"darkturquoise",0x00ced1},{"darkviolet",0x9400d3},{"deeppink",0xff1493},
    {"deepskyblue",0x00bfff},{"dimgray",0x696969},{"dimgrey",0x696969},{"dodgerblue",0x1e90ff},{"firebrick",0xb22222},
    {"floralwhite",0xfffaf0},{"forestgreen",0x228b22},{"fuchsia",0xff00ff},{"gainsboro",0xdcdcdc},
    {"ghostwhite",0xf8f8ff},{"gold",0xffd700},{"goldenrod",0xdaa520},{"gray",0x808080},{"green",0x008000},
    {"greenyellow",0xadff2f},{"grey",0x808080},{"honeydew",0xf0fff0},{"hotpink",0xff69b4},{"indianred",0xcd5c5c},
    {"indigo",0x4b0082},{"ivory",0xfffff0},{"khaki",0xf0e68c},{"lavender",0xe6e6fa},{"lavenderblush",0xfff0f5},
    {"lawngreen",0x7cfc00},{"lemonchiffon",0xfffacd},{"lightblue",0xadd8e6},{"lightcoral",0xf08080},
    {"lightcyan",0xe0ffff},{"lightgoldenrodyellow",0xfafad2},{"lightgray",0xd3d3d3},{"lightgreen",0x90ee90},
    {"lightgrey",0xd3d3d3},{"lightpink",0xffb6c1},{"lightsalmon",0xffa07a},{"lightseagreen",0x20b2aa},
    {"lightskyblue",0x87cefa},{"lightslategray",0x778899},{"lightslategrey",0x778899},{"lightsteelblue",0xb0c4de},
    {"lightyellow",0xffffe0},{"lime",0x00ff00},{"limegreen",0x32cd32},{"linen",0xfaf0e6},{"magenta",0xff00ff},
    {"maroon",0x800000},{"mediumaquamarine",0x66cdaa},{"mediumblue",0x0000cd},{"mediumorchid",0xba55d3},
    {"mediumpurple",0x9370db},{"mediumseagreen",0x3cb371},{"mediumslateblue",0x7b68ee},{"mediumspringgreen",0x00fa9a},
    {"mediumturquoise",0x48d1cc},{"mediumvioletred",0xc71585},{"midnightblue",0x191970},{"mintcream",0xf5fffa},
    {"mistyrose",0xffe4e1},{"moccasin",0xffe4b5},{"navajowhite",0xffdead},{"navy",0x000080},{"oldlace",0xfdf5e6},
    {"olive",0x808000},{"olivedrab",0x6b8e23},{"orange",0xffa500},{"orangered",0xff4500},{"orchid",0xda70d6},
    {"palegoldenrod",0xeee8aa},{"palegreen",0x98fb98},{"paleturquoise",0xafeeee},{"palevioletred",0xdb7093},
    {"papayawhip",0xffefd5},{"peachpuff",0xffdab9},{"peru",0xcd853f},{"pink",0xffc0cb},{"plum",0xdda0dd},
    {"powderblue",0xb0e0e6},{"purple",0x800080},{"rebeccapurple",0x663399},{"red",0xff0000},{"rosybrown",0xbc8f8f},
    {"royalblue",0x4169e1},{"saddlebrown",0x8b4513},{"salmon",0xfa8072},{"sandybrown",0xf4a460},{"seagreen",0x2e8b57},
    {"seashell",0xfff5ee},{"sienna",0xa0522d},{"silver",0xc0c0c0},{"skyblue",0x87ceeb},{"slateblue",0x6a5acd},
    {"slategray",0x708090},{"slategrey",0x708090},{"snow",0xfffafa},{"springgreen",0x00ff7f},{"steelblue",0x4682b4},
    {"tan",0xd2b48c},{"teal",0x008080},{"thistle",0xd8bfd8},{"tomato",0xff6347},{"turquoise",0x40e0d0},
    {"violet",0xee82ee},{"wheat",0xf5deb3},{"white",0xffffff},{"whitesmoke",0xf5f5f5},{"yellow",0xffff00},
    {"yellowgreen",0x9acd32},
};

static float parse_number(const char **sp, bool *ok) {
    const char *s = *sp;
    float sign = 1, v = 0;
    bool digits = false;
    if (*s == '-') { sign = -1; s++; } else if (*s == '+') s++;
    while (uf_digit(*s)) { v = v * 10 + (float)(*s++ - '0'); digits = true; }
    if (*s == '.') {
        s++;
        float sc = 0.1f;
        while (uf_digit(*s)) { v += sc * (float)(*s++ - '0'); sc /= 10; digits = true; }
    }
    *ok = digits;
    *sp = s;
    return sign * v;
}

static int clamp255(float v) { return v < 0 ? 0 : v > 255 ? 255 : (int)(v + 0.5f); }

static uint32_t hsl_to_rgb(float h, float s, float l) {
    h = h - 360.0f * (float)(int)(h / 360.0f);
    if (h < 0) h += 360;
    float c = (1 - (2 * l - 1 < 0 ? 1 - 2 * l : 2 * l - 1)) * s;
    float hp = h / 60.0f;
    int sector = (int)hp;
    float frac = hp - (float)sector;
    float x = c * (sector & 1 ? 1 - frac : frac);
    float r = 0, g = 0, b = 0;
    switch (sector % 6) {
    case 0: r = c; g = x; break; case 1: r = x; g = c; break; case 2: g = c; b = x; break;
    case 3: g = x; b = c; break; case 4: r = x; b = c; break; default: r = c; b = x; break;
    }
    float m = l - c / 2;
    return (uint32_t)clamp255((r + m) * 255) << 16 | (uint32_t)clamp255((g + m) * 255) << 8 | (uint32_t)clamp255((b + m) * 255);
}

uint32_t css_parse_color(const char *s, size_t len, bool *ok) {
    char buf[64];
    *ok = false;
    while (len && uf_space(*s)) { s++; len--; }
    while (len && uf_space(s[len - 1])) len--;
    if (!len || len >= sizeof(buf)) return 0;
    for (size_t i = 0; i < len; i++) buf[i] = (char)uf_lower((unsigned char)s[i]);
    buf[len] = 0;
    if (buf[0] == '#') {
        uint32_t v = 0;
        for (size_t i = 1; i < len; i++) { int h = uf_hex(buf[i]); if (h < 0) return 0; v = v << 4 | (uint32_t)h; }
        *ok = true;
        if (len == 4) return (v >> 8 & 15) * 0x110000 | (v >> 4 & 15) * 0x1100 | (v & 15) * 0x11;
        if (len == 5) { if ((v & 15) < 8) return COLOR_TRANSPARENT; return (v >> 12 & 15) * 0x110000 | (v >> 8 & 15) * 0x1100 | (v >> 4 & 15) * 0x11; }
        if (len == 7) return v;
        if (len == 9) { if ((v & 255) < 128) return COLOR_TRANSPARENT; return v >> 8; }
        *ok = false;
        return 0;
    }
    if (!strncmp(buf, "light-dark(", 11) && buf[len - 1] == ')') { /* the page always gets its light scheme */
        int depth = 0;
        for (const char *q = buf + 11; *q; q++) {
            if (*q == '(') depth++;
            else if (*q == ')') depth--;
            else if (*q == ',' && !depth) return css_parse_color(buf + 11, (size_t)(q - (buf + 11)), ok);
        }
        return 0;
    }
    if (!strcmp(buf, "transparent")) { *ok = true; return COLOR_TRANSPARENT; }
    if (!strcmp(buf, "currentcolor")) { *ok = true; return COLOR_CURRENT; }
    if ((!strncmp(buf, "rgb(", 4) || !strncmp(buf, "rgba(", 5) || !strncmp(buf, "hsl(", 4) || !strncmp(buf, "hsla(", 5)) && buf[len - 1] == ')') {
        bool hsl = buf[0] == 'h';
        const char *p = strchr(buf, '(') + 1;
        float v[4] = {0, 0, 0, 1};
        bool pct[4] = {false, false, false, false};
        int n = 0;
        while (n < 4 && *p && *p != ')') {
            while (uf_space(*p) || *p == ',' || *p == '/') p++;
            bool nok;
            const char *q = p;
            v[n] = parse_number(&q, &nok);
            if (!nok) return 0;
            p = q;
            if (*p == '%') { pct[n] = true; p++; }
            else if (!strncmp(p, "deg", 3)) p += 3;
            n++;
        }
        if (n < 3) return 0;
        *ok = true;
        float alpha = pct[3] ? v[3] / 100 : v[3];
        if (n == 4 && alpha < 0.5f) return COLOR_TRANSPARENT;
        if (hsl) return hsl_to_rgb(v[0], v[1] / 100, v[2] / 100);
        for (int i = 0; i < 3; i++) if (pct[i]) v[i] = v[i] * 255 / 100;
        return (uint32_t)clamp255(v[0]) << 16 | (uint32_t)clamp255(v[1]) << 8 | (uint32_t)clamp255(v[2]);
    }
    for (size_t i = 0; i < sizeof(named_colors) / sizeof(*named_colors); i++)
        if (!strcmp(named_colors[i].name, buf)) { *ok = true; return named_colors[i].rgb; }
    return 0;
}

static int g_vw = 1024, g_vh = 700;

/* Parses a length or percentage token. em is the font size that em units refer to. */
static bool parse_len(const char *t, float em, Len *out) {
    if (!uf_strcasecmp(t, "auto")) { out->kind = L_AUTO; out->v = 0; return true; }
    const char *p = t;
    bool ok;
    float v = parse_number(&p, &ok);
    if (!ok) return false;
    if (!*p) { if (v != 0) return false; out->kind = L_PX; out->v = 0; return true; }
    out->kind = L_PX;
    if (!strcmp(p, "%")) { out->kind = L_PCT; out->v = v; return true; }
    float scale;
    if (!uf_strcasecmp(p, "px")) scale = 1;
    else if (!uf_strcasecmp(p, "em")) scale = em;
    else if (!uf_strcasecmp(p, "rem")) scale = 16;
    else if (!uf_strcasecmp(p, "pt")) scale = 4.0f / 3;
    else if (!uf_strcasecmp(p, "pc")) scale = 16;
    else if (!uf_strcasecmp(p, "cm")) scale = 96 / 2.54f;
    else if (!uf_strcasecmp(p, "mm")) scale = 96 / 25.4f;
    else if (!uf_strcasecmp(p, "in")) scale = 96;
    else if (!uf_strcasecmp(p, "ex") || !uf_strcasecmp(p, "ch")) scale = em / 2;
    else if (!uf_strcasecmp(p, "vw")) scale = (float)g_vw / 100;
    else if (!uf_strcasecmp(p, "vh")) scale = (float)g_vh / 100;
    else if (!uf_strcasecmp(p, "vmin")) scale = (float)(g_vw < g_vh ? g_vw : g_vh) / 100;
    else if (!uf_strcasecmp(p, "vmax")) scale = (float)(g_vw > g_vh ? g_vw : g_vh) / 100;
    else return false;
    out->v = v * scale;
    return true;
}

/* Next whitespace separated token; parentheses and quotes keep their contents together. */
static const char *next_token(const char *s, char *out, size_t size) {
    s = uf_skip_space(s);
    size_t n = 0;
    int paren = 0;
    while (*s && (paren || !uf_space(*s))) {
        if (*s == '(') paren++;
        else if (*s == ')' && paren) paren--;
        else if (*s == '"' || *s == '\'') {
            char q = *s;
            if (n + 1 < size) out[n++] = *s;
            s++;
            while (*s && *s != q) { if (n + 1 < size) out[n++] = *s; s++; }
        }
        if (*s && n + 1 < size) out[n++] = *s;
        if (*s) s++;
    }
    out[n] = 0;
    return s;
}

/* ---------------------------------------------------------------- computed style */

static const Style initial_style = {
    .display = DSP_INLINE, .font_size = 16, .color = 0x000000,
    .width = {0, L_AUTO}, .height = {0, L_AUTO}, .max_width = {0, L_AUTO}, .min_width = {0, L_PX}, .min_height = {0, L_PX},
    .margin = {{0, L_PX}, {0, L_PX}, {0, L_PX}, {0, L_PX}}, .padding = {{0, L_PX}, {0, L_PX}, {0, L_PX}, {0, L_PX}},
    .border_w = {3, 3, 3, 3},
    .border_color = {COLOR_CURRENT, COLOR_CURRENT, COLOR_CURRENT, COLOR_CURRENT},
    .text_indent = {0, L_PX}, .spacing = 2, .list_style = LS_DISC, .valign = VA_BASELINE,
    .inset = {{0, L_AUTO}, {0, L_AUTO}, {0, L_AUTO}, {0, L_AUTO}}, .max_height = {0, L_AUTO},
    .flex_shrink = 1, .flex_basis = {0, L_AUTO}, .stroke_w = 1,
    .bg_pos = {{0, L_PCT}, {0, L_PCT}}, .bg_size = {{0, L_AUTO}, {0, L_AUTO}},
};
const Style *css_default_style(void) { return &initial_style; }

static void style_init(Style *st, const Style *parent) {
    *st = initial_style;
    if (!parent) return;
    st->color = parent->color; st->font_size = parent->font_size; st->bold = parent->bold;
    st->italic = parent->italic; st->monospace = parent->monospace; st->line_height = parent->line_height;
    st->line_height_px = parent->line_height_px; st->text_align = parent->text_align;
    st->white_space = parent->white_space; st->list_style = parent->list_style; st->underline = parent->underline;
    st->strike = parent->strike; st->hidden = parent->hidden; st->uppercase = parent->uppercase;
    st->lowercase = parent->lowercase; st->collapse = parent->collapse; st->spacing = parent->spacing;
    st->text_indent = parent->text_indent;
    st->fill = parent->fill; st->fill_kind = parent->fill_kind; st->stroke = parent->stroke; st->stroke_kind = parent->stroke_kind;
    st->stroke_w = parent->stroke_w;
}

static void set_color(uint32_t *dst, const char *tok, uint32_t current) {
    bool ok;
    uint32_t c = css_parse_color(tok, strlen(tok), &ok);
    if (!ok) return;
    *dst = c == COLOR_CURRENT ? current : c;
}

static float keyword_size(const char *t, float parent) {
    static const struct { const char *k; float px; } k[] = {{"xx-small", 9}, {"x-small", 10}, {"small", 13},
        {"medium", 16}, {"large", 18}, {"x-large", 24}, {"xx-large", 32}, {"xxx-large", 40}};
    for (int i = 0; i < 8; i++) if (!uf_strcasecmp(t, k[i].k)) return k[i].px;
    if (!uf_strcasecmp(t, "smaller")) return parent / 1.2f;
    if (!uf_strcasecmp(t, "larger")) return parent * 1.2f;
    return 0;
}

static bool set_font_size(Style *st, const Style *par, const char *tok) {
    float pf = par ? par->font_size : 16;
    float px = keyword_size(tok, pf);
    if (!px) {
        Len l;
        if (!parse_len(tok, pf, &l) || l.kind == L_AUTO) return false;
        px = l.kind == L_PCT ? pf * l.v / 100 : l.v;
    }
    st->font_size = px < 1 ? 1 : px > 200 ? 200 : px;
    return true;
}

static void set_line_height(Style *st, const char *tok) {
    if (!uf_strcasecmp(tok, "normal")) { st->line_height = 0; st->line_height_px = 0; return; }
    const char *p = tok;
    bool ok;
    float v = parse_number(&p, &ok);
    if (ok && !*p) { st->line_height = v; st->line_height_px = 0; return; }
    Len l;
    if (!parse_len(tok, st->font_size, &l)) return;
    if (l.kind == L_PCT) { st->line_height = l.v / 100; st->line_height_px = 0; }
    else { st->line_height_px = l.v; st->line_height = 0; }
}

static bool all_digits(const char *s) {
    if (!*s) return false;
    for (; *s; s++) if (!uf_digit(*s)) return false;
    return true;
}

static void set_family(Style *st, const char *v) {
    st->monospace = uf_memmem_i(v, strlen(v), "monospace", 9) || uf_memmem_i(v, strlen(v), "courier", 7) ||
                    uf_memmem_i(v, strlen(v), "consolas", 8) || uf_memmem_i(v, strlen(v), "menlo", 5);
}

static int border_width_value(const char *tok, float em) {
    if (!uf_strcasecmp(tok, "thin")) return 1;
    if (!uf_strcasecmp(tok, "medium")) return 3;
    if (!uf_strcasecmp(tok, "thick")) return 5;
    Len l;
    if (!parse_len(tok, em, &l) || l.kind != L_PX) return -1;
    int w = (int)(l.v + 0.5f);
    return w == 0 && l.v > 0 ? 1 : w;
}
static int border_style_value(const char *tok) {
    if (!uf_strcasecmp(tok, "none") || !uf_strcasecmp(tok, "hidden")) return BS_NONE;
    if (!uf_strcasecmp(tok, "dashed")) return BS_DASHED;
    if (!uf_strcasecmp(tok, "dotted")) return BS_DOTTED;
    if (!uf_strcasecmp(tok, "solid") || !uf_strcasecmp(tok, "double") || !uf_strcasecmp(tok, "groove") ||
        !uf_strcasecmp(tok, "ridge") || !uf_strcasecmp(tok, "inset") || !uf_strcasecmp(tok, "outset")) return BS_SOLID;
    return -1;
}

/* Expands 1 to 4 values to top/right/bottom/left. Returns the count. */
static int box_values(const char *v, char tok[4][64]) {
    int n = 0;
    while (n < 4) {
        v = next_token(v, tok[n], 64);
        if (!tok[n][0]) break;
        n++;
    }
    return n;
}
static int side_index(int n, int side) { /* which of n given values applies to side */
    if (n == 1) return 0;
    if (n == 2) return side & 1 ? 1 : 0;
    if (n == 3) return side == 0 ? 0 : side == 2 ? 2 : 1;
    return side;
}

static void apply_border_shorthand(Style *st, const char *v, int mask) {
    char tok[64];
    int w = 3, bs = BS_NONE;
    uint32_t color = COLOR_CURRENT;
    bool have_style = false;
    while ((v = next_token(v, tok, sizeof(tok)), tok[0])) {
        int ws = border_width_value(tok, st->font_size), s = border_style_value(tok);
        bool ok;
        uint32_t c = css_parse_color(tok, strlen(tok), &ok);
        if (s >= 0) { bs = s; have_style = true; }
        else if (ws >= 0) w = ws;
        else if (ok) color = c == COLOR_CURRENT ? COLOR_CURRENT : c;
    }
    (void)have_style;
    for (int i = 0; i < 4; i++) if (mask & 1 << i) { st->border_w[i] = w; st->border_style[i] = (uint8_t)bs; st->border_color[i] = color; }
}

static void apply_margin_like(Len *dst, const char *v, float em, bool allow_auto) {
    char tok[4][64];
    int n = box_values(v, tok);
    if (!n) return;
    Len out[4];
    for (int i = 0; i < n; i++) if (!parse_len(tok[i], em, &out[i]) || (!allow_auto && out[i].kind == L_AUTO)) return;
    for (int s = 0; s < 4; s++) dst[s] = out[side_index(n, s)];
}

/* Interned strings for background urls: styles are plain structs that are copied freely, so they
 * point at a small table that lives for the whole run. */
static const char *intern_url(const char *s) {
    enum { MAX_URLS = 512 };
    static char *table[MAX_URLS];
    static int count;
    for (int i = 0; i < count; i++) if (!strcmp(table[i], s)) return table[i];
    if (count == MAX_URLS) return NULL;
    char *d = uf_strdup(s);
    if (!d) return NULL;
    return table[count++] = d;
}

static const char *bg_url_of(const char *tok) {
    if (uf_strncasecmp(tok, "url(", 4)) return NULL;
    const char *p = uf_skip_space(tok + 4);
    char q = *p == '"' || *p == '\'' ? *p++ : 0;
    char buf[512];
    size_t n = 0;
    while (*p && n + 1 < sizeof(buf) && ((q && *p != q) || (!q && *p != ')' && !uf_space(*p)))) buf[n++] = *p++;
    buf[n] = 0;
    return n && strncmp(buf, "data:", 5) ? intern_url(buf) : NULL;
}

static bool bg_pos_value(const char *t, Len *out) {
    if (!uf_strcasecmp(t, "left") || !uf_strcasecmp(t, "top")) { *out = (Len){0, L_PCT}; return true; }
    if (!uf_strcasecmp(t, "center")) { *out = (Len){50, L_PCT}; return true; }
    if (!uf_strcasecmp(t, "right") || !uf_strcasecmp(t, "bottom")) { *out = (Len){100, L_PCT}; return true; }
    return parse_len(t, 16, out) && out->kind != L_AUTO;
}

static void bg_position(Style *st, char toks[][96], int n) {
    if (n < 1) return;
    int xi = 0, yi = n > 1 ? 1 : -1;
    if (n > 1 && (!uf_strcasecmp(toks[0], "top") || !uf_strcasecmp(toks[0], "bottom") || !uf_strcasecmp(toks[1], "left") || !uf_strcasecmp(toks[1], "right"))) { xi = 1; yi = 0; }
    if (!uf_strcasecmp(toks[0], "top") || !uf_strcasecmp(toks[0], "bottom")) { if (n == 1) { xi = -1; yi = 0; } }
    Len l;
    st->bg_pos[0] = (Len){50, L_PCT}; st->bg_pos[1] = (Len){50, L_PCT};
    if (xi >= 0 && bg_pos_value(toks[xi], &l)) st->bg_pos[0] = l;
    if (yi >= 0 && bg_pos_value(toks[yi], &l)) st->bg_pos[1] = l;
}

static void bg_size(Style *st, const char *v) {
    st->bg_size_mode = 0; st->bg_size[0] = st->bg_size[1] = (Len){0, L_AUTO};
    if (!uf_strcasecmp(v, "cover")) { st->bg_size_mode = 1; return; }
    if (!uf_strcasecmp(v, "contain")) { st->bg_size_mode = 2; return; }
    char tok[96];
    Len l;
    v = next_token(v, tok, sizeof(tok));
    if (parse_len(tok, 16, &l)) st->bg_size[0] = l;
    next_token(v, tok, sizeof(tok));
    if (tok[0] && parse_len(tok, 16, &l)) st->bg_size[1] = l;
    else st->bg_size[1] = st->bg_size[0].kind == L_AUTO ? st->bg_size[0] : (Len){0, L_AUTO};
}

static void bg_repeat(Style *st, const char *v) {
    st->bg_repeat = !strncmp(v, "repeat-x", 8) ? 1 : !strncmp(v, "repeat-y", 8) ? 2 : !strncmp(v, "no-repeat", 9) ? 3 : 0;
}

static void apply_background(Style *st, const char *v) {
    char tok[512], pos[4][96];
    int npos = 0;
    bool in_size = false;
    st->has_bg = 0;
    st->bg_url = NULL;
    st->bg_pos[0] = st->bg_pos[1] = (Len){0, L_PCT};
    st->bg_repeat = 0; st->bg_size_mode = 0; st->bg_size[0] = st->bg_size[1] = (Len){0, L_AUTO};
    while ((v = next_token(v, tok, sizeof(tok)), tok[0])) {
        const char *u = bg_url_of(tok);
        if (u) { st->bg_url = u; continue; }
        if (!strcmp(tok, "/")) { in_size = true; continue; }
        if (in_size) { bg_size(st, tok); in_size = false; continue; }
        if (!strncmp(tok, "repeat", 6) || !strncmp(tok, "no-repeat", 9)) { bg_repeat(st, tok); continue; }
        if (!uf_strncasecmp(tok, "linear-gradient", 15) || !uf_strncasecmp(tok, "radial-gradient", 15) || !uf_strcasecmp(tok, "none")) continue;
        if (npos < 4 && !uf_prefix_i(tok, "rgb") && !uf_prefix_i(tok, "hsl") && tok[0] != '#' && bg_pos_value(tok, &(Len){0})) {
            bool kw = !uf_strcasecmp(tok, "left") || !uf_strcasecmp(tok, "right") || !uf_strcasecmp(tok, "top") || !uf_strcasecmp(tok, "bottom") || !uf_strcasecmp(tok, "center");
            if (kw || uf_digit(tok[0]) || tok[0] == '-' || tok[0] == '.') {
                if (strlen(tok) < 96) { memcpy(pos[npos], tok, strlen(tok) + 1); npos++; }
                continue;
            }
        }
        bool ok;
        uint32_t c = css_parse_color(tok, strlen(tok), &ok);
        if (!ok || c == COLOR_TRANSPARENT) continue;
        st->bg = c == COLOR_CURRENT ? st->color : c;
        st->has_bg = 1;
    }
    if (npos) bg_position(st, pos, npos > 2 ? 2 : npos);
}

static void set_display(Style *st, const char *v) {
    static const struct { const char *k; uint8_t d; } map[] = {
        {"none", DSP_NONE}, {"inline", DSP_INLINE}, {"block", DSP_BLOCK}, {"inline-block", DSP_INLINE_BLOCK},
        {"list-item", DSP_LIST_ITEM}, {"table", DSP_TABLE}, {"inline-table", DSP_TABLE}, {"table-row-group", DSP_TABLE_ROW_GROUP},
        {"table-header-group", DSP_TABLE_ROW_GROUP}, {"table-footer-group", DSP_TABLE_ROW_GROUP}, {"table-row", DSP_TABLE_ROW},
        {"table-cell", DSP_TABLE_CELL}, {"table-caption", DSP_TABLE_CAPTION}, {"table-column", DSP_NONE},
        {"table-column-group", DSP_NONE}, {"grid", DSP_BLOCK}, {"flow-root", DSP_BLOCK}, {"contents", DSP_INLINE},
        {"flex", DSP_FLEX}, {"inline-flex", DSP_INLINE_FLEX}, {"inline-grid", DSP_INLINE_BLOCK}};
    for (size_t i = 0; i < sizeof(map) / sizeof(*map); i++)
        if (!uf_strcasecmp(v, map[i].k)) {
            st->display = map[i].d;
            return;
        }
}

static void inherit_prop(Style *st, const Style *par, int prop) {
    if (!par) return;
    switch (prop) {
    case P_COLOR: st->color = par->color; break;
    case P_FONT_SIZE: st->font_size = par->font_size; break;
    case P_FONT_WEIGHT: st->bold = par->bold; break;
    case P_FONT_STYLE: st->italic = par->italic; break;
    case P_TEXT_ALIGN: st->text_align = par->text_align; break;
    case P_WHITE_SPACE: st->white_space = par->white_space; break;
    case P_VALIGN: st->valign = par->valign; break;
    case P_BG_COLOR: st->bg = par->bg; st->has_bg = par->has_bg; break;
    case P_LINE_HEIGHT: st->line_height = par->line_height; st->line_height_px = par->line_height_px; break;
    case P_DISPLAY: st->display = par->display; break;
    case P_WIDTH: st->width = par->width; break;
    case P_HEIGHT: st->height = par->height; break;
    case P_TEXT_DECORATION: case P_TEXT_DECORATION_LINE: st->underline = par->underline; st->strike = par->strike; break;
    case P_LIST_STYLE: case P_LIST_STYLE_TYPE: st->list_style = par->list_style; break;
    default: break;
    }
}

static uint8_t flex_align(const char *v) {
    if (!strncmp(v, "stretch", 7) || !strncmp(v, "normal", 6)) return FA_STRETCH;
    if (!strncmp(v, "center", 6)) return FA_CENTER;
    if (!strncmp(v, "flex-start", 10) || !strncmp(v, "start", 5) || !strncmp(v, "left", 4) || !strncmp(v, "self-start", 10)) return FA_START;
    if (!strncmp(v, "flex-end", 8) || !strncmp(v, "end", 3) || !strncmp(v, "right", 5) || !strncmp(v, "self-end", 8)) return FA_END;
    if (!strncmp(v, "baseline", 8)) return FA_BASELINE;
    if (!strncmp(v, "space-between", 13)) return FA_BETWEEN;
    if (!strncmp(v, "space-around", 12)) return FA_AROUND;
    if (!strncmp(v, "space-evenly", 12)) return FA_EVENLY;
    return FA_AUTO;
}

/* fonts_pass: only font-size and the font shorthand; the second pass sees the final font size for em units. */
static void apply_decl(Style *st, const Style *par, const Decl *d, bool fonts_pass) {
    const char *v = d->value;
    int prop = d->prop;
    bool font_prop = prop == P_FONT_SIZE || prop == P_FONT;
    if (font_prop != fonts_pass) return;
    if (!uf_strcasecmp(v, "inherit")) { inherit_prop(st, par, prop); return; }
    if (!uf_strcasecmp(v, "initial") || !uf_strcasecmp(v, "unset")) return;
    char tok[96];
    float em = st->font_size;
    Len l;
    switch (prop) {
    case P_DISPLAY: set_display(st, v); break;
    case P_COLOR: set_color(&st->color, v, st->color); break;
    case P_BG_COLOR: {
        st->bg_set = 1;
        bool ok;
        uint32_t c = css_parse_color(v, strlen(v), &ok);
        if (ok) { st->has_bg = c != COLOR_TRANSPARENT; st->bg = c == COLOR_CURRENT ? st->color : c; }
        break;
    }
    case P_BACKGROUND: st->bg_set = 1; apply_background(st, v); break;
    case P_FONT_SIZE: set_font_size(st, par, v); break;
    case P_FONT_WEIGHT: {
        if (!uf_strcasecmp(v, "bold") || !uf_strcasecmp(v, "bolder")) st->bold = 1;
        else if (!uf_strcasecmp(v, "normal") || !uf_strcasecmp(v, "lighter")) st->bold = 0;
        else { int w = atoi(v); if (w) st->bold = w >= 600; }
        break;
    }
    case P_FONT_STYLE: st->italic = !uf_strcasecmp(v, "italic") || !uf_strcasecmp(v, "oblique"); break;
    case P_FONT_FAMILY: set_family(st, v); break;
    case P_FONT: {
        /* [style] [weight] size[/line-height] family */
        const char *p = v;
        st->italic = 0; st->bold = 0;
        while ((p = next_token(p, tok, sizeof(tok)), tok[0])) {
            if (!uf_strcasecmp(tok, "italic") || !uf_strcasecmp(tok, "oblique")) st->italic = 1;
            else if (!uf_strcasecmp(tok, "bold") || !uf_strcasecmp(tok, "bolder")) st->bold = 1;
            else if (!uf_strcasecmp(tok, "normal") || !uf_strcasecmp(tok, "small-caps")) continue;
            else if (all_digits(tok) && atoi(tok) >= 100) st->bold = atoi(tok) >= 600;
            else {
                char *slash = (char *)strchr(tok, '/');
                if (slash) { *slash = 0; set_line_height(st, slash + 1); }
                if (set_font_size(st, par, tok)) set_family(st, p);
                break;
            }
        }
        break;
    }
    case P_TEXT_ALIGN: {
        if (!uf_strcasecmp(v, "center") || !uf_strcasecmp(v, "-webkit-center") || !uf_strcasecmp(v, "-moz-center")) st->text_align = A_CENTER;
        else if (!uf_strcasecmp(v, "right") || !uf_strcasecmp(v, "end")) st->text_align = A_RIGHT;
        else if (!uf_strcasecmp(v, "justify")) st->text_align = A_JUSTIFY;
        else if (!uf_strcasecmp(v, "left") || !uf_strcasecmp(v, "start")) st->text_align = A_LEFT;
        break;
    }
    case P_TEXT_DECORATION: case P_TEXT_DECORATION_LINE: {
        const char *p = v;
        st->underline = 0; st->strike = 0;
        while ((p = next_token(p, tok, sizeof(tok)), tok[0])) {
            if (!uf_strcasecmp(tok, "underline")) st->underline = 1;
            else if (!uf_strcasecmp(tok, "line-through")) st->strike = 1;
        }
        break;
    }
    case P_TEXT_TRANSFORM:
        st->uppercase = !uf_strcasecmp(v, "uppercase");
        st->lowercase = !uf_strcasecmp(v, "lowercase");
        break;
    case P_TEXT_INDENT: if (parse_len(v, em, &l)) st->text_indent = l; break;
    case P_MARGIN: apply_margin_like(st->margin, v, em, true); break;
    case P_PADDING: apply_margin_like(st->padding, v, em, false); break;
    case P_MARGIN0: case P_MARGIN1: case P_MARGIN2: case P_MARGIN3:
        if (parse_len(v, em, &l)) st->margin[prop - P_MARGIN0] = l;
        break;
    case P_PADDING0: case P_PADDING1: case P_PADDING2: case P_PADDING3:
        if (parse_len(v, em, &l) && l.kind != L_AUTO) st->padding[prop - P_PADDING0] = l;
        break;
    case P_BORDER: st->border_set = 1; apply_border_shorthand(st, v, 15); break;
    case P_BORDER_SIDE0: case P_BORDER_SIDE1: case P_BORDER_SIDE2: case P_BORDER_SIDE3:
        apply_border_shorthand(st, v, 1 << (prop - P_BORDER_SIDE0)); break;
    case P_BORDER_WIDTH: case P_BORDER_STYLE: case P_BORDER_COLOR: {
        char t[4][64];
        int n = box_values(v, t);
        for (int s = 0; s < 4 && n; s++) {
            const char *x = t[side_index(n, s)];
            if (prop == P_BORDER_WIDTH) { int w = border_width_value(x, em); if (w >= 0) st->border_w[s] = w; }
            else if (prop == P_BORDER_STYLE) { int b = border_style_value(x); if (b >= 0) st->border_style[s] = (uint8_t)b; }
            else set_color(&st->border_color[s], x, COLOR_CURRENT);
        }
        break;
    }
    case P_BW0: case P_BW1: case P_BW2: case P_BW3: { int w = border_width_value(v, em); if (w >= 0) st->border_w[prop - P_BW0] = w; break; }
    case P_BS0: case P_BS1: case P_BS2: case P_BS3: { int b = border_style_value(v); if (b >= 0) st->border_style[prop - P_BS0] = (uint8_t)b; break; }
    case P_BC0: case P_BC1: case P_BC2: case P_BC3: set_color(&st->border_color[prop - P_BC0], v, COLOR_CURRENT); break;
    case P_WIDTH: if (parse_len(v, em, &l)) st->width = l; break;
    case P_HEIGHT: if (parse_len(v, em, &l)) st->height = l; break;
    case P_MAX_WIDTH: if (parse_len(v, em, &l)) st->max_width = l; else if (!uf_strcasecmp(v, "none")) st->max_width.kind = L_AUTO; break;
    case P_MIN_WIDTH: if (parse_len(v, em, &l) && l.kind != L_AUTO) st->min_width = l; break;
    case P_MIN_HEIGHT: if (parse_len(v, em, &l) && l.kind != L_AUTO) st->min_height = l; break;
    case P_LINE_HEIGHT: set_line_height(st, v); break;
    case P_WHITE_SPACE:
        if (!uf_strcasecmp(v, "nowrap")) st->white_space = WS_NOWRAP;
        else if (!uf_strcasecmp(v, "pre")) st->white_space = WS_PRE;
        else if (!uf_strcasecmp(v, "pre-wrap") || !uf_strcasecmp(v, "break-spaces")) st->white_space = WS_PRE_WRAP;
        else if (!uf_strcasecmp(v, "pre-line")) st->white_space = WS_PRE_LINE;
        else if (!uf_strcasecmp(v, "normal")) st->white_space = WS_NORMAL;
        break;
    case P_LIST_STYLE: case P_LIST_STYLE_TYPE: {
        static const struct { const char *k; uint8_t s; } map[] = {{"none", LS_NONE}, {"disc", LS_DISC}, {"circle", LS_CIRCLE},
            {"square", LS_SQUARE}, {"decimal", LS_DECIMAL}, {"decimal-leading-zero", LS_DECIMAL}, {"lower-alpha", LS_LOWER_ALPHA},
            {"lower-latin", LS_LOWER_ALPHA}, {"upper-alpha", LS_UPPER_ALPHA}, {"upper-latin", LS_UPPER_ALPHA},
            {"lower-roman", LS_LOWER_ROMAN}, {"upper-roman", LS_UPPER_ROMAN}};
        const char *p = v;
        while ((p = next_token(p, tok, sizeof(tok)), tok[0]))
            for (size_t i = 0; i < sizeof(map) / sizeof(*map); i++) if (!uf_strcasecmp(tok, map[i].k)) st->list_style = map[i].s;
        break;
    }
    case P_VALIGN:
        if (!uf_strcasecmp(v, "top") || !uf_strcasecmp(v, "text-top")) st->valign = VA_TOP;
        else if (!uf_strcasecmp(v, "middle")) st->valign = VA_MIDDLE;
        else if (!uf_strcasecmp(v, "bottom") || !uf_strcasecmp(v, "text-bottom")) st->valign = VA_BOTTOM;
        else if (!uf_strcasecmp(v, "sub")) st->valign = VA_SUB;
        else if (!uf_strcasecmp(v, "super")) st->valign = VA_SUPER;
        else if (!uf_strcasecmp(v, "baseline")) st->valign = VA_BASELINE;
        break;
    case P_VISIBILITY: st->hidden = !uf_strcasecmp(v, "hidden") || !uf_strcasecmp(v, "collapse"); break;
    case P_BORDER_COLLAPSE: st->collapse = !uf_strcasecmp(v, "collapse"); break;
    case P_BORDER_RADIUS: {
        next_token(v, tok, sizeof(tok));
        if (parse_len(tok, em, &l) && l.kind != L_AUTO) st->radius = l.kind == L_PCT ? (l.v >= 50 ? 999 : (int)l.v) : (int)(l.v + 0.5f);
        break;
    }
    case P_BORDER_SPACING: next_token(v, tok, sizeof(tok)); if (parse_len(tok, em, &l) && l.kind == L_PX) st->spacing = (int)l.v; break;
    case P_POSITION:
        st->position = !uf_strcasecmp(v, "relative") || !uf_strcasecmp(v, "sticky") ? POS_RELATIVE : !uf_strcasecmp(v, "absolute") ? POS_ABSOLUTE :
                       !uf_strcasecmp(v, "fixed") ? POS_FIXED : POS_STATIC;
        break;
    case P_INSET0: case P_INSET1: case P_INSET2: case P_INSET3: if (parse_len(v, em, &l)) st->inset[prop - P_INSET0] = l; break;
    case P_INSET: apply_margin_like(st->inset, v, em, true); break;
    case P_FLEX_DIRECTION:
        st->flex_dir = !strncmp(v, "column-reverse", 14) ? FD_COLUMN_REVERSE : !strncmp(v, "column", 6) ? FD_COLUMN : !strncmp(v, "row-reverse", 11) ? FD_ROW_REVERSE : FD_ROW;
        break;
    case P_FLEX_WRAP: st->flex_wrap = strncmp(v, "nowrap", 6) != 0 && strncmp(v, "initial", 7) != 0; break;
    case P_FLEX_FLOW: {
        const char *p = v;
        while ((p = next_token(p, tok, sizeof(tok)), tok[0])) {
            if (!strncmp(tok, "column-reverse", 14)) st->flex_dir = FD_COLUMN_REVERSE;
            else if (!strncmp(tok, "column", 6)) st->flex_dir = FD_COLUMN;
            else if (!strncmp(tok, "row-reverse", 11)) st->flex_dir = FD_ROW_REVERSE;
            else if (!strncmp(tok, "row", 3)) st->flex_dir = FD_ROW;
            else st->flex_wrap = strncmp(tok, "nowrap", 6) != 0;
        }
        break;
    }
    case P_JUSTIFY: st->justify = flex_align(v); break;
    case P_ALIGN_ITEMS: st->align_items = flex_align(v); break;
    case P_ALIGN_SELF: st->align_self = flex_align(v); break;
    case P_FLEX_GROW: { const char *q = v; bool ok; float g = parse_number(&q, &ok); if (ok) st->flex_grow = g; break; }
    case P_FLEX_SHRINK: { const char *q = v; bool ok; float g = parse_number(&q, &ok); if (ok) st->flex_shrink = g; break; }
    case P_FLEX_BASIS: if (parse_len(v, em, &l)) st->flex_basis = l; break;
    case P_FLEX: {
        /* none | auto | <grow> [<shrink>] [<basis>] */
        if (!uf_strcasecmp(v, "none")) { st->flex_grow = 0; st->flex_shrink = 0; st->flex_basis.kind = L_AUTO; break; }
        if (!uf_strcasecmp(v, "auto")) { st->flex_grow = 1; st->flex_shrink = 1; st->flex_basis.kind = L_AUTO; break; }
        const char *p = v;
        int numbers = 0;
        st->flex_grow = 1; st->flex_shrink = 1; st->flex_basis = (Len){0, L_PX}; /* a bare number: basis 0 */
        while ((p = next_token(p, tok, sizeof(tok)), tok[0])) {
            bool ok;
            const char *q = tok;
            float num = parse_number(&q, &ok);
            if (ok && !*q) { if (numbers == 0) st->flex_grow = num; else st->flex_shrink = num; numbers++; }
            else if (parse_len(tok, em, &l)) st->flex_basis = l;
        }
        break;
    }
    case P_GAP: {
        char t2[4][64];
        int n = box_values(v, t2);
        Len a;
        if (n && parse_len(t2[0], em, &a) && a.kind == L_PX) { st->row_gap = (int)a.v; st->col_gap = (int)a.v; }
        if (n > 1 && parse_len(t2[1], em, &a) && a.kind == L_PX) st->col_gap = (int)a.v;
        break;
    }
    case P_ROW_GAP: if (parse_len(v, em, &l) && l.kind == L_PX) st->row_gap = (int)l.v; break;
    case P_COLUMN_GAP: if (parse_len(v, em, &l) && l.kind == L_PX) st->col_gap = (int)l.v; break;
    case P_ORDER: st->order = atoi(v); break;
    case P_FLOAT: st->float_ = !uf_strcasecmp(v, "left") || !uf_strcasecmp(v, "inline-start") ? FL_LEFT : !uf_strcasecmp(v, "right") || !uf_strcasecmp(v, "inline-end") ? FL_RIGHT : FL_NONE; break;
    case P_CLEAR: st->clear = !uf_strcasecmp(v, "both") ? 3 : !uf_strcasecmp(v, "left") ? 1 : !uf_strcasecmp(v, "right") ? 2 : 0; break;
    case P_Z_INDEX: st->z_index = atoi(v); break;
    case P_BOX_SIZING: st->box_sizing_border = !uf_strcasecmp(v, "border-box"); break;
    case P_MAX_HEIGHT: if (parse_len(v, em, &l)) st->max_height = l; else if (!uf_strcasecmp(v, "none")) st->max_height.kind = L_AUTO; break;
    case P_OVERFLOW: case P_OVERFLOW_X: case P_OVERFLOW_Y:
        if (prop == P_OVERFLOW_X) break;
        st->overflow_hidden = !uf_strcasecmp(v, "hidden") || !uf_strcasecmp(v, "clip") || strstr(v, "hidden") != NULL;
        break;
    case P_FILL: case P_STROKE: {
        uint8_t *kind = prop == P_FILL ? &st->fill_kind : &st->stroke_kind;
        uint32_t *dst = prop == P_FILL ? &st->fill : &st->stroke;
        bool ok;
        uint32_t col = css_parse_color(v, strlen(v), &ok);
        if (!uf_strcasecmp(v, "none")) *kind = PK_NONE;
        else if (ok) { *kind = PK_COLOR; *dst = col == COLOR_CURRENT ? st->color : col; }
        else if (!strncmp(v, "url(", 4)) { *kind = PK_COLOR; *dst = 0x808080; } /* gradients and patterns: a middle grey beats nothing */
        break;
    }
    case P_STROKE_WIDTH: {
        const char *q = v;
        bool ok;
        float f = parse_number(&q, &ok);
        if (ok && !*q) st->stroke_w = f; /* a bare number is user units, one px each */
        else if (parse_len(v, em, &l) && l.kind == L_PX) st->stroke_w = l.v;
        break;
    }
    case P_MARGIN_INLINE: case P_PADDING_INLINE: case P_MARGIN_BLOCK: case P_PADDING_BLOCK: {
        char t2[4][64];
        int n = box_values(v, t2);
        Len a, b;
        if (n && parse_len(t2[0], em, &a)) {
            b = n > 1 && parse_len(t2[1], em, &b) ? b : a;
            Len *d = prop == P_MARGIN_INLINE || prop == P_MARGIN_BLOCK ? st->margin : st->padding;
            int s1 = prop == P_MARGIN_INLINE || prop == P_PADDING_INLINE ? S_LEFT : S_TOP, s2 = s1 == S_LEFT ? S_RIGHT : S_BOTTOM;
            d[s1] = a; d[s2] = b;
        }
        break;
    }
    case P_MARGIN_IS: case P_MARGIN_IE: case P_MARGIN_BS: case P_MARGIN_BE:
        if (parse_len(v, em, &l)) st->margin[prop == P_MARGIN_IS ? S_LEFT : prop == P_MARGIN_IE ? S_RIGHT : prop == P_MARGIN_BS ? S_TOP : S_BOTTOM] = l;
        break;
    case P_PADDING_IS: case P_PADDING_IE: case P_PADDING_BS: case P_PADDING_BE:
        if (parse_len(v, em, &l) && l.kind != L_AUTO) st->padding[prop == P_PADDING_IS ? S_LEFT : prop == P_PADDING_IE ? S_RIGHT : prop == P_PADDING_BS ? S_TOP : S_BOTTOM] = l;
        break;
    case P_BACKGROUND_IMAGE: { st->bg_set = 1; char big[512]; next_token(v, big, sizeof(big)); st->bg_url = bg_url_of(big); break; }
    case P_BG_POSITION: { char pos[2][96]; int n = 0; const char *q = v; while (n < 2 && (q = next_token(q, pos[n], 96), pos[n][0])) n++; bg_position(st, pos, n); break; }
    case P_BG_REPEAT: bg_repeat(st, v); break;
    case P_BG_SIZE: bg_size(st, v); break;
    default: break;
    }
}

/* ---------------------------------------------------------------- user agent sheet */

static const char ua_css[] =
    "html,body,div,p,ul,ol,dl,dd,dt,blockquote,pre,form,fieldset,address,article,aside,section,nav,header,footer,"
    "main,figure,figcaption,h1,h2,h3,h4,h5,h6,hr,center,details,summary,dialog,legend{display:block}"
    "head,script,style,title,meta,link,base,template,iframe,canvas,video,audio,object,embed,param,source,track,"
    "datalist,area,map,noembed,option{display:none}"
    "body{margin:8px}"
    "h1{font-size:2em;margin:.67em 0;font-weight:bold}h2{font-size:1.5em;margin:.83em 0;font-weight:bold}"
    "h3{font-size:1.17em;margin:1em 0;font-weight:bold}h4{margin:1.33em 0;font-weight:bold}"
    "h5{font-size:.83em;margin:1.67em 0;font-weight:bold}h6{font-size:.67em;margin:2.33em 0;font-weight:bold}"
    "p{margin:1em 0}blockquote{margin:1em 40px}"
    "ul,ol{margin:1em 0;padding-left:40px}ul{list-style-type:disc}ol{list-style-type:decimal}"
    "ul ul{list-style-type:circle}ul ul ul{list-style-type:square}ul ul,ol ol,ul ol,ol ul{margin:0}"
    "li{display:list-item}dl{margin:1em 0}dd{margin-left:40px}"
    "pre{margin:1em 0;white-space:pre}pre,code,kbd,samp,tt{font-family:monospace;font-size:.875em}pre code{font-size:1em}"
    "b,strong,th{font-weight:bold}i,em,cite,var,dfn,address{font-style:italic}"
    "u,ins{text-decoration:underline}s,strike,del{text-decoration:line-through}"
    "small{font-size:.83em}big{font-size:1.17em}sub{vertical-align:sub;font-size:.83em}sup{vertical-align:super;font-size:.83em}"
    "a:link{color:#0f6cbd;text-decoration:underline}"
    "mark{background-color:#ffee58;color:#000}"
    "hr{margin:.5em 0;height:0;border-top:1px solid #c4c4c4}"
    "center{text-align:center}center>table{margin-left:auto;margin-right:auto}"
    "table{display:table;border-spacing:2px}"
    "tr{display:table-row}thead,tbody,tfoot{display:table-row-group}"
    "td,th{display:table-cell;padding:1px;vertical-align:top}th{text-align:center}"
    "caption{display:table-caption;text-align:center}col,colgroup{display:none}"
    "img,svg{display:inline-block}svg:not(:root){overflow:hidden}"
    "input,button,select,textarea{display:inline-block}"
    "button{padding:5px 14px;border:1px solid #8a8a8a;background-color:#efefef;border-radius:4px;text-align:center}"
    "fieldset{margin:0 2px;padding:.35em .75em .625em;border:1px solid #c0c0c0}"
    "q{font-style:italic}";

static Sheet *ua_sheet(void) {
    static Sheet *ua;
    if (!ua) ua = css_parse(ua_css, sizeof(ua_css) - 1, 0);
    return ua;
}

/* ---------------------------------------------------------------- cascade */

typedef struct { const Rule *rule; uint64_t key; } Hit;
static Hit *hits;
static int hit_cap;

static bool rule_may_match(const Rule *r, const Node *n) {
    switch (r->key_kind) {
    case 1: return n->tag == r->key_tag;
    case 2: { const char *v = dom_get_attr(n, "id"); return v && !strcmp(v, r->key_str); }
    case 3: return dom_has_class(n, r->key_str);
    case 4: return !n->tag && !strcmp(n->name, r->key_str);
    }
    return true;
}

static Node *ancestor_tag(Node *n, int tag) {
    for (int i = 0; n && i < 4; i++, n = n->parent) if (n->type == NODE_ELEMENT && n->tag == tag) return n;
    return NULL;
}

/* Presentational attributes (HTML 4 era markup) become declarations that sit below author rules. */
static void presentational(Node *n, Buf *b) {
    char tmp[96];
    const char *v;
    #define PUT(...) do { snprintf(tmp, sizeof(tmp), __VA_ARGS__); buf_str(b, tmp); } while (0)
    int tag = n->tag;
    if ((v = dom_get_attr(n, "bgcolor")) && (tag == TAG_BODY || tag == TAG_TABLE || tag == TAG_TR || tag == TAG_TD || tag == TAG_TH))
        PUT("background-color:%s%s;", v[0] != '#' && uf_hex(v[0]) >= 0 && strlen(v) == 6 ? "#" : "", v);
    if ((v = dom_get_attr(n, "text")) && tag == TAG_BODY) PUT("color:%s%s;", strlen(v) == 6 && v[0] != '#' ? "#" : "", v);
    if ((v = dom_get_attr(n, "fill"))) PUT("fill:%.60s;", v);
    if ((v = dom_get_attr(n, "stroke"))) PUT("stroke:%.60s;", v);
    if ((v = dom_get_attr(n, "stroke-width"))) PUT("stroke-width:%.20s;", v);
    if ((v = dom_get_attr(n, "width")) && (tag == TAG_TABLE || tag == TAG_TD || tag == TAG_TH || tag == TAG_IMG || tag == TAG_SVG || tag == TAG_HR || tag == TAG_COL)) {
        int w = atoi(v);
        if (w > 0) PUT("width:%d%s;", w, strchr(v, '%') ? "%" : "px");
    }
    if ((v = dom_get_attr(n, "height")) && (tag == TAG_TABLE || tag == TAG_TD || tag == TAG_TH || tag == TAG_IMG || tag == TAG_SVG)) {
        int h = atoi(v);
        if (h > 0 && !strchr(v, '%')) PUT("height:%dpx;", h);
    }
    if ((v = dom_get_attr(n, "align"))) {
        if (tag == TAG_TABLE) { if (!uf_strcasecmp(v, "center")) buf_str(b, "margin-left:auto;margin-right:auto;"); }
        else if (tag == TAG_DIV || tag == TAG_P || (tag >= TAG_H1 && tag <= TAG_H6) || tag == TAG_TD || tag == TAG_TH || tag == TAG_TR ||
                 tag == TAG_TBODY || tag == TAG_THEAD || tag == TAG_CAPTION)
            PUT("text-align:%s;", v);
    }
    if ((v = dom_get_attr(n, "valign")) && (tag == TAG_TD || tag == TAG_TH || tag == TAG_TR || tag == TAG_TBODY || tag == TAG_THEAD))
        PUT("vertical-align:%s;", v);
    if (dom_get_attr(n, "nowrap") && (tag == TAG_TD || tag == TAG_TH)) buf_str(b, "white-space:nowrap;");
    if (tag == TAG_TABLE) {
        if ((v = dom_get_attr(n, "border"))) { int w = atoi(v); if (w > 0 || !*v) PUT("border:%dpx outset #808080;", w ? w : 1); }
        if ((v = dom_get_attr(n, "cellspacing"))) PUT("border-spacing:%dpx;", atoi(v));
    }
    if (tag == TAG_TD || tag == TAG_TH) {
        Node *t = ancestor_tag(n, TAG_TABLE);
        if (t) {
            if ((v = dom_get_attr(t, "cellpadding"))) PUT("padding:%dpx;", atoi(v));
            if ((v = dom_get_attr(t, "border")) && (atoi(v) > 0 || !*v)) buf_str(b, "border:1px inset #808080;");
        }
    }
    if (tag == TAG_FONT) {
        if ((v = dom_get_attr(n, "color"))) PUT("color:%s%s;", strlen(v) == 6 && v[0] != '#' && uf_hex(v[0]) >= 0 ? "#" : "", v);
        if ((v = dom_get_attr(n, "size"))) {
            static const int sizes[] = {10, 13, 16, 18, 24, 32, 48};
            int s = (*v == '+' || *v == '-') ? 3 + atoi(v) : atoi(v);
            PUT("font-size:%dpx;", sizes[s < 1 ? 0 : s > 7 ? 6 : s - 1]);
        }
    }
    if (tag == TAG_BODY && (v = dom_get_attr(n, "topmargin"))) PUT("margin-top:%dpx;", atoi(v));
    #undef PUT
}

static void finish_style(Style *st, const Style *par) {
    for (int i = 0; i < 4; i++) if (st->border_style[i] == BS_NONE) st->border_w[i] = 0;
    if (st->overflow_hidden && st->width.kind == L_PX && st->width.v <= 1 && st->height.kind == L_PX && st->height.v <= 1)
        st->display = DSP_NONE; /* "visually hidden" accessibility text */
    if (st->position >= POS_ABSOLUTE) {
        if (st->inset[S_LEFT].kind == L_PX && st->inset[S_LEFT].v <= -500) st->display = DSP_NONE; /* off-screen text trick */
        st->float_ = FL_NONE;
        if (st->display == DSP_INLINE || st->display == DSP_INLINE_BLOCK || st->display == DSP_LIST_ITEM) st->display = DSP_BLOCK;
        else if (st->display == DSP_INLINE_FLEX) st->display = DSP_FLEX;
    }
    if (st->float_ && st->display != DSP_NONE) {
        if (st->display == DSP_INLINE || st->display == DSP_INLINE_BLOCK) st->display = DSP_BLOCK;
        else if (st->display == DSP_INLINE_FLEX) st->display = DSP_FLEX;
    }
    /* A flex item is blockified; its alignment inside the line comes from the container. */
    if (par && (par->display == DSP_FLEX || par->display == DSP_INLINE_FLEX) && st->position < POS_ABSOLUTE) {
        st->float_ = FL_NONE;
        if (st->display == DSP_INLINE || st->display == DSP_INLINE_BLOCK) st->display = DSP_BLOCK;
        else if (st->display == DSP_INLINE_FLEX) st->display = DSP_FLEX;
    }
    if (st->display == DSP_LIST_ITEM && !st->list_style) st->list_style = LS_NONE;
}

/* Cascade for one element. Kept apart from resolve_node so its scratch arrays do not pile up on the
 * stack along a deep tree. */
static void compute_style(Node *c, const Style *par, Sheet **sheets, int nsheets, int vw) {
    Style *st = c->style;
    style_init(st, par);
    /* Gather matching rules: UA first, then author sheets in order. */
    int nh = 0;
    uint32_t seq = 0;
    for (int si = 0; si < nsheets; si++) {
        Sheet *sh = sheets[si];
        for (int i = 0; sh && i < sh->count; i++, seq++) {
            const Rule *r = &sh->rules[i];
            if (!rule_may_match(r, c)) continue;
            if ((r->min_w && vw < r->min_w) || (r->max_w && vw > r->max_w)) continue;
            if (!match_from(&r->sel, r->sel.n - 1, c)) continue;
            if (nh == hit_cap) {
                int cap = hit_cap ? hit_cap * 2 : 128;
                Hit *h = realloc(hits, sizeof(Hit) * (size_t)cap);
                if (!h) break;
                hits = h; hit_cap = cap;
            }
            hits[nh].rule = r;
            hits[nh].key = (uint64_t)r->origin << 56 | (uint64_t)r->sel.spec << 24 | (seq & 0xffffff);
            nh++;
        }
    }
    for (int i = 1; i < nh; i++) { /* insertion sort: lists are short and mostly ordered */
        Hit h = hits[i];
        int j = i - 1;
        while (j >= 0 && hits[j].key > h.key) { hits[j + 1] = hits[j]; j--; }
        hits[j + 1] = h;
    }
    Buf pres = {0};
    presentational(c, &pres);
    Arena tmp_arena = {0};
    Decl pdecls[64], idecls[64];
    int np = pres.len ? parse_decls(&tmp_arena, pres.data, pres.data + pres.len, pdecls, 64) : 0;
    const char *inline_css = dom_get_attr(c, "style");
    int ni = inline_css ? parse_decls(&tmp_arena, inline_css, inline_css + strlen(inline_css), idecls, 64) : 0;
    /* Order: UA rules, presentational hints, author rules, inline; then the same for !important. */
    int first_author = 0;
    while (first_author < nh && hits[first_author].rule->origin == 0) first_author++;
    for (int imp = 0; imp < 2; imp++)
        for (int fonts = 1; fonts >= 0; fonts--) {
            for (int i = 0; i < nh; i++) {
                if (i == first_author && !imp)
                    for (int k = 0; k < np; k++) apply_decl(st, par, &pdecls[k], fonts);
                const Rule *r = hits[i].rule;
                for (int k = 0; k < r->ndecls; k++) if (r->decls[k].important == imp) apply_decl(st, par, &r->decls[k], fonts);
            }
            if (first_author >= nh && !imp) for (int k = 0; k < np; k++) apply_decl(st, par, &pdecls[k], fonts);
            for (int k = 0; k < ni; k++) if (idecls[k].important == imp) apply_decl(st, par, &idecls[k], fonts);
        }
    free(pres.data);
    arena_free(&tmp_arena);
    finish_style(st, par);
    if (c->tag == TAG_NOSCRIPT && c->doc->scripting) st->display = DSP_NONE;
}

static void resolve_node(Node *n, const Style *par, Sheet **sheets, int nsheets, int vw) {
    for (Node *c = n->first_child; c; c = c->next) {
        if (c->type != NODE_ELEMENT) continue;
        if (!c->style) { c->style = calloc(1, sizeof(Style)); if (!c->style) continue; }
        compute_style(c, par, sheets, nsheets, vw);
        if (c->style->display != DSP_NONE) resolve_node(c, c->style, sheets, nsheets, vw);
    }
}

void css_resolve(Document *d, Sheet *author, int vw, int vh) {
    g_vw = vw;
    g_vh = vh;
    Sheet *list[64];
    int n = 0;
    list[n++] = ua_sheet();
    for (Sheet *s = author; s && n < 64; s = s->next) list[n++] = s;
    resolve_node(d->root, NULL, list, n, vw);
    d->dirty &= ~(unsigned)DIRTY_STYLE;
}
