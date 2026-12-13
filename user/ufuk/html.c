/* HTML tokenizer and tree builder: a pragmatic subset of the HTML5 algorithm. It repairs the usual
 * mistakes of real pages (missing html/head/body, unclosed p/li/td, misplaced table content,
 * stray end tags) and never fails; broken markup just yields a different tree. */
#include "ufuk.h"
#include "util.h"

enum { MAX_DEPTH = 200, MAX_NODES = 250000, MAX_INPUT = 12 * 1024 * 1024 };

/* ---------------------------------------------------------------- characters */

static const char *const latin1_names[96] = {
    "nbsp","iexcl","cent","pound","curren","yen","brvbar","sect","uml","copy","ordf","laquo","not","shy","reg","macr",
    "deg","plusmn","sup2","sup3","acute","micro","para","middot","cedil","sup1","ordm","raquo","frac14","frac12","frac34","iquest",
    "Agrave","Aacute","Acirc","Atilde","Auml","Aring","AElig","Ccedil","Egrave","Eacute","Ecirc","Euml","Igrave","Iacute","Icirc","Iuml",
    "ETH","Ntilde","Ograve","Oacute","Ocirc","Otilde","Ouml","times","Oslash","Ugrave","Uacute","Ucirc","Uuml","Yacute","THORN","szlig",
    "agrave","aacute","acirc","atilde","auml","aring","aelig","ccedil","egrave","eacute","ecirc","euml","igrave","iacute","icirc","iuml",
    "eth","ntilde","ograve","oacute","ocirc","otilde","ouml","divide","oslash","ugrave","uacute","ucirc","uuml","yacute","thorn","yuml",
};
static const struct { const char *name; uint32_t cp; } extra_names[] = {
    {"quot",34},{"amp",38},{"apos",39},{"lt",60},{"gt",62},{"OElig",338},{"oelig",339},{"Scaron",352},{"scaron",353},
    {"Yuml",376},{"fnof",402},{"circ",710},{"tilde",732},{"ensp",8194},{"emsp",8195},{"thinsp",8201},{"zwnj",8204},
    {"zwj",8205},{"lrm",8206},{"rlm",8207},{"hyphen",8208},{"ndash",8211},{"mdash",8212},{"lsquo",8216},{"rsquo",8217},
    {"sbquo",8218},{"ldquo",8220},{"rdquo",8221},{"bdquo",8222},{"dagger",8224},{"Dagger",8225},{"bull",8226},
    {"hellip",8230},{"permil",8240},{"prime",8242},{"Prime",8243},{"lsaquo",8249},{"rsaquo",8250},{"oline",8254},
    {"frasl",8260},{"euro",8364},{"trade",8482},{"larr",8592},{"uarr",8593},{"rarr",8594},{"darr",8595},{"harr",8596},
    {"rArr",8658},{"hArr",8660},{"minus",8722},{"lowast",8727},{"radic",8730},{"infin",8734},{"asymp",8776},{"ne",8800},
    {"equiv",8801},{"le",8804},{"ge",8805},{"sum",8721},{"part",8706},{"nabla",8711},{"empty",8709},{"isin",8712},
    {"cap",8745},{"cup",8746},{"int",8747},{"there4",8756},{"sim",8764},{"hearts",9829},{"diams",9830},{"spades",9824},
    {"clubs",9827},{"loz",9674},{"check",10003},{"alpha",945},{"beta",946},{"gamma",947},{"delta",948},{"epsilon",949},
    {"lambda",955},{"mu",956},{"pi",960},{"sigma",963},{"omega",969},{"Omega",937},{"Delta",916},{"Sigma",931},
    {"Pi",928},{"theta",952},{"phi",966},{"tau",964},{"Gamma",915},{"Lambda",923},{"Phi",934},{"Psi",936},{"psi",968},
    {"eta",951},{"rho",961},{"nu",957},{"chi",967},{"zeta",950},{"kappa",954},{"iota",953},{"xi",958},{"upsilon",965},
};
static const uint16_t cp1252[32] = {
    0x20ac,0x81,0x201a,0x192,0x201e,0x2026,0x2020,0x2021,0x2c6,0x2030,0x160,0x2039,0x152,0x8d,0x17d,0x8f,
    0x90,0x2018,0x2019,0x201c,0x201d,0x2022,0x2013,0x2014,0x2dc,0x2122,0x161,0x203a,0x153,0x9d,0x17e,0x178,
};

static uint32_t named_entity(const char *name, size_t n) {
    for (int i = 0; i < 96; i++)
        if (strlen(latin1_names[i]) == n && !memcmp(latin1_names[i], name, n)) return 160 + (uint32_t)i;
    for (size_t i = 0; i < sizeof(extra_names) / sizeof(*extra_names); i++)
        if (strlen(extra_names[i].name) == n && !memcmp(extra_names[i].name, name, n)) return extra_names[i].cp;
    return 0;
}

/* Decodes one reference starting at s[0] == '&'. Returns bytes consumed (0 if it is not one). */
static size_t decode_reference(const char *s, const char *end, bool in_attr, uint32_t *cp) {
    const char *p = s + 1;
    if (p < end && *p == '#') {
        p++;
        bool hex = p < end && (*p == 'x' || *p == 'X');
        if (hex) p++;
        uint32_t v = 0;
        const char *digits = p;
        while (p < end && (hex ? uf_hex(*p) >= 0 : uf_digit(*p))) {
            if (v < 0x110000) v = v * (hex ? 16 : 10) + (uint32_t)(hex ? uf_hex(*p) : *p - '0');
            p++;
        }
        if (p == digits) return 0;
        if (p < end && *p == ';') p++;
        if (v == 0 || v > 0x10ffff || (v >= 0xd800 && v <= 0xdfff)) v = 0xfffd;
        else if (v >= 0x80 && v < 0xa0) v = cp1252[v - 0x80];
        *cp = v;
        return (size_t)(p - s);
    }
    const char *name = p;
    while (p < end && uf_alnum(*p) && p - name < 12) p++;
    size_t n = (size_t)(p - name);
    if (!n) return 0;
    uint32_t v = named_entity(name, n);
    if (!v) return 0;
    if (p < end && *p == ';') { *cp = v; return (size_t)(p + 1 - s); }
    /* Without the semicolon only the old, very common references count, and not inside attributes
     * where "?a=1&copy=2" is a query string. */
    if (in_attr && p < end && (*p == '=' || uf_alnum(*p))) return 0;
    if (v == '&' || v == '<' || v == '>' || v == '"' || v == 160 || v == 169 || v == 174) { *cp = v; return (size_t)(p - s); }
    return 0;
}

char *html_decode_entities(const char *s, size_t len, bool in_attribute) {
    char *out = malloc(len + 1);
    if (!out) return NULL;
    const char *end = s + len;
    size_t o = 0;
    while (s < end) {
        if (*s == '&') {
            uint32_t cp;
            size_t used = decode_reference(s, end, in_attribute, &cp);
            if (used) {
                /* A reference is never shorter than the UTF-8 it decodes to, so the buffer cannot overflow. */
                o += (size_t)uf_put_utf8(out + o, cp);
                s += used;
                continue;
            }
        }
        out[o++] = *s++;
    }
    out[o] = 0;
    return out;
}

/* ---------------------------------------------------------------- charsets */

static bool valid_utf8(const unsigned char *s, size_t n) {
    for (size_t i = 0; i < n;) {
        unsigned c = s[i];
        int k = c < 0x80 ? 0 : (c >= 0xc2 && c <= 0xdf) ? 1 : (c >= 0xe0 && c <= 0xef) ? 2 : (c >= 0xf0 && c <= 0xf4) ? 3 : -1;
        if (k < 0) return false;
        for (int j = 1; j <= k; j++)
            if (i + (size_t)j >= n || (s[i + (size_t)j] & 0xc0) != 0x80) return false;
        i += (size_t)k + 1;
    }
    return true;
}

/* Reads a charset label ("utf-8", "windows-1254") from a Content-Type value or a meta tag scan. */
static bool find_charset(const char *s, size_t n, char *out, size_t size) {
    const char *p = uf_memmem_i(s, n, "charset", 7);
    while (p) {
        p += 7;
        p = uf_skip_space(p);
        if (*p == '=') {
            p = uf_skip_space(p + 1);
            if (*p == '"' || *p == '\'') p++;
            size_t k = 0;
            while (*p && (uf_alnum(*p) || *p == '-' || *p == '_' || *p == ':') && k + 1 < size) out[k++] = (char)uf_lower((unsigned char)*p++);
            out[k] = 0;
            return k > 0;
        }
        size_t used = (size_t)(p - s);
        if (used >= n) break;
        p = uf_memmem_i(p, n - used, "charset", 7);
    }
    return false;
}

static char *latin_to_utf8(const char *data, size_t len, bool turkish) {
    char *out = malloc(len * 3 + 1);
    if (!out) return NULL;
    size_t o = 0;
    for (size_t i = 0; i < len; i++) {
        uint32_t c = (unsigned char)data[i];
        if (c >= 0x80 && c < 0xa0) c = cp1252[c - 0x80];
        else if (turkish) {
            switch (c) {
            case 0xd0: c = 0x11e; break; case 0xdd: c = 0x130; break; case 0xde: c = 0x15e; break;
            case 0xf0: c = 0x11f; break; case 0xfd: c = 0x131; break; case 0xfe: c = 0x15f; break;
            }
        }
        o += (size_t)uf_put_utf8(out + o, c);
    }
    out[o] = 0;
    return out;
}

/* Returns malloc'd UTF-8 text. */
static char *to_utf8(const char *data, size_t len, const char *content_type, size_t *out_len) {
    char label[32] = "";
    if (len >= 3 && !memcmp(data, "\xef\xbb\xbf", 3)) { data += 3; len -= 3; memcpy(label, "utf-8", 6); }
    if (!label[0] && content_type) find_charset(content_type, strlen(content_type), label, sizeof(label));
    if (!label[0]) find_charset(data, len < 3072 ? len : 3072, label, sizeof(label));
    char *out;
    bool turkish = !strcmp(label, "iso-8859-9") || !strcmp(label, "windows-1254") || !strcmp(label, "latin5") ||
                   !strcmp(label, "iso8859-9") || !strcmp(label, "cp1254") || !strcmp(label, "x-cp1254");
    bool western = !strcmp(label, "iso-8859-1") || !strcmp(label, "windows-1252") || !strcmp(label, "latin1") ||
                   !strcmp(label, "us-ascii") || !strcmp(label, "ascii") || !strcmp(label, "iso8859-1") || !strcmp(label, "cp1252");
    /* Bytes that are not valid UTF-8 despite a UTF-8 (or no) declaration are most likely Turkish single-byte text. */
    if (!turkish && !western && !valid_utf8((const unsigned char *)data, len)) turkish = true;
    if (turkish || western) out = latin_to_utf8(data, len, turkish);
    else out = uf_strndup(data, len);
    *out_len = out ? strlen(out) : 0;
    return out;
}

/* ---------------------------------------------------------------- tree builder */

typedef struct {
    Document *d;
    Node *stack[MAX_DEPTH + 1];
    int sp, nodes;
    bool in_body, fragment;
} Parser;

static Node *current(Parser *p) { return p->sp ? p->stack[p->sp - 1] : p->d->root; }
static void push(Parser *p, Node *n) { if (p->sp < MAX_DEPTH) p->stack[p->sp++] = n; }

static Node *make_element(Parser *p, const char *name) {
    if (p->nodes++ > MAX_NODES) return NULL;
    return dom_create_element(p->d, name);
}

static void ensure_html(Parser *p) {
    if (p->d->html) return;
    Node *h = make_element(p, "html");
    if (!h) return;
    dom_append_child(p->d->root, h);
    p->d->html = h;
    p->sp = 0;
    push(p, h);
}

static void open_head(Parser *p) {
    ensure_html(p);
    Document *d = p->d;
    if (!d->head) {
        d->head = make_element(p, "head");
        if (!d->head) return;
        dom_append_child(d->html, d->head);
    }
    if (p->sp < 2 || p->stack[p->sp - 1] != d->head) { p->sp = 1; push(p, d->head); }
}

static void ensure_body(Parser *p) {
    if (p->in_body) return;
    ensure_html(p);
    Document *d = p->d;
    if (!d->head) { d->head = make_element(p, "head"); if (d->head) dom_append_child(d->html, d->head); }
    p->sp = 1;
    if (!d->body) {
        d->body = make_element(p, "body");
        if (!d->body) return;
        dom_append_child(d->html, d->body);
    }
    push(p, d->body);
    p->in_body = true;
}

static bool is_table_part(int t) {
    return t == TAG_TABLE || t == TAG_TBODY || t == TAG_THEAD || t == TAG_TFOOT || t == TAG_TR;
}

/* Where a new node goes: normally into the current element; content that has no business inside
 * a table structure is moved in front of the table ("foster parenting"). */
static void insert_node(Parser *p, Node *n, bool table_content) {
    Node *cur = current(p);
    if (!table_content && cur->type == NODE_ELEMENT && is_table_part(cur->tag)) {
        for (int i = p->sp - 1; i >= 0; i--)
            if (p->stack[i]->tag == TAG_TABLE && p->stack[i]->parent) {
                dom_insert_before(p->stack[i]->parent, n, p->stack[i]);
                return;
            }
    }
    dom_append_child(cur, n);
}

static void add_text(Parser *p, const char *s, size_t n) {
    if (!n) return;
    bool blank = true;
    for (size_t i = 0; i < n; i++) if (!uf_space(s[i])) { blank = false; break; }
    Node *cur = current(p);
    if (!p->in_body) {
        if (blank) return;
        ensure_body(p);
        cur = current(p);
    }
    /* Whitespace between table parts is layout noise. */
    if (blank && cur->type == NODE_ELEMENT && is_table_part(cur->tag)) return;
    Node *last = cur->last_child;
    if (last && last->type == NODE_TEXT && !(cur->tag && is_table_part(cur->tag))) {
        size_t old = strlen(last->text);
        char *t = realloc(last->text, old + n + 1);
        if (!t) return;
        memcpy(t + old, s, n);
        t[old + n] = 0;
        last->text = t;
        return;
    }
    if (p->nodes++ > MAX_NODES) return;
    Node *t = dom_create_text(p->d, s, n);
    if (t) insert_node(p, t, false);
}

static int find_open(Parser *p, int tag, const char *name, int scope) {
    /* scope: 0 = until a table cell/table/html boundary, 1 = also stop at list boundaries (ul/ol) */
    for (int i = p->sp - 1; i >= 1; i--) {
        Node *n = p->stack[i];
        if (n->tag ? n->tag == tag : (name && n->name && !strcmp(n->name, name))) return i;
        int t = n->tag;
        if (t == TAG_TABLE || t == TAG_TD || t == TAG_TH || t == TAG_CAPTION || t == TAG_HTML || t == TAG_BODY) return -1;
        if (scope == 1 && (t == TAG_UL || t == TAG_OL || t == TAG_DL)) return -1;
    }
    return -1;
}
static void close_p(Parser *p) {
    int i = find_open(p, TAG_P, NULL, 0);
    if (i > 0) p->sp = i;
}

static bool closes_p(int t) {
    switch (t) {
    case TAG_ADDRESS: case TAG_ARTICLE: case TAG_ASIDE: case TAG_BLOCKQUOTE: case TAG_CENTER: case TAG_DD:
    case TAG_DETAILS: case TAG_DIALOG: case TAG_DIV: case TAG_DL: case TAG_DT: case TAG_FIELDSET:
    case TAG_FIGCAPTION: case TAG_FIGURE: case TAG_FOOTER: case TAG_FORM: case TAG_H1: case TAG_H2:
    case TAG_H3: case TAG_H4: case TAG_H5: case TAG_H6: case TAG_HEADER: case TAG_HR: case TAG_LI:
    case TAG_MAIN: case TAG_NAV: case TAG_OL: case TAG_P: case TAG_PRE: case TAG_SECTION:
    case TAG_SUMMARY: case TAG_TABLE: case TAG_UL: return true;
    }
    return false;
}
static bool head_tag(int t) {
    return t == TAG_TITLE || t == TAG_META || t == TAG_LINK || t == TAG_STYLE || t == TAG_SCRIPT || t == TAG_BASE;
}

static void merge_attrs(Node *dst, Node *src_attrs_holder) {
    for (Attr *a = src_attrs_holder->attrs; a; a = a->next)
        if (!dom_get_attr(dst, a->name)) dom_set_attr(dst, a->name, a->value);
}

/* Applies the implied-end-tag and table rules for `tag`, then inserts and (unless void) pushes. */
static Node *start_element(Parser *p, Node *n) {
    int tag = n->tag;
    if (p->fragment && (tag == TAG_HTML || tag == TAG_HEAD || tag == TAG_BODY)) return NULL; /* ignored in a fragment */
    if (tag == TAG_HTML) {
        ensure_html(p);
        if (p->d->html) merge_attrs(p->d->html, n);
        return NULL;
    }
    if (tag == TAG_HEAD) { if (!p->in_body) open_head(p); return NULL; }
    if (tag == TAG_BODY) {
        ensure_body(p);
        if (p->d->body) merge_attrs(p->d->body, n);
        return NULL;
    }
    if (!p->in_body && head_tag(tag)) open_head(p);
    else ensure_body(p);

    if (closes_p(tag)) close_p(p);
    switch (tag) {
    case TAG_H1: case TAG_H2: case TAG_H3: case TAG_H4: case TAG_H5: case TAG_H6: {
        int t = current(p)->tag;
        if (t >= TAG_H1 && t <= TAG_H6) p->sp--;
        break;
    }
    case TAG_LI: { int i = find_open(p, TAG_LI, NULL, 1); if (i > 0) p->sp = i; break; }
    case TAG_DD: case TAG_DT: {
        int i = find_open(p, TAG_DD, NULL, 1), j = find_open(p, TAG_DT, NULL, 1);
        i = i > j ? i : j;
        if (i > 0) p->sp = i;
        break;
    }
    case TAG_OPTION: if (current(p)->tag == TAG_OPTION) p->sp--; break;
    case TAG_OPTGROUP: if (current(p)->tag == TAG_OPTION) p->sp--; if (current(p)->tag == TAG_OPTGROUP) p->sp--; break;
    case TAG_BUTTON: { int i = find_open(p, TAG_BUTTON, NULL, 0); if (i > 0) p->sp = i; break; }
    case TAG_A: { int i = find_open(p, TAG_A, NULL, 0); if (i > 0) p->sp = i; break; }
    case TAG_FORM: if (find_open(p, TAG_FORM, NULL, 0) > 0) return NULL; break;
    case TAG_TBODY: case TAG_THEAD: case TAG_TFOOT: case TAG_CAPTION: case TAG_COLGROUP: {
        for (int i = p->sp - 1; i >= 1; i--) {
            int t = p->stack[i]->tag;
            if (t == TAG_TABLE) break;
            if (t == TAG_TBODY || t == TAG_THEAD || t == TAG_TFOOT || t == TAG_CAPTION || t == TAG_COLGROUP) { p->sp = i; break; }
        }
        break;
    }
    case TAG_TR: case TAG_TD: case TAG_TH: {
        /* Close an open cell (and row for tr), then supply the missing tbody/tr. */
        for (int i = p->sp - 1; i >= 1; i--) {
            int t = p->stack[i]->tag;
            if (t == TAG_TABLE) break;
            bool hit = tag == TAG_TR ? t == TAG_TR : (t == TAG_TD || t == TAG_TH);
            if (tag == TAG_TR && (t == TAG_TD || t == TAG_TH)) continue;
            if (hit) { p->sp = i; break; }
        }
        if (tag == TAG_TR || tag == TAG_TD || tag == TAG_TH) {
            if (current(p)->tag == TAG_TABLE) {
                Node *tb = make_element(p, "tbody");
                if (tb) { insert_node(p, tb, true); push(p, tb); }
            }
            if (tag != TAG_TR && current(p)->tag != TAG_TR) {
                Node *tr = make_element(p, "tr");
                if (tr) { insert_node(p, tr, true); push(p, tr); }
            }
        }
        break;
    }
    }
    bool table_content = is_table_part(tag) || tag == TAG_TD || tag == TAG_TH || tag == TAG_CAPTION || tag == TAG_COLGROUP ||
                         tag == TAG_COL || tag == TAG_STYLE || tag == TAG_SCRIPT || tag == TAG_FORM || tag == TAG_INPUT;
    /* A hidden input or form directly in a table is allowed to stay (old layouts rely on it). */
    insert_node(p, n, table_content);
    if (!dom_is_void(tag)) push(p, n);
    return n;
}

static void end_element(Parser *p, const char *name) {
    int tag = dom_tag_from_name(name);
    if (tag == TAG_BODY || tag == TAG_HTML) return;
    if (tag == TAG_HEAD) { if (p->sp == 2 && p->stack[1]->tag == TAG_HEAD) p->sp = 1; return; }
    if (tag == TAG_BR) {
        Node *br = make_element(p, "br");
        if (br) { ensure_body(p); insert_node(p, br, false); }
        return;
    }
    if (tag == TAG_P) { int i = find_open(p, TAG_P, NULL, 0); if (i > 0) p->sp = i; return; }
    if (tag >= TAG_H1 && tag <= TAG_H6) {
        for (int i = p->sp - 1; i >= 1; i--) {
            int t = p->stack[i]->tag;
            if (t >= TAG_H1 && t <= TAG_H6) { p->sp = i; return; }
            if (t == TAG_TABLE || t == TAG_TD || t == TAG_TH) return;
        }
        return;
    }
    int limit = 1;
    for (int i = p->sp - 1; i >= limit; i--) {
        Node *n = p->stack[i];
        if (tag ? n->tag == tag : (n->name && !strcmp(n->name, name))) { p->sp = i; return; }
        int t = n->tag;
        /* An end tag inside a cell or list item cannot reach outside it. */
        if (t == TAG_TD || t == TAG_TH || t == TAG_CAPTION) { if (tag != TAG_TABLE && tag != TAG_TR && tag != TAG_TBODY && tag != TAG_THEAD && tag != TAG_TFOOT) return; }
        if (t == TAG_TABLE && tag != TAG_TABLE) return;
    }
}

/* ---------------------------------------------------------------- tokenizer */

static const char *skip_to(const char *s, const char *end, char c) {
    while (s < end && *s != c) s++;
    return s;
}

/* Parses attributes of a start tag starting at s; stores them on n. Returns the position of '>' (or end). */
static const char *parse_attrs(Node *n, const char *s, const char *end, bool *self_close) {
    *self_close = false;
    for (;;) {
        while (s < end && (uf_space(*s) || *s == '/')) {
            if (*s == '/' && s + 1 < end && s[1] == '>') *self_close = true;
            s++;
        }
        if (s >= end || *s == '>') return s;
        const char *name = s;
        while (s < end && !uf_space(*s) && *s != '=' && *s != '>' && !(*s == '/' && s + 1 < end && s[1] == '>')) s++;
        size_t nn = (size_t)(s - name);
        char lname[48];
        if (nn >= sizeof(lname)) nn = sizeof(lname) - 1;
        for (size_t i = 0; i < nn; i++) lname[i] = (char)uf_lower((unsigned char)name[i]);
        lname[nn] = 0;
        while (s < end && uf_space(*s)) s++;
        char *value = NULL;
        if (s < end && *s == '=') {
            s++;
            while (s < end && uf_space(*s)) s++;
            if (s < end && (*s == '"' || *s == '\'')) {
                char q = *s++;
                const char *v = s;
                s = skip_to(s, end, q);
                value = html_decode_entities(v, (size_t)(s - v), true);
                if (s < end) s++;
            } else {
                const char *v = s;
                while (s < end && !uf_space(*s) && *s != '>') s++;
                value = html_decode_entities(v, (size_t)(s - v), true);
            }
        }
        if (nn && !dom_get_attr(n, lname)) dom_set_attr(n, lname, value ? value : "");
        free(value);
    }
}

static void add_decoded_text(Parser *p, const char *s, size_t n, bool decode) {
    if (!decode) { add_text(p, s, n); return; }
    char *t = html_decode_entities(s, n, false);
    if (t) { add_text(p, t, strlen(t)); free(t); }
}

static void tokenize(Parser *p, const char *s, size_t len) {
    const char *end = s + len, *text = s;
    while (s < end) {
        if (*s != '<') { s++; continue; }
        const char *tag = s;
        char next = s + 1 < end ? s[1] : 0;
        if (next == '!' || next == '?' || (next == '/' && s + 2 < end && !uf_alpha(s[2]) && s[2] != '>') ||
            uf_alpha(next) || (next == '/' && s + 2 < end && uf_alpha(s[2]))) {
            add_decoded_text(p, text, (size_t)(tag - text), true);
        } else { s++; continue; }

        if (next == '!' && s + 3 < end && s[2] == '-' && s[3] == '-') {
            const char *e = s + 4;
            while (e + 2 < end && !(e[0] == '-' && e[1] == '-' && e[2] == '>')) e++;
            s = e + 2 < end ? e + 3 : end;
        } else if (next == '!' || next == '?' || (next == '/' && !uf_alpha(s[2]))) {
            s = skip_to(s, end, '>');
            if (s < end) s++;
        } else if (next == '/') {
            const char *name = s + 2, *e = name;
            while (e < end && !uf_space(*e) && *e != '>' && *e != '/') e++;
            char lname[48];
            size_t nn = (size_t)(e - name);
            if (nn >= sizeof(lname)) nn = sizeof(lname) - 1;
            for (size_t i = 0; i < nn; i++) lname[i] = (char)uf_lower((unsigned char)name[i]);
            lname[nn] = 0;
            s = skip_to(e, end, '>');
            if (s < end) s++;
            end_element(p, lname);
        } else {
            const char *name = s + 1, *e = name;
            while (e < end && !uf_space(*e) && *e != '>' && !(*e == '/' && e + 1 < end && e[1] == '>')) e++;
            char lname[48];
            size_t nn = (size_t)(e - name);
            if (nn >= sizeof(lname)) nn = sizeof(lname) - 1;
            for (size_t i = 0; i < nn; i++) lname[i] = (char)uf_lower((unsigned char)name[i]);
            lname[nn] = 0;
            Node *n = make_element(p, lname);
            bool self_close = false;
            s = e;
            if (n) s = parse_attrs(n, e, end, &self_close);
            if (s < end) s++; /* '>' */
            if (!n) { text = s; continue; }
            int t = n->tag;
            Node *placed = start_element(p, n);
            if (self_close && placed && !dom_is_void(t)) { /* foreign content (svg) honours <x/> */
                bool in_svg = false;
                for (Node *a = placed; a; a = a->parent) if (a->type == NODE_ELEMENT && a->tag == TAG_SVG) { in_svg = true; break; }
                if (in_svg && p->sp > 0 && current(p) == placed) p->sp--;
            }
            if (placed && (t == TAG_SCRIPT || t == TAG_STYLE || t == TAG_TEXTAREA || t == TAG_TITLE || t == TAG_IFRAME)) {
                /* Raw text up to the matching end tag; title and textarea still decode references. */
                size_t nl = strlen(lname);
                const char *e2 = s;
                for (;;) {
                    e2 = skip_to(e2, end, '<');
                    if (e2 >= end) break;
                    if (e2 + 1 < end && e2[1] == '/' && !uf_strncasecmp(e2 + 2, lname, nl) &&
                        (e2 + 2 + nl >= end || uf_space(e2[2 + nl]) || e2[2 + nl] == '>' || e2[2 + nl] == '/')) break;
                    e2++;
                }
                {
                    if (e2 > s) {
                        bool decode = t == TAG_TEXTAREA || t == TAG_TITLE;
                        char *tx = decode ? html_decode_entities(s, (size_t)(e2 - s), false) : uf_strndup(s, (size_t)(e2 - s));
                        if (tx) {
                            const char *body = tx;
                            if (t == TAG_TEXTAREA && *body == '\n') body++; /* the first newline is not content */
                            Node *tn = dom_create_text(p->d, body, strlen(body));
                            if (tn) dom_append_child(placed, tn);
                            free(tx);
                        }
                    }
                }
                s = e2;
                if (s < end) {
                    s = skip_to(s, end, '>');
                    if (s < end) s++;
                }
                if (p->sp > 0 && current(p) == placed) p->sp--;
            }
        }
        text = s;
    }
    if (text < end) add_decoded_text(p, text, (size_t)(end - text), true);
}

static char *collapse(const char *s) {
    Buf b = {0};
    bool space = false;
    for (; *s; s++) {
        if (uf_space(*s)) { space = b.len > 0; continue; }
        if (space) { buf_ch(&b, ' '); space = false; }
        buf_ch(&b, *s);
    }
    if (!b.data) return uf_strdup("");
    return b.data;
}

Document *html_parse(const char *data, size_t len, const char *content_type, const char *base_url) {
    Document *d = doc_new();
    if (!d) return NULL;
    if (len > MAX_INPUT) len = MAX_INPUT;
    size_t n;
    char *text = to_utf8(data, len, content_type, &n);
    Parser *p = calloc(1, sizeof(*p));
    if (!text || !p) { free(text); free(p); return d; }
    p->d = d;
    tokenize(p, text, n);
    ensure_body(p);
    free(text);
    free(p);
    if (d->head) {
        Node *t = dom_first_by_tag(d->head, TAG_TITLE);
        if (t) {
            char *raw = dom_text_content(t);
            d->title = collapse(raw);
            free(raw);
        }
    }
    if (base_url) d->base_url = uf_strdup(base_url);
    d->dirty = DIRTY_STYLE | DIRTY_LAYOUT;
    return d;
}

bool html_parse_fragment(Document *d, Node *context, const char *s, size_t len) {
    Parser *p = calloc(1, sizeof(*p));
    if (!p) return false;
    p->d = d;
    p->fragment = true;
    p->in_body = true;
    p->stack[p->sp++] = context;
    tokenize(p, s, len);
    free(p);
    d->dirty |= DIRTY_STYLE | DIRTY_LAYOUT;
    return true;
}
