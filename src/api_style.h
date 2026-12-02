
// ----------------------------------------------------------------------
// Media
// ----------------------------------------------------------------------

// What media queries and viewport units see.
enum { GAL_MEDIA_SCREEN, GAL_MEDIA_PRINT };
typedef struct {
    float   width, height;  // the viewport (initial containing block), CSS px
    float   dpr;            // device pixels per CSS pixel (resolution)
    int32_t type;           // GAL_MEDIA_SCREEN or GAL_MEDIA_PRINT
    int32_t dark;           // prefers-color-scheme: dark
    int32_t reduced_motion; // prefers-reduced-motion: reduce
    int32_t hover;          // hover: hover (1) or none (0)
    int32_t pointer;        // pointer: 0 none, 1 coarse, 2 fine
    int32_t color;          // bits per color component (0: monochrome)
    float   font_size;      // the "medium" font size, CSS px (0: 16)
} gal_media;

// A screen of the given size: dpr 1, light, hover, fine pointer, 8-bit color.
gal_media gal_screen(float width, float height);

// ----------------------------------------------------------------------
// Computed values
// ----------------------------------------------------------------------

// A length or percentage, as computed: px + pct% of the reference size
// (calc(50% - 10px) is px -10, pct 50), or a keyword. Expressions that do
// not reduce to that form (min(), max(), clamp() mixing % and lengths)
// keep kind GAL_L_CALC and calc, an expression resolved at layout time
// with gal_len_resolve.
enum {
    GAL_L_LEN,          // px + pct%
    GAL_L_AUTO,
    GAL_L_NONE,
    GAL_L_NORMAL,
    GAL_L_MIN_CONTENT,
    GAL_L_MAX_CONTENT,
    GAL_L_FIT_CONTENT,  // fit-content; fit-content(x) has px/pct as x and hasarg set
    GAL_L_CONTENT,      // flex-basis: content
    GAL_L_STRETCH,
    GAL_L_FR,           // grid tracks: px holds the flex factor
    GAL_L_CALC,         // see above
};
typedef struct gal_calc gal_calc;
typedef struct {
    float     px, pct;
    uint8_t   kind;       // GAL_L_
    uint8_t   haspct;     // pct is in play (50% and 0% differ from a length)
    uint8_t   hasarg;     // fit-content(x)
    uint8_t   pad;
    gal_calc const *calc; // GAL_L_CALC
} gal_len;

// The used value of a length against a reference size (the containing
// block's width, say); keywords give the fallback.
float gal_len_resolve(gal_len const *, float basis, float fallback);

// A color, resolved to sRGB (components may fall outside 0..1 for colors
// from wider spaces), straight alpha.
typedef struct { float r, g, b, a; } gal_color;

// Keyword sets. Each GAL_KWS_ list gives the keyword names in order; the
// enum values are GAL_<SET>_<NAME>.
#define GAL_KWS_DISPLAY(X) \
    X(DISPLAY, NONE, "none") X(DISPLAY, BLOCK, "block") X(DISPLAY, INLINE, "inline") \
    X(DISPLAY, INLINE_BLOCK, "inline-block") X(DISPLAY, FLOW_ROOT, "flow-root") \
    X(DISPLAY, LIST_ITEM, "list-item") X(DISPLAY, INLINE_LIST_ITEM, "inline list-item") \
    X(DISPLAY, FLEX, "flex") X(DISPLAY, INLINE_FLEX, "inline-flex") \
    X(DISPLAY, GRID, "grid") X(DISPLAY, INLINE_GRID, "inline-grid") \
    X(DISPLAY, TABLE, "table") X(DISPLAY, INLINE_TABLE, "inline-table") \
    X(DISPLAY, TABLE_ROW_GROUP, "table-row-group") X(DISPLAY, TABLE_HEADER_GROUP, "table-header-group") \
    X(DISPLAY, TABLE_FOOTER_GROUP, "table-footer-group") X(DISPLAY, TABLE_ROW, "table-row") \
    X(DISPLAY, TABLE_CELL, "table-cell") X(DISPLAY, TABLE_COLUMN_GROUP, "table-column-group") \
    X(DISPLAY, TABLE_COLUMN, "table-column") X(DISPLAY, TABLE_CAPTION, "table-caption") \
    X(DISPLAY, CONTENTS, "contents") X(DISPLAY, RUBY, "ruby") X(DISPLAY, RUBY_TEXT, "ruby-text")
#define GAL_KWS_POSITION(X) \
    X(POSITION, STATIC, "static") X(POSITION, RELATIVE, "relative") X(POSITION, ABSOLUTE, "absolute") \
    X(POSITION, FIXED, "fixed") X(POSITION, STICKY, "sticky")
#define GAL_KWS_FLOAT(X) \
    X(FLOAT, NONE, "none") X(FLOAT, LEFT, "left") X(FLOAT, RIGHT, "right") \
    X(FLOAT, INLINE_START, "inline-start") X(FLOAT, INLINE_END, "inline-end")
#define GAL_KWS_CLEAR(X) \
    X(CLEAR, NONE, "none") X(CLEAR, LEFT, "left") X(CLEAR, RIGHT, "right") X(CLEAR, BOTH, "both") \
    X(CLEAR, INLINE_START, "inline-start") X(CLEAR, INLINE_END, "inline-end")
#define GAL_KWS_BOXSIZING(X) X(BOXSIZING, CONTENT_BOX, "content-box") X(BOXSIZING, BORDER_BOX, "border-box")
#define GAL_KWS_OVERFLOW(X) \
    X(OVERFLOW, VISIBLE, "visible") X(OVERFLOW, HIDDEN, "hidden") X(OVERFLOW, CLIP, "clip") \
    X(OVERFLOW, SCROLL, "scroll") X(OVERFLOW, AUTO, "auto")
#define GAL_KWS_VISIBILITY(X) X(VISIBILITY, VISIBLE, "visible") X(VISIBILITY, HIDDEN, "hidden") X(VISIBILITY, COLLAPSE, "collapse")
#define GAL_KWS_BORDERSTYLE(X) \
    X(BORDERSTYLE, NONE, "none") X(BORDERSTYLE, HIDDEN, "hidden") X(BORDERSTYLE, DOTTED, "dotted") \
    X(BORDERSTYLE, DASHED, "dashed") X(BORDERSTYLE, SOLID, "solid") X(BORDERSTYLE, DOUBLE, "double") \
    X(BORDERSTYLE, GROOVE, "groove") X(BORDERSTYLE, RIDGE, "ridge") X(BORDERSTYLE, INSET, "inset") \
    X(BORDERSTYLE, OUTSET, "outset") X(BORDERSTYLE, AUTO, "auto")
#define GAL_KWS_FONTSTYLE(X) X(FONTSTYLE, NORMAL, "normal") X(FONTSTYLE, ITALIC, "italic") X(FONTSTYLE, OBLIQUE, "oblique")
#define GAL_KWS_TEXTALIGN(X) \
    X(TEXTALIGN, START, "start") X(TEXTALIGN, END, "end") X(TEXTALIGN, LEFT, "left") \
    X(TEXTALIGN, RIGHT, "right") X(TEXTALIGN, CENTER, "center") X(TEXTALIGN, JUSTIFY, "justify") \
    X(TEXTALIGN, MATCH_PARENT, "match-parent") X(TEXTALIGN, WEBKIT_CENTER, "-webkit-center") \
    X(TEXTALIGN, WEBKIT_LEFT, "-webkit-left") X(TEXTALIGN, WEBKIT_RIGHT, "-webkit-right")
#define GAL_KWS_TEXTALIGNLAST(X) \
    X(TEXTALIGNLAST, AUTO, "auto") X(TEXTALIGNLAST, START, "start") X(TEXTALIGNLAST, END, "end") \
    X(TEXTALIGNLAST, LEFT, "left") X(TEXTALIGNLAST, RIGHT, "right") X(TEXTALIGNLAST, CENTER, "center") \
    X(TEXTALIGNLAST, JUSTIFY, "justify") X(TEXTALIGNLAST, MATCH_PARENT, "match-parent")
#define GAL_KWS_TEXTTRANSFORM(X) \
    X(TEXTTRANSFORM, NONE, "none") X(TEXTTRANSFORM, CAPITALIZE, "capitalize") \
    X(TEXTTRANSFORM, UPPERCASE, "uppercase") X(TEXTTRANSFORM, LOWERCASE, "lowercase") \
    X(TEXTTRANSFORM, FULL_WIDTH, "full-width")
// white-space is a shorthand of these two (CSS Text 4).
#define GAL_KWS_WSCOLLAPSE(X) \
    X(WSCOLLAPSE, COLLAPSE, "collapse") X(WSCOLLAPSE, PRESERVE, "preserve") \
    X(WSCOLLAPSE, PRESERVE_BREAKS, "preserve-breaks") X(WSCOLLAPSE, PRESERVE_SPACES, "preserve-spaces") \
    X(WSCOLLAPSE, BREAK_SPACES, "break-spaces")
#define GAL_KWS_TEXTWRAP(X) X(TEXTWRAP, WRAP, "wrap") X(TEXTWRAP, NOWRAP, "nowrap") \
    X(TEXTWRAP, BALANCE, "balance") X(TEXTWRAP, STABLE, "stable") X(TEXTWRAP, PRETTY, "pretty")
#define GAL_KWS_WORDBREAK(X) X(WORDBREAK, NORMAL, "normal") X(WORDBREAK, BREAK_ALL, "break-all") \
    X(WORDBREAK, KEEP_ALL, "keep-all") X(WORDBREAK, BREAK_WORD, "break-word")
#define GAL_KWS_OVERFLOWWRAP(X) X(OVERFLOWWRAP, NORMAL, "normal") X(OVERFLOWWRAP, BREAK_WORD, "break-word") \
    X(OVERFLOWWRAP, ANYWHERE, "anywhere")
#define GAL_KWS_HYPHENS(X) X(HYPHENS, MANUAL, "manual") X(HYPHENS, NONE, "none") X(HYPHENS, AUTO, "auto")
#define GAL_KWS_DIRECTION(X) X(DIRECTION, LTR, "ltr") X(DIRECTION, RTL, "rtl")
#define GAL_KWS_UNICODEBIDI(X) X(UNICODEBIDI, NORMAL, "normal") X(UNICODEBIDI, EMBED, "embed") \
    X(UNICODEBIDI, ISOLATE, "isolate") X(UNICODEBIDI, BIDI_OVERRIDE, "bidi-override") \
    X(UNICODEBIDI, ISOLATE_OVERRIDE, "isolate-override") X(UNICODEBIDI, PLAINTEXT, "plaintext")
#define GAL_KWS_WRITINGMODE(X) X(WRITINGMODE, HORIZONTAL_TB, "horizontal-tb") \
    X(WRITINGMODE, VERTICAL_RL, "vertical-rl") X(WRITINGMODE, VERTICAL_LR, "vertical-lr") \
    X(WRITINGMODE, SIDEWAYS_RL, "sideways-rl") X(WRITINGMODE, SIDEWAYS_LR, "sideways-lr")
// vertical-align keywords; a length or percentage is GAL_VALIGN_LENGTH
// with the value in vertical_align_len.
#define GAL_KWS_VALIGN(X) \
    X(VALIGN, BASELINE, "baseline") X(VALIGN, SUB, "sub") X(VALIGN, SUPER, "super") \
    X(VALIGN, TEXT_TOP, "text-top") X(VALIGN, TEXT_BOTTOM, "text-bottom") X(VALIGN, MIDDLE, "middle") \
    X(VALIGN, TOP, "top") X(VALIGN, BOTTOM, "bottom") X(VALIGN, LENGTH, "-galley-length")
#define GAL_KWS_LISTPOS(X) X(LISTPOS, OUTSIDE, "outside") X(LISTPOS, INSIDE, "inside")
#define GAL_KWS_FLEXDIR(X) X(FLEXDIR, ROW, "row") X(FLEXDIR, ROW_REVERSE, "row-reverse") \
    X(FLEXDIR, COLUMN, "column") X(FLEXDIR, COLUMN_REVERSE, "column-reverse")
#define GAL_KWS_FLEXWRAP(X) X(FLEXWRAP, NOWRAP, "nowrap") X(FLEXWRAP, WRAP, "wrap") X(FLEXWRAP, WRAP_REVERSE, "wrap-reverse")
// Box alignment (justify-content, align-items and so on). Not every
// value is valid for every property; parsing checks. SAFE and UNSAFE are
// flags or'ed in.
#define GAL_KWS_ALIGN(X) \
    X(ALIGN, AUTO, "auto") X(ALIGN, NORMAL, "normal") X(ALIGN, STRETCH, "stretch") \
    X(ALIGN, START, "start") X(ALIGN, END, "end") X(ALIGN, FLEX_START, "flex-start") \
    X(ALIGN, FLEX_END, "flex-end") X(ALIGN, CENTER, "center") X(ALIGN, LEFT, "left") \
    X(ALIGN, RIGHT, "right") X(ALIGN, SELF_START, "self-start") X(ALIGN, SELF_END, "self-end") \
    X(ALIGN, BASELINE, "baseline") X(ALIGN, LAST_BASELINE, "last baseline") \
    X(ALIGN, SPACE_BETWEEN, "space-between") X(ALIGN, SPACE_AROUND, "space-around") \
    X(ALIGN, SPACE_EVENLY, "space-evenly") X(ALIGN, LEGACY, "legacy") \
    X(ALIGN, ANCHOR_CENTER, "anchor-center")
#define GAL_ALIGN_SAFE   0x40
#define GAL_ALIGN_UNSAFE 0x80
#define GAL_ALIGN_LEGACYF 0x20   // legacy left/right/center
#define GAL_KWS_GRIDFLOW(X) X(GRIDFLOW, ROW, "row") X(GRIDFLOW, COLUMN, "column") \
    X(GRIDFLOW, ROW_DENSE, "row dense") X(GRIDFLOW, COLUMN_DENSE, "column dense")
#define GAL_KWS_TABLELAYOUT(X) X(TABLELAYOUT, AUTO, "auto") X(TABLELAYOUT, FIXED, "fixed")
#define GAL_KWS_BORDERCOLLAPSE(X) X(BORDERCOLLAPSE, SEPARATE, "separate") X(BORDERCOLLAPSE, COLLAPSE, "collapse")
#define GAL_KWS_CAPTIONSIDE(X) X(CAPTIONSIDE, TOP, "top") X(CAPTIONSIDE, BOTTOM, "bottom")
#define GAL_KWS_EMPTYCELLS(X) X(EMPTYCELLS, SHOW, "show") X(EMPTYCELLS, HIDE, "hide")
#define GAL_KWS_ANIMDIR(X) X(ANIMDIR, NORMAL, "normal") X(ANIMDIR, REVERSE, "reverse") \
    X(ANIMDIR, ALTERNATE, "alternate") X(ANIMDIR, ALTERNATE_REVERSE, "alternate-reverse")
#define GAL_KWS_ANIMFILL(X) X(ANIMFILL, NONE, "none") X(ANIMFILL, FORWARDS, "forwards") \
    X(ANIMFILL, BACKWARDS, "backwards") X(ANIMFILL, BOTH, "both")
#define GAL_KWS_BLEND(X) X(BLEND, NORMAL, "normal") X(BLEND, MULTIPLY, "multiply") X(BLEND, SCREEN, "screen") \
    X(BLEND, OVERLAY, "overlay") X(BLEND, DARKEN, "darken") X(BLEND, LIGHTEN, "lighten") \
    X(BLEND, COLOR_DODGE, "color-dodge") X(BLEND, COLOR_BURN, "color-burn") X(BLEND, HARD_LIGHT, "hard-light") \
    X(BLEND, SOFT_LIGHT, "soft-light") X(BLEND, DIFFERENCE, "difference") X(BLEND, EXCLUSION, "exclusion") \
    X(BLEND, HUE, "hue") X(BLEND, SATURATION, "saturation") X(BLEND, COLOR, "color") \
    X(BLEND, LUMINOSITY, "luminosity") X(BLEND, PLUS_LIGHTER, "plus-lighter")
#define GAL_KWS_CONTAINERTYPE(X) X(CONTAINER, NORMAL, "normal") X(CONTAINER, SIZE, "size") \
    X(CONTAINER, INLINE_SIZE, "inline-size")
#define GAL_KWS_FILLRULE(X) X(FILLRULE, NONZERO, "nonzero") X(FILLRULE, EVENODD, "evenodd")
#define GAL_KWS_LINECAP(X) X(LINECAP, BUTT, "butt") X(LINECAP, ROUND, "round") X(LINECAP, SQUARE, "square")
#define GAL_KWS_LINEJOIN(X) X(LINEJOIN, MITER, "miter") X(LINEJOIN, ROUND, "round") X(LINEJOIN, BEVEL, "bevel") \
    X(LINEJOIN, MITER_CLIP, "miter-clip") X(LINEJOIN, ARCS, "arcs")
#define GAL_KWS_COLUMNFILL(X) X(COLUMNFILL, BALANCE, "balance") X(COLUMNFILL, AUTO, "auto") \
    X(COLUMNFILL, BALANCE_ALL, "balance-all")
// break-before/-after (break-inside takes auto and the avoid ones); the
// legacy "always" forces a break, as page does
#define GAL_KWS_BREAK(X) X(BREAK, AUTO, "auto") X(BREAK, AVOID, "avoid") X(BREAK, AVOID_PAGE, "avoid-page") \
    X(BREAK, AVOID_COLUMN, "avoid-column") X(BREAK, AVOID_REGION, "avoid-region") X(BREAK, ALWAYS, "always") \
    X(BREAK, ALL, "all") X(BREAK, PAGE, "page") X(BREAK, LEFT, "left") X(BREAK, RIGHT, "right") \
    X(BREAK, RECTO, "recto") X(BREAK, VERSO, "verso") X(BREAK, COLUMN, "column") X(BREAK, REGION, "region")
#define GAL_KWS_COLUMNSPAN(X) X(COLUMNSPAN, NONE, "none") X(COLUMNSPAN, ALL, "all")
#define GAL_KWS_ISOLATION(X) X(ISOLATION, AUTO, "auto") X(ISOLATION, ISOLATE, "isolate")
#define GAL_KWS_TRANSFORMBOX(X) X(TRANSFORMBOX, VIEW_BOX, "view-box") X(TRANSFORMBOX, CONTENT_BOX, "content-box") \
    X(TRANSFORMBOX, BORDER_BOX, "border-box") X(TRANSFORMBOX, FILL_BOX, "fill-box") X(TRANSFORMBOX, STROKE_BOX, "stroke-box")
#define GAL_KWS_OBJECTFIT(X) X(OBJECTFIT, FILL, "fill") X(OBJECTFIT, CONTAIN, "contain") \
    X(OBJECTFIT, COVER, "cover") X(OBJECTFIT, NONE, "none") X(OBJECTFIT, SCALE_DOWN, "scale-down")
#define GAL_KWS_TEXTOVERFLOW(X) X(TEXTOVERFLOW, CLIP, "clip") X(TEXTOVERFLOW, ELLIPSIS, "ellipsis")
#define GAL_KWS_BOXORIENT(X) X(BOXORIENT, HORIZONTAL, "horizontal") X(BOXORIENT, VERTICAL, "vertical") \
    X(BOXORIENT, INLINE_AXIS, "inline-axis") X(BOXORIENT, BLOCK_AXIS, "block-axis")
#define GAL_KWS_POINTEREVENTS(X) X(POINTEREVENTS, AUTO, "auto") X(POINTEREVENTS, NONE, "none")
#define GAL_KWS_DECOSTYLE(X) X(DECOSTYLE, SOLID, "solid") X(DECOSTYLE, DOUBLE, "double") \
    X(DECOSTYLE, DOTTED, "dotted") X(DECOSTYLE, DASHED, "dashed") X(DECOSTYLE, WAVY, "wavy")
#define GAL_KWS_BGREPEAT(X) X(BGREPEAT, REPEAT, "repeat") X(BGREPEAT, NO_REPEAT, "no-repeat") \
    X(BGREPEAT, SPACE, "space") X(BGREPEAT, ROUND, "round")
#define GAL_KWS_BGBOX(X) X(BGBOX, BORDER_BOX, "border-box") X(BGBOX, PADDING_BOX, "padding-box") \
    X(BGBOX, CONTENT_BOX, "content-box") X(BGBOX, TEXT, "text")
#define GAL_KWS_BGATTACH(X) X(BGATTACH, SCROLL, "scroll") X(BGATTACH, FIXED, "fixed") X(BGATTACH, LOCAL, "local")
#define GAL_KWS_CURSOR(X) \
    X(CURSOR, AUTO, "auto") X(CURSOR, DEFAULT, "default") X(CURSOR, NONE, "none") \
    X(CURSOR, CONTEXT_MENU, "context-menu") X(CURSOR, HELP, "help") X(CURSOR, POINTER, "pointer") \
    X(CURSOR, PROGRESS, "progress") X(CURSOR, WAIT, "wait") X(CURSOR, CELL, "cell") \
    X(CURSOR, CROSSHAIR, "crosshair") X(CURSOR, TEXT, "text") X(CURSOR, VERTICAL_TEXT, "vertical-text") \
    X(CURSOR, ALIAS, "alias") X(CURSOR, COPY, "copy") X(CURSOR, MOVE, "move") \
    X(CURSOR, NO_DROP, "no-drop") X(CURSOR, NOT_ALLOWED, "not-allowed") X(CURSOR, GRAB, "grab") \
    X(CURSOR, GRABBING, "grabbing") X(CURSOR, E_RESIZE, "e-resize") X(CURSOR, N_RESIZE, "n-resize") \
    X(CURSOR, NE_RESIZE, "ne-resize") X(CURSOR, NW_RESIZE, "nw-resize") X(CURSOR, S_RESIZE, "s-resize") \
    X(CURSOR, SE_RESIZE, "se-resize") X(CURSOR, SW_RESIZE, "sw-resize") X(CURSOR, W_RESIZE, "w-resize") \
    X(CURSOR, EW_RESIZE, "ew-resize") X(CURSOR, NS_RESIZE, "ns-resize") X(CURSOR, NESW_RESIZE, "nesw-resize") \
    X(CURSOR, NWSE_RESIZE, "nwse-resize") X(CURSOR, COL_RESIZE, "col-resize") X(CURSOR, ROW_RESIZE, "row-resize") \
    X(CURSOR, ALL_SCROLL, "all-scroll") X(CURSOR, ZOOM_IN, "zoom-in") X(CURSOR, ZOOM_OUT, "zoom-out")

#define GAL_KWENUM_(set, name, s) GAL_##set##_##name,
enum { GAL_KWS_DISPLAY(GAL_KWENUM_) GAL_DISPLAY_COUNT_ };
enum { GAL_KWS_POSITION(GAL_KWENUM_) };
enum { GAL_KWS_FLOAT(GAL_KWENUM_) };
enum { GAL_KWS_CLEAR(GAL_KWENUM_) };
enum { GAL_KWS_BOXSIZING(GAL_KWENUM_) };
enum { GAL_KWS_OVERFLOW(GAL_KWENUM_) };
enum { GAL_KWS_VISIBILITY(GAL_KWENUM_) };
enum { GAL_KWS_BORDERSTYLE(GAL_KWENUM_) };
enum { GAL_KWS_FONTSTYLE(GAL_KWENUM_) };
enum { GAL_KWS_TEXTALIGN(GAL_KWENUM_) };
enum { GAL_KWS_TEXTALIGNLAST(GAL_KWENUM_) };
enum { GAL_KWS_TEXTTRANSFORM(GAL_KWENUM_) };
enum { GAL_KWS_WSCOLLAPSE(GAL_KWENUM_) };
enum { GAL_KWS_TEXTWRAP(GAL_KWENUM_) };
enum { GAL_KWS_WORDBREAK(GAL_KWENUM_) };
enum { GAL_KWS_OVERFLOWWRAP(GAL_KWENUM_) };
enum { GAL_KWS_HYPHENS(GAL_KWENUM_) };
enum { GAL_KWS_DIRECTION(GAL_KWENUM_) };
enum { GAL_KWS_UNICODEBIDI(GAL_KWENUM_) };
enum { GAL_KWS_WRITINGMODE(GAL_KWENUM_) };
enum { GAL_KWS_VALIGN(GAL_KWENUM_) };
enum { GAL_KWS_LISTPOS(GAL_KWENUM_) };
enum { GAL_KWS_FLEXDIR(GAL_KWENUM_) };
enum { GAL_KWS_FLEXWRAP(GAL_KWENUM_) };
enum { GAL_KWS_ALIGN(GAL_KWENUM_) };
enum { GAL_KWS_GRIDFLOW(GAL_KWENUM_) };
enum { GAL_KWS_TABLELAYOUT(GAL_KWENUM_) };
enum { GAL_KWS_BORDERCOLLAPSE(GAL_KWENUM_) };
enum { GAL_KWS_CAPTIONSIDE(GAL_KWENUM_) };
enum { GAL_KWS_EMPTYCELLS(GAL_KWENUM_) };
enum { GAL_KWS_OBJECTFIT(GAL_KWENUM_) };
enum { GAL_KWS_TRANSFORMBOX(GAL_KWENUM_) };
enum { GAL_KWS_BLEND(GAL_KWENUM_) };
enum { GAL_KWS_ISOLATION(GAL_KWENUM_) };
enum { GAL_KWS_COLUMNFILL(GAL_KWENUM_) };
enum { GAL_KWS_COLUMNSPAN(GAL_KWENUM_) };
enum { GAL_KWS_BREAK(GAL_KWENUM_) };
enum { GAL_KWS_FILLRULE(GAL_KWENUM_) };
enum { GAL_KWS_LINECAP(GAL_KWENUM_) };
enum { GAL_KWS_LINEJOIN(GAL_KWENUM_) };
enum { GAL_KWS_CONTAINERTYPE(GAL_KWENUM_) };
enum { GAL_KWS_ANIMDIR(GAL_KWENUM_) };
enum { GAL_KWS_ANIMFILL(GAL_KWENUM_) };
enum { GAL_KWS_TEXTOVERFLOW(GAL_KWENUM_) };
enum { GAL_KWS_BOXORIENT(GAL_KWENUM_) };
enum { GAL_KWS_POINTEREVENTS(GAL_KWENUM_) };
enum { GAL_KWS_DECOSTYLE(GAL_KWENUM_) };
enum { GAL_KWS_BGREPEAT(GAL_KWENUM_) };
enum { GAL_KWS_BGBOX(GAL_KWENUM_) };
enum { GAL_KWS_BGATTACH(GAL_KWENUM_) };
enum { GAL_KWS_CURSOR(GAL_KWENUM_) };
// Custom display types registered with gal_ext_display are numbered from
// GAL_DISPLAY_CUSTOM up.
#define GAL_DISPLAY_CUSTOM 64

// Grid track sizes: min and max sizing functions (for a plain size, both
// the same; fit-content(x) is min auto, max fit-content with arg).
typedef struct { gal_len min, max; } gal_track;
// A track list (grid-template-rows/columns, grid-auto-*). Line names
// (and area names below) are the custom identifiers as written, compared
// case-sensitively. A repeat(auto-fill|auto-fit, ...) is stored as
// the tracks [rep, rep+nrep) with autorep set; layout repeats them.
typedef struct {
    gal_track const *t;      int32_t n;
    gal_str   const *names;  // names[k*maxnames ..]: names of line k
    int32_t   const *nnames; // count of names per line (n+1 lines)
    int32_t   maxnames;
    int32_t   rep, nrep;
    int32_t   autorep;       // 0 none, 1 auto-fill, 2 auto-fit
    int32_t   subgrid;
} gal_tracks;
// grid-template-areas, resolved to rectangles (lines are 1-based).
typedef struct { gal_str name; int32_t row0, col0, row1, col1; } gal_area;
// A grid placement (grid-row-start and the like).
enum { GAL_GRIDLINE_AUTO, GAL_GRIDLINE_LINE, GAL_GRIDLINE_SPAN };
typedef struct { int32_t kind, n; gal_str name; } gal_gridline;   // name.len 0: none

// Generated content items ("content" and list markers).
enum {
    GAL_CONTENT_STRING, GAL_CONTENT_COUNTER, GAL_CONTENT_COUNTERS,
    GAL_CONTENT_ATTR, GAL_CONTENT_OPEN_QUOTE, GAL_CONTENT_CLOSE_QUOTE,
    GAL_CONTENT_NO_OPEN_QUOTE, GAL_CONTENT_NO_CLOSE_QUOTE, GAL_CONTENT_URL,
};
typedef struct {
    int32_t kind;
    gal_str s;        // string, attr name, url, counter name
    gal_str sep;      // counters(): the separator
    gal_str style;    // counter()/counters(): the list-style-type name
} gal_content;
// A counter in counter-reset, counter-increment or counter-set.
typedef struct { gal_str name; int32_t value; int32_t reversed; } gal_counter;

// Kinds of "content".
enum { GAL_CONTENT_NORMAL, GAL_CONTENT_NONE, GAL_CONTENT_LIST };

// Text decoration lines (a bit set).
enum { GAL_DECO_UNDERLINE = 1, GAL_DECO_OVERLINE = 2, GAL_DECO_LINE_THROUGH = 4, GAL_DECO_BLINK = 8 };
// A text decoration in effect on an element's text: from the element
// itself or propagated from an ancestor (outermost first). thickness is
// px, or negative for auto (the font's).
typedef struct {
    uint8_t line, style;      // GAL_DECO_ bits, GAL_DECOSTYLE_
    gal_color color;
    float thickness;
    int32_t node;             // the element that set it
} gal_decoration;

// Images: background-image and list-style-image layers. Gradients are
// parsed: stops with resolved colors and positions (a position with
// kind GAL_L_AUTO is unspecified: spread as CSS says).
enum { GAL_IMAGE_NONE, GAL_IMAGE_URL, GAL_IMAGE_LINEAR, GAL_IMAGE_RADIAL, GAL_IMAGE_CONIC };
enum { GAL_RADIAL_CLOSEST_SIDE, GAL_RADIAL_CLOSEST_CORNER, GAL_RADIAL_FARTHEST_SIDE,
       GAL_RADIAL_FARTHEST_CORNER, GAL_RADIAL_EXPLICIT };
typedef struct { gal_color color; gal_len pos; } gal_stop;
typedef struct {
    uint8_t kind;             // GAL_IMAGE_
    uint8_t repeating;        // repeating-*-gradient
    uint8_t circle;           // radial: a circle (else an ellipse)
    uint8_t extent;           // radial: GAL_RADIAL_
    gal_str url;              // GAL_IMAGE_URL: resolved (see gal_doc.url)
    float angle;              // linear: degrees (0 up, 90 right); conic: from angle
    gal_len size[2];          // radial, GAL_RADIAL_EXPLICIT: radii
    gal_len center[2];        // radial and conic: the center (x, y)
    gal_stop const *stops; int32_t nstops;
} gal_image;
// background-size of a layer: cover, contain, or two sizes (auto each).
enum { GAL_BGSIZE_LENGTHS, GAL_BGSIZE_COVER, GAL_BGSIZE_CONTAIN };
typedef struct { uint8_t kind; gal_len w, h; } gal_bgsize;
// A shadow (box-shadow and text-shadow), px.
typedef struct { float x, y, blur, spread; gal_color color; uint8_t inset; } gal_shadow;

// A transform function (CSS Transforms 1 and 2). Translations keep their
// lengths, whose percentages resolve against the reference box at layout
// time; every other function is a 4x4 matrix, column-major as in
// matrix3d() (m[12], m[13], m[14]: the translation). See gal_box_transform.
enum { GAL_TF_TRANSLATE, GAL_TF_MATRIX };
typedef struct {
    uint8_t kind;             // GAL_TF_
    uint8_t pad[3];
    gal_len x, y;             // GAL_TF_TRANSLATE
    float   z;                // GAL_TF_TRANSLATE: px
    float   m[16];            // GAL_TF_MATRIX
} gal_transformfn;

// An SVG paint (fill, stroke): none, a color (currentcolor resolved), or
// a url() to a paint server for the host, with an optional fallback.
// context-fill and context-stroke count as none.
enum { GAL_PAINT_NONE, GAL_PAINT_COLOR, GAL_PAINT_URL };
typedef struct {
    uint8_t kind;             // GAL_PAINT_
    uint8_t fallback;         // GAL_PAINT_URL: GAL_PAINT_NONE or _COLOR (the color)
    uint8_t pad[2];
    gal_color color;
    gal_str url;              // resolved (see gal_doc.url)
} gal_paint;

// contain (CSS Containment 2): bits. strict is size, layout, paint and
// style; content is layout, paint and style.
enum { GAL_CONTAIN_SIZE = 1, GAL_CONTAIN_INLINE_SIZE = 2, GAL_CONTAIN_LAYOUT = 4, GAL_CONTAIN_STYLE = 8,
       GAL_CONTAIN_PAINT = 16 };

// A filter function (Filter Effects 1), for filter and backdrop-filter.
// v: blur, the radius in px; hue-rotate, degrees; the others, the amount
// as a number (100% is 1; grayscale, invert, opacity and sepia at most 1).
// drop-shadow uses shadow (x, y, blur, color; no spread, not inset).
// url() is left to the host.
enum { GAL_FILTER_BLUR, GAL_FILTER_BRIGHTNESS, GAL_FILTER_CONTRAST, GAL_FILTER_GRAYSCALE, GAL_FILTER_HUE_ROTATE,
       GAL_FILTER_INVERT, GAL_FILTER_OPACITY, GAL_FILTER_SATURATE, GAL_FILTER_SEPIA, GAL_FILTER_DROP_SHADOW,
       GAL_FILTER_URL };
typedef struct {
    uint8_t kind;             // GAL_FILTER_
    uint8_t pad[3];
    float   v;
    gal_shadow shadow;        // GAL_FILTER_DROP_SHADOW
    gal_str url;              // GAL_FILTER_URL: resolved (see gal_doc.url)
} gal_filterfn;

// clip-path (CSS Masking 1): a basic shape and/or a geometry box, or a
// url() for the host. Lengths keep their percentages for layout time;
// see gal_box_clip for the shape in page px.
enum { GAL_CLIP_NONE, GAL_CLIP_INSET, GAL_CLIP_CIRCLE, GAL_CLIP_ELLIPSE, GAL_CLIP_POLYGON, GAL_CLIP_BOX,
       GAL_CLIP_URL };
enum { GAL_CLIPBOX_BORDER_BOX, GAL_CLIPBOX_PADDING_BOX, GAL_CLIPBOX_CONTENT_BOX, GAL_CLIPBOX_MARGIN_BOX,
       GAL_CLIPBOX_FILL_BOX, GAL_CLIPBOX_STROKE_BOX, GAL_CLIPBOX_VIEW_BOX };
enum { GAL_SHAPER_LENGTH, GAL_SHAPER_CLOSEST_SIDE, GAL_SHAPER_FARTHEST_SIDE };
typedef struct {
    uint8_t kind;               // GAL_CLIP_
    uint8_t box;                // GAL_CLIPBOX_ (border-box when not given)
    uint8_t evenodd;            // polygon: the evenodd fill rule
    uint8_t rkind[2];           // circle and ellipse radii: GAL_SHAPER_
    uint8_t pad[3];
    gal_len a[4];               // inset: top right bottom left; circle: a[0] the
                                // radius; ellipse: a[0], a[1] the radii
    gal_len radius[4][2];       // inset round: top-left, top-right, bottom-right, bottom-left
    gal_len center[2];          // circle and ellipse (default 50% 50%)
    gal_len const *pts; int32_t npts;   // polygon: x, y pairs
    gal_str url;                // GAL_CLIP_URL
} gal_clippath;

// The computed style of an element. Lengths that are not percentages are
// absolute (CSS px); colors are resolved. Lists point into the document's
// memory and may be shared between elements.
typedef struct gal_cstyle gal_cstyle;
struct gal_cstyle {
    // box
    uint8_t display, position, float_, clear;
    uint8_t box_sizing, overflow_x, overflow_y, visibility;
    uint8_t border_style[4];         // top, right, bottom, left
    float   border_width[4];         // px (0 when the style is none or hidden)
    gal_color border_color[4];
    gal_len width, height, min_width, min_height, max_width, max_height;
    gal_len margin[4];               // top, right, bottom, left
    gal_len padding[4];
    gal_len inset[4];                // top, right, bottom, left
    float   aspect_ratio;            // width/height, 0 none
    uint8_t aspect_auto;             // "auto" given (with or without a ratio)
    int32_t z_index; uint8_t z_auto;
    float   opacity;
    // transforms: none is an empty list, translate[0].kind GAL_L_NONE,
    // rotate[4] == 0 (no rotate) and scale[3] == 0 (no scale)
    gal_transformfn const *transform; int32_t ntransform;
    gal_len transform_origin[2]; float transform_origin_z;   // initial 50% 50% 0
    gal_len translate[2]; float translate_z;
    float   rotate[5];               // axis x, y, z, angle (deg), set (1)
    float   scale[4];                // x, y, z, set (1)
    uint8_t transform_box;           // GAL_TRANSFORMBOX_ (initial view-box: border-box for CSS boxes)
    gal_clippath const *clip_path;   // none: null
    // Filter Effects and Compositing. A filter, a backdrop-filter or a
    // mix-blend-mode other than normal (and isolation: isolate) make a
    // stacking context; layout is otherwise unchanged.
    gal_filterfn const *filter; int32_t nfilter;                    // none: 0
    gal_filterfn const *backdrop_filter; int32_t nbackdrop_filter;  // none: 0
    uint8_t mix_blend_mode;          // GAL_BLEND_
    uint8_t isolation;               // GAL_ISOLATION_
    // Container queries: an element with a container type other than
    // normal is a query container for @container rules and cq* units
    // (gal_layout lays the document out again once its size is known).
    uint8_t container_type;          // GAL_CONTAINER_
    uint8_t contain;                 // GAL_CONTAIN_ bits (container-type adds none here)
    // SVG painting (all inherited). Presentation attributes (fill="red")
    // count as author rules of specificity 0 before the sheets.
    gal_paint fill, stroke;          // initial: black, none
    float   fill_opacity, stroke_opacity, stroke_miterlimit;   // 1, 1, 4
    gal_len stroke_width;            // 1px
    gal_len const *stroke_dasharray; int32_t nstroke_dasharray;   // none: 0
    gal_len stroke_dashoffset;
    uint8_t fill_rule, clip_rule;    // GAL_FILLRULE_
    uint8_t stroke_linecap;          // GAL_LINECAP_
    uint8_t stroke_linejoin;         // GAL_LINEJOIN_
    gal_str const *container_name; int32_t ncontainer_name;   // none: 0
    // CSS animations (lists, cycled to the length of animation_name; a
    // name of length 0 is none). Galley draws no frames: the settled end
    // state of finite animations that fill forwards is in this style.
    gal_str const *animation_name;           int32_t nanimation_name;
    float   const *animation_duration;       int32_t nanimation_duration;     // s
    float   const *animation_delay;          int32_t nanimation_delay;        // s
    float   const *animation_iteration_count; int32_t nanimation_iteration_count; // -1 infinite
    uint8_t const *animation_direction;      int32_t nanimation_direction;    // GAL_ANIMDIR_
    uint8_t const *animation_fill_mode;      int32_t nanimation_fill_mode;    // GAL_ANIMFILL_
    gal_color color, background_color;
    gal_len border_radius[4][2];     // top-left, top-right, bottom-right,
                                     // bottom-left; [0] horizontal, [1] vertical
    uint8_t object_fit, pointer_events, text_overflow, cursor;
    gal_len clip_rect[4];            // clip: rect(top, right, bottom, left), border-box px
    uint8_t clip_auto;               // bit k: side k is auto; 0x10: clip is auto
    gal_len object_position[2];      // initial 50% 50%: where object-fit puts the image
    // line clamping: display was -webkit-box or -webkit-inline-box (laid
    // out as flex, or as a block when clamped), -webkit-box-orient
    // (GAL_BOXORIENT_), and line-clamp / -webkit-line-clamp (0: none)
    uint8_t webkit_box, box_orient;
    int32_t line_clamp;

    // painting (data only: galley draws nothing). Background layers are
    // the lists below, each cycled to the length of background_image.
    gal_image  const *background_image;      int32_t nbackground_image;
    gal_len    const *background_position;   int32_t nbackground_position;  // x, y pairs
    gal_bgsize const *background_size;       int32_t nbackground_size;
    uint8_t    const *background_repeat;     int32_t nbackground_repeat;    // x, y pairs
    uint8_t    const *background_origin;     int32_t nbackground_origin;
    uint8_t    const *background_clip;       int32_t nbackground_clip;
    uint8_t    const *background_attachment; int32_t nbackground_attachment;
    // mask layers (mask-* and -webkit-mask-*), like the background's,
    // cycled to the length of mask_image; no mask when it is one "none"
    gal_image  const *mask_image;            int32_t nmask_image;
    gal_len    const *mask_position;         int32_t nmask_position;        // x, y pairs
    gal_bgsize const *mask_size;             int32_t nmask_size;
    uint8_t    const *mask_repeat;           int32_t nmask_repeat;          // x, y pairs
    uint8_t    const *mask_origin;           int32_t nmask_origin;
    uint8_t    const *mask_clip;             int32_t nmask_clip;
    gal_shadow const *box_shadow; int32_t nbox_shadow;
    gal_shadow const *text_shadow; int32_t ntext_shadow;
    uint8_t outline_style, text_decoration_line, text_decoration_style, pad7;
    float   outline_width, outline_offset;
    gal_color outline_color, text_decoration_color;
    gal_len text_decoration_thickness;       // auto, or a length
    gal_decoration const *decorations; int32_t ndecorations;   // in effect

    // fonts
    gal_str const *font_family; int32_t nfont_family;
    float   font_size;               // px
    int32_t font_weight;             // 1..1000
    uint8_t font_style;
    uint8_t font_size_kw;            // 1: the size comes from a keyword (or
                                     // inherits one), so the generic
                                     // monospace family scales it (13/16)
    uint8_t pad1[2];
    float   font_stretch;            // percent
    int32_t font;                    // the host's font handle (gal_host.font)

    // text
    gal_len line_height;             // GAL_L_NORMAL, a length (px), or
    float   line_height_num;         // a number when line_height_isnum
    uint8_t line_height_isnum;
    uint8_t text_align, text_align_last, text_transform;
    uint8_t ws_collapse, text_wrap, word_break, overflow_wrap;
    uint8_t hyphens, direction, unicode_bidi, writing_mode;
    uint8_t vertical_align; uint8_t pad2[3];
    gal_len vertical_align_len;
    gal_len text_indent;
    float   letter_spacing, word_spacing;   // px (normal: 0)
    float   tab_size;                // in spaces when tab_size_isnum, else px
    uint8_t tab_size_isnum, pad3[3];
    gal_str lang;                    // the content language (from lang=)

    // lists and generated content
    gal_str list_style_type;         // keyword or string ("disc", "\"-\""); "none"
    uint8_t list_style_position, list_style_type_isstr, pad4[2];
    gal_str list_style_image;        // url (resolved: see gal_doc.url), or empty
    int32_t content_kind;            // GAL_CONTENT_
    gal_content const *content; int32_t ncontent;
    gal_counter const *counter_reset;     int32_t ncounter_reset;
    gal_counter const *counter_increment; int32_t ncounter_increment;
    gal_counter const *counter_set;       int32_t ncounter_set;
    gal_str const *quotes; int32_t nquotes;  // pairs; nquotes -1: auto

    // flex
    uint8_t flex_direction, flex_wrap;
    uint8_t justify_content, align_items, align_self, align_content;
    uint8_t justify_items, justify_self;
    float   flex_grow, flex_shrink;
    gal_len flex_basis;
    int32_t order;
    gal_len row_gap, column_gap;     // GAL_L_NORMAL or a length

    // grid
    gal_tracks grid_template_rows, grid_template_columns;
    gal_tracks grid_auto_rows, grid_auto_columns;
    gal_area const *grid_areas; int32_t ngrid_areas;
    int32_t grid_area_rows, grid_area_cols;
    uint8_t grid_auto_flow, pad5[3];
    gal_gridline grid_row_start, grid_row_end, grid_column_start, grid_column_end;

    // tables
    uint8_t table_layout, border_collapse, caption_side, empty_cells;
    float   border_spacing[2];       // horizontal, vertical px

    // multi-column (column-gap above: normal is 1em in a multicol box)
    int32_t column_count;            // 0: auto
    gal_len column_width;            // GAL_L_AUTO or a length (px)
    uint8_t column_fill;             // GAL_COLUMNFILL_
    uint8_t column_span;             // GAL_COLUMNSPAN_
    uint8_t column_rule_style;       // GAL_BORDERSTYLE_
    uint8_t pad8;
    float   column_rule_width;       // px (0 when the style is none)
    gal_color column_rule_color;
    // fragmentation (used in multicol: page and region breaks count as
    // column breaks)
    uint8_t break_before, break_after, break_inside;   // GAL_BREAK_
    uint8_t pad9;
    int32_t orphans, widows;         // inherited, 2

    // custom properties (computed, after var() substitution): names and
    // values as CSS text, sorted by name; shared with the parent when the
    // element sets none.
    struct gal_customs const *customs;

    // flags
    uint8_t is_root;
    uint8_t blockified;              // display was changed by blockification
    uint8_t has_before, has_after;   // ::before / ::after generate boxes
    uint8_t has_marker;              // ::marker styled (list items)
    uint8_t pad6[3];
};

// Pseudo-elements with their own computed styles.
enum { GAL_PSEUDO_NONE, GAL_PSEUDO_BEFORE, GAL_PSEUDO_AFTER, GAL_PSEUDO_MARKER,
       GAL_PSEUDO_PLACEHOLDER, GAL_PSEUDO_COUNT };

// ----------------------------------------------------------------------
// Styling
// ----------------------------------------------------------------------

// Origins of style sheets.
enum { GAL_ORIGIN_UA, GAL_ORIGIN_USER, GAL_ORIGIN_AUTHOR };

// Add a style sheet to a document beyond its own <style> and <link>s:
// a user sheet, or an author sheet the host supplies. url names it (for
// diagnostics and as the base of its @imports). Must be called before
// gal_style. Returns 0 if out of memory.
int32_t gal_add_sheet(gal_doc *, gal_str css, gal_str url, int32_t origin);

// Collect the document's style sheets (<style>, <link rel=stylesheet>
// through the host's fetch, @import, style attributes), run the cascade
// for the media, and compute every element's style into doc->styles
// (indexed by element number, gal_node.elem). Returns 0 on failure (out
// of memory: see gal_failed). May be called again with other media.
int32_t gal_style(gal_doc *, gal_media const *);

// The computed style of an element node (null for other nodes, or before
// gal_style), or of one of its pseudo-elements (null when it has none).
gal_cstyle const *gal_style_of(gal_doc *, int32_t node);
gal_cstyle const *gal_pseudo_style(gal_doc *, int32_t node, int32_t pseudo);

// The value of a custom property on an element, as CSS text (after var()
// substitution); a null string when unset.
gal_str gal_custom_get(gal_doc *, int32_t node, gal_str name);

// Write an element's computed values as CSS text ("display: block;\n"
// and so on), all properties or only those that differ from their
// initial values. Returns the length needed (the text is cut at cap).
ptrdiff_t gal_dump_style(gal_doc *, int32_t node, int32_t all, char *buf, ptrdiff_t cap);

// Parse a color (CSS Color 4 and 5: named, hex, rgb(), hsl(), hwb(),
// lab(), lch(), oklab(), oklch(), color(), device-cmyk(), light-dark()).
// Returns 1 when valid; *out is the color resolved to sRGB (light-dark()
// picks by dark). When serial is not null, the color's serialization (as
// Color 4 specifies, in its own space) is written to serial, cut at cap,
// and its full length stored in *nserial.
int32_t gal_parse_color(gal_ctx *, gal_str css, int32_t dark, gal_color *out,
                        char *serial, ptrdiff_t cap, ptrdiff_t *nserial);

// ----------------------------------------------------------------------
// Extensions
// ----------------------------------------------------------------------

// Extensions are registered on a context before any document uses it
// (registration fails, returning -1, once the context is sealed). Each
// registry is a table in the context; there are no global registries.
// Callbacks may be called from worker threads (see gal_threads).

// A custom pseudo-class, :name or :name(argument). match returns whether
// the element node matches; arg is the argument's source text (empty for
// the plain form). Returns the pseudo-class's index.
typedef int32_t (*gal_pcfn)(void *ctx, gal_doc *, int32_t node, gal_str arg);
int32_t gal_ext_pseudoclass(gal_ctx *, gal_str name, gal_pcfn match, void *ctx);

// User-agent style for new elements, or any UA rules: CSS text added to
// the context's user-agent sheet (after the built-in one). Element names
// it uses become known names.
int32_t gal_ext_uastyle(gal_ctx *, gal_str css);

// A custom unit: 1<name> is px + em * font-size + vw * 1vw + vh * 1vh
// (for example "rpx" as vw = 100/750). Names must not be built-in units.
int32_t gal_ext_unit(gal_ctx *, gal_str name, float px, float em, float vw, float vh);

// A custom at-rule, @name prelude { block } or @name prelude;. fn sees
// the tokens of the prelude [pbeg, pend) and of the block's contents
// [bbeg, bend) (both -1 without a block), once per occurrence in the
// document's sheets, in order, when gal_style runs. Use gal_css_parse on
// the block for its declarations or rules.
typedef void (*gal_atrulefn)(void *ctx, gal_doc *, gal_ctoks const *,
                             int32_t pbeg, int32_t pend, int32_t bbeg, int32_t bend);
int32_t gal_ext_atrule(gal_ctx *, gal_str name, gal_atrulefn fn, void *ctx);

// A registered custom property (as @property does): its value is parsed
// by syntax and computed (lengths to px, colors resolved), invalid values
// fall back to initial, and it inherits only if inherits is set. syntax is
// "*" (any tokens) or one of <length> <number> <percentage>
// <length-percentage> <color> <integer> <angle> <time> <resolution>
// <custom-ident> <string> <url>, optionally followed by + (a space
// separated list) or # (comma separated), and alternatives joined with |.
// Sheets may register more with @property rules.
int32_t gal_ext_property(gal_ctx *, gal_str name, gal_str syntax, int32_t inherits, gal_str initial);

// A custom function: --name(arguments) anywhere a value can use var()
// is replaced by what fn writes (CSS text) into *out (in the arena),
// after var() in the arguments is substituted. Return 0 for an invalid
// use (the declaration is then invalid at computed-value time).
typedef int32_t (*gal_fnfn)(void *ctx, gal_str args, gal_arena *, gal_str *out);
int32_t gal_ext_function(gal_ctx *, gal_str name, gal_fnfn fn, void *ctx);

// A hook on computed values: called for every element (pseudo 0) and
// generated pseudo-element after its style is computed, before its
// children; it may read and change the style. Called from worker threads
// when workers are given (styles of different elements, never the same).
typedef void (*gal_computedfn)(void *ctx, gal_doc *, int32_t node, int32_t pseudo, gal_cstyle *);
int32_t gal_ext_computed(gal_ctx *, gal_computedfn fn, void *ctx);
