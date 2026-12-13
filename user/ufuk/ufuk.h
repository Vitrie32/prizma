#pragma once
/* Ufuk (Skyline) engine: HTML parser, DOM, CSS, layout, painting.
 * One Page owns a Document, its style sheets, images and the current Layout.
 * Pointers to Node stay valid until the Document is freed, so a script engine can hold them. */
#include <gfx.h>
#include <net.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct Buf;

/* ---------------------------------------------------------------- DOM */

enum NodeType { NODE_DOCUMENT = 1, NODE_ELEMENT, NODE_TEXT, NODE_COMMENT, NODE_FRAGMENT };

/* X(ENUM, name, flags) flags: V void element, H head-only metadata */
#define TAG_LIST(X) \
    X(A,"a") X(ABBR,"abbr") X(ADDRESS,"address") X(ARTICLE,"article") X(ASIDE,"aside") X(AUDIO,"audio") \
    X(B,"b") X(BASE,"base") X(BIG,"big") X(BLOCKQUOTE,"blockquote") X(BODY,"body") X(BR,"br") \
    X(BUTTON,"button") X(CANVAS,"canvas") X(CAPTION,"caption") X(CENTER,"center") X(CITE,"cite") \
    X(CODE,"code") X(COL,"col") X(COLGROUP,"colgroup") X(DD,"dd") X(DEL,"del") X(DETAILS,"details") \
    X(DFN,"dfn") X(DIALOG,"dialog") X(DIV,"div") X(DL,"dl") X(DT,"dt") X(EM,"em") X(EMBED,"embed") \
    X(FIELDSET,"fieldset") X(FIGCAPTION,"figcaption") X(FIGURE,"figure") X(FONT,"font") \
    X(FOOTER,"footer") X(FORM,"form") X(H1,"h1") X(H2,"h2") X(H3,"h3") X(H4,"h4") X(H5,"h5") X(H6,"h6") \
    X(HEAD,"head") X(HEADER,"header") X(HR,"hr") X(HTML,"html") X(I,"i") X(IFRAME,"iframe") \
    X(IMG,"img") X(INPUT,"input") X(INS,"ins") X(KBD,"kbd") X(LABEL,"label") X(LEGEND,"legend") \
    X(LI,"li") X(LINK,"link") X(MAIN,"main") X(MARK,"mark") X(META,"meta") X(NAV,"nav") \
    X(NOSCRIPT,"noscript") X(OBJECT,"object") X(OL,"ol") X(OPTGROUP,"optgroup") X(OPTION,"option") \
    X(P,"p") X(PARAM,"param") X(PICTURE,"picture") X(PRE,"pre") X(Q,"q") X(S,"s") X(SAMP,"samp") \
    X(SCRIPT,"script") X(SECTION,"section") X(SELECT,"select") X(SMALL,"small") X(SOURCE,"source") \
    X(SPAN,"span") X(STRIKE,"strike") X(STRONG,"strong") X(STYLE,"style") X(SUB,"sub") \
    X(SUMMARY,"summary") X(SUP,"sup") X(SVG,"svg") X(TABLE,"table") X(TBODY,"tbody") X(TD,"td") \
    X(TEMPLATE,"template") X(TEXTAREA,"textarea") X(TFOOT,"tfoot") X(TH,"th") X(THEAD,"thead") \
    X(TIME,"time") X(TITLE,"title") X(TR,"tr") X(TRACK,"track") X(TT,"tt") X(U,"u") X(UL,"ul") \
    X(VAR,"var") X(VIDEO,"video") X(WBR,"wbr")

enum Tag {
    TAG_NONE = 0,
#define X(e, n) TAG_##e,
    TAG_LIST(X)
#undef X
    TAG_COUNT
};

typedef struct Attr { char *name, *value; struct Attr *next; } Attr;
typedef struct Document Document;
typedef struct Style Style;
typedef struct Box Box;
typedef struct Node Node;

struct Node {
    uint8_t type;               /* NODE_* */
    uint8_t tag;                /* TAG_* for elements, TAG_NONE for unknown elements and other nodes */
    uint8_t flags;              /* NF_* */
    Node *parent, *first_child, *last_child, *prev, *next;
    char *name;                 /* lower-case tag name (elements) */
    char *text;                 /* character data (text and comment nodes), UTF-8 */
    Attr *attrs;
    Document *doc;
    Style *style;               /* computed style; set by the style pass, owned by the Document */
    void *user;                 /* free slot for a script binding */
    int meas_gen, meas_min, meas_max; /* layout cache: min/max content width of this pass */
    Node *all_next;             /* allocation list, for freeing */
};
enum { NF_CHECKED = 1, NF_DISABLED = 2, NF_USER_VALUE = 4 };

enum { DIRTY_STYLE = 1, DIRTY_LAYOUT = 2 };

struct Document {
    Node *root;                 /* NODE_DOCUMENT */
    Node *html, *head, *body;
    char *title;                /* text of <title>, collapsed; NULL if none */
    char *base_url;
    uint32_t dirty;             /* DIRTY_* bits: set by dom_mark_dirty, cleared by page_layout */
    int layout_gen;
    Node *focus;                /* focused form control, or NULL */
    int caret;                  /* byte offset of the caret inside the focused control's value */
    Node *all;                  /* every node ever created, newest first */
    bool scripting;             /* a script runtime serves this page: <noscript> content stays hidden */
};

Document *doc_new(void);
void doc_free(Document *d);
Node *dom_create_element(Document *d, const char *name);
Node *dom_create_text(Document *d, const char *text, size_t len);
Node *dom_create_comment(Document *d, const char *text, size_t len);
void dom_append_child(Node *parent, Node *child);
void dom_insert_before(Node *parent, Node *child, Node *ref); /* ref NULL appends */
void dom_remove_child(Node *parent, Node *child);
const char *dom_get_attr(const Node *n, const char *name);     /* NULL if absent */
void dom_set_attr(Node *n, const char *name, const char *value);
void dom_remove_attr(Node *n, const char *name);
bool dom_has_class(const Node *n, const char *cls);
Node *dom_get_element_by_id(Document *d, const char *id);
Node *dom_first_by_tag(Node *root, int tag);
char *dom_text_content(const Node *n);                          /* malloc'd */
void dom_set_text_content(Node *n, const char *text);
void dom_mark_dirty(Node *n, unsigned flags);                   /* DIRTY_STYLE | DIRTY_LAYOUT */
int dom_tag_from_name(const char *name);
bool dom_is_void(int tag);
Node *dom_clone(Node *n, bool deep);                            /* the copy is detached */
bool dom_contains(const Node *a, const Node *b);                /* b is a or inside a */
bool dom_is_connected(const Node *n);                           /* reachable from the document root */
/* Markup of a node (outer) or of its children (inner). */
void dom_serialize(const Node *n, struct Buf *out, bool outer);
static inline bool is_element(const Node *n, int tag) { return n && n->type == NODE_ELEMENT && n->tag == tag; }

/* ---------------------------------------------------------------- HTML */

/* Parses markup as the children of context (innerHTML); nodes are created in context's Document. */
bool html_parse_fragment(Document *d, Node *context, const char *s, size_t len);

/* Parses data (bytes in the declared or sniffed charset, converted to UTF-8) into a new Document. */
Document *html_parse(const char *data, size_t len, const char *content_type, const char *base_url);
/* Decodes character references in place-free fashion: returns a malloc'd UTF-8 string. */
char *html_decode_entities(const char *s, size_t len, bool in_attribute);

/* ---------------------------------------------------------------- CSS */

enum Display { DSP_NONE, DSP_INLINE, DSP_BLOCK, DSP_INLINE_BLOCK, DSP_LIST_ITEM, DSP_TABLE, DSP_TABLE_ROW_GROUP,
               DSP_TABLE_ROW, DSP_TABLE_CELL, DSP_TABLE_CAPTION, DSP_TABLE_COLUMN, DSP_FLEX, DSP_INLINE_FLEX };
enum Position { POS_STATIC, POS_RELATIVE, POS_ABSOLUTE, POS_FIXED };
enum Float { FL_NONE, FL_LEFT, FL_RIGHT };
enum FlexDir { FD_ROW, FD_ROW_REVERSE, FD_COLUMN, FD_COLUMN_REVERSE };
enum FlexAlign { FA_AUTO, FA_STRETCH, FA_START, FA_END, FA_CENTER, FA_BASELINE, FA_BETWEEN, FA_AROUND, FA_EVENLY };
enum PaintKind { PK_UNSET, PK_NONE, PK_COLOR };
enum Align { A_LEFT, A_CENTER, A_RIGHT, A_JUSTIFY };
enum WhiteSpace { WS_NORMAL, WS_NOWRAP, WS_PRE, WS_PRE_WRAP, WS_PRE_LINE };
enum ListStyle { LS_NONE, LS_DISC, LS_CIRCLE, LS_SQUARE, LS_DECIMAL, LS_LOWER_ALPHA, LS_UPPER_ALPHA,
                 LS_LOWER_ROMAN, LS_UPPER_ROMAN };
enum VAlign { VA_BASELINE, VA_TOP, VA_MIDDLE, VA_BOTTOM, VA_SUB, VA_SUPER };
enum BorderStyle { BS_NONE, BS_SOLID, BS_DASHED, BS_DOTTED };
enum Side { S_TOP, S_RIGHT, S_BOTTOM, S_LEFT };
enum LenKind { L_AUTO, L_PX, L_PCT };
typedef struct { float v; uint8_t kind; } Len;

struct Style {
    uint8_t display, text_align, white_space, list_style, valign;
    uint8_t italic, bold, monospace, underline, strike, hidden, has_bg, collapse;
    uint8_t border_style[4], uppercase, lowercase;
    uint8_t position, float_, clear;                  /* Position, Float, bit 1 = left, bit 2 = right */
    uint8_t box_sizing_border, bg_set, border_set;    /* the author styled the background or border: controls respect it */
    uint8_t flex_dir, flex_wrap, justify, align_items, align_self;
    uint8_t fill_kind, stroke_kind;                    /* PaintKind, for inline svg */
    uint32_t color, bg;
    uint32_t border_color[4];
    float font_size;            /* px */
    float line_height;          /* factor of font size when > 0 */
    float line_height_px;       /* absolute, when > 0 */
    Len margin[4], padding[4];
    Len width, height, min_width, max_width, min_height;
    int border_w[4];
    int radius;
    Len text_indent;
    int spacing;                /* table cell spacing, px */
    uint8_t overflow_hidden;
    Len inset[4];               /* top, right, bottom, left of positioned boxes */
    Len max_height;
    int z_index;
    float flex_grow, flex_shrink;
    Len flex_basis;
    int order, row_gap, col_gap;
    uint32_t fill, stroke;
    float stroke_w;
    const char *bg_url;         /* background-image url, interned (never freed), NULL for none */
    Len bg_pos[2], bg_size[2];  /* background-position x, y; background-size w, h */
    uint8_t bg_repeat, bg_size_mode; /* 0 repeat, 1 repeat-x, 2 repeat-y, 3 no-repeat; 1 cover, 2 contain */
};
#define COLOR_CURRENT 0x40000000u
#define COLOR_TRANSPARENT 0x80000000u

typedef struct Rule Rule;
typedef struct Sheet { Rule *rules; int count, cap; void *arena; struct Sheet *next; } Sheet;

Sheet *css_parse(const char *css, size_t len, int origin);
void css_free(Sheet *s);
/* Resolves the style of every element under doc->root: UA sheet, presentational attributes,
 * author sheets (in order), then style="". */
void css_resolve(Document *d, Sheet *author, int viewport_w, int viewport_h);
const Style *css_default_style(void);
/* Finds @import urls in sheet text, in order (malloc'd strings, NULL terminated array). */
char **css_imports(const char *css, size_t len);
uint32_t css_parse_color(const char *s, size_t len, bool *ok);

/* Selector lists for querySelector and matches(). */
typedef struct SelectorList SelectorList;
SelectorList *css_selectors_parse(const char *text);            /* NULL if the text is not a supported selector */
bool css_selectors_match(const SelectorList *l, const Node *n);
void css_selectors_free(SelectorList *l);

/* ---------------------------------------------------------------- images */

typedef struct Image {
    char *url;
    int w, h;
    int nw, nh;                 /* natural size when the pixels are a scaled-up raster of a vector image, else 0 */
    uint32_t *px;               /* 0xAARRGGBB, straight alpha; NULL while loading or if it failed */
    bool failed, requested;
    uint32_t *scaled; int sw, sh;
    struct Image *next;
} Image;
bool image_decode(Image *img, const void *data, size_t len);
void image_free(Image *img);
void image_draw(Canvas c, Image *img, Rect dest);

/* ---------------------------------------------------------------- inline svg */

/* Draws the <svg> element svg into r (device pixels); color is the CSS color for currentColor. */
void svg_paint(Canvas c, const Node *svg, Rect r, uint32_t color);
/* Natural size from the viewBox, 0 if there is none. */
void svg_viewbox(const Node *svg, float *w, float *h);
/* Rasterizes an SVG file (an <img src> or background) into img; false if data is not SVG. */
bool svg_decode(Image *img, const void *data, size_t len);

/* ---------------------------------------------------------------- web fonts */

enum WebFace { WF_SANS, WF_BOLD, WF_ITALIC, WF_BOLD_ITALIC, WF_MONO };
bool webfont_load(void);
/* Picks the atlas font closest to px for the face; returns an opaque index, -1 if none. */
int webfont_pick(int face, float px);
int webfont_ascent(int font);
int webfont_descent(int font);
int webfont_size(int font);
int webfont_width(int font, const char *s, size_t n);          /* pixels, rounded up */
int webfont_width16(int font, const char *s, size_t n);        /* 1/16 px */
int webfont_advance(int font, uint32_t cp);                    /* 1/16 px */
int webfont_draw(Canvas c, int x, int baseline, int font, Color color, const char *s, size_t n);

/* ---------------------------------------------------------------- layout */

enum BoxKind { BK_BLOCK, BK_LINE, BK_TEXT, BK_IMAGE, BK_CONTROL, BK_DECO, BK_SVG };

struct Box {
    uint8_t kind;
    uint8_t marker;             /* list item: 1 = has marker */
    uint8_t selected_row;
    Node *node;
    Style *style;
    int x, y, w, h;             /* border box, page coordinates */
    int ink_b;                  /* lowest pixel any descendant paints to */
    Box *first, *last, *next;
    char *text; int len;        /* BK_TEXT */
    int font, baseline;         /* BK_TEXT: web font and baseline offset from y */
    Node *link;                 /* nearest <a href> ancestor */
    Image *image;               /* BK_IMAGE */
    Image *bg_image;            /* background-image of a block or control */
    int list_index;             /* list item ordinal */
    uint32_t color;
};

int ufuk_style_font(const Style *st);                          /* web font for a computed style */

typedef struct { Rect r; Node *node; } Hot;         /* clickable region: link or control */
typedef struct { Rect r; int index; } Match;

typedef struct Layout {
    Box *root;
    int width, height;          /* viewport width used; page height */
    Hot *hot; int nhot, hot_cap;
    Match *matches; int nmatches, current_match;
    void *arena;
} Layout;

typedef struct SheetRef { Sheet *sheet; char *url; } SheetRef;

typedef struct Page {
    Document *doc;
    char *url;
    Sheet *sheets;              /* author sheets, in document order */
    SheetRef *refs; int nrefs;  /* <link rel=stylesheet> placeholders in `sheets` still to be fetched */
    Image *images;
    Layout layout;
    int viewport_w, viewport_h;
    bool has_layout;
} Page;

Page *page_new(const char *url);
void page_free(Page *p);
/* Parses a document and collects inline <style> sheets. */
void page_set_html(Page *p, const char *data, size_t len, const char *content_type);
/* Fetches <link rel=stylesheet> and @import sheets with net_fetch (blocking). */
void page_fetch_styles(Page *p);
/* Fetches and decodes one pending image; returns true if something changed. */
bool page_fetch_next_image(Page *p);
int page_pending_images(const Page *p);
Image *page_image_for_url(Page *p, const char *url, bool create);
void page_layout(Page *p, int viewport_w, int viewport_h);
int page_height(const Page *p);
/* Paints the page into c: the page-space row `scroll_y` appears at the top of `view`. */
void page_paint(Page *p, Canvas c, Rect view, int scroll_y);
/* Link or control under a page-space point, or NULL. If r is not NULL the region is stored there. */
Node *page_hit(const Page *p, int x, int y, Rect *r);
/* The deepest element whose box contains a page-space point (any element, not only links). */
Node *page_element_at(const Page *p, int x, int y);
/* Bounding box of an element in page space; false when it has no box (display:none, detached). */
bool page_node_rect(const Page *p, const Node *n, Rect *r);
/* The href of the link that contains n (resolved against the page URL), "" if none. */
bool page_link_url(const Page *p, const Node *n, char *out, size_t size);
/* Page-space y of an element (anchor targets); -1 if it has no box. */
int page_node_y(const Page *p, const Node *n);
int page_find(Page *p, const char *needle);                    /* returns the match count */
int page_find_step(Page *p, int dir);                          /* moves to the next match; returns its page y or -1 */

/* Forms */
Node *form_owner(Node *control);
/* Builds the request for submitting `form` (submitter may be NULL). POST fills *body (malloc'd). */
bool form_request(Page *p, Node *form, Node *submitter, char *url, size_t url_size, char **body);
void form_reset(Node *form);                                   /* restores edited text fields */
void control_click(Page *p, Node *control);                    /* toggles a checkbox, selects a radio */
enum ControlKind { CT_NONE, CT_TEXT, CT_PASSWORD, CT_BUTTON, CT_SUBMIT, CT_RESET, CT_CHECKBOX, CT_RADIO,
                   CT_TEXTAREA, CT_SELECT, CT_HIDDEN, CT_FILE };
int control_kind(const Node *n);                               /* CT_NONE for other elements */
const char *control_value(const Node *n);                      /* input: value; textarea: text; select: selected option's value */
const char *control_label(const Node *n);                      /* what a control shows when it is not being edited */
bool control_checked(const Node *n);
void control_set_value(Node *n, const char *value);
bool control_is_text(const Node *n);
bool control_is_textarea(const Node *n);

char *url_encode(const char *s, size_t n, bool plus_for_space);
