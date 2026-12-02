
// ----------------------------------------------------------------------
// Layout
// ----------------------------------------------------------------------

// Layout builds a box tree from the styled document and lays it out for
// the media's viewport (the initial containing block). Boxes, line boxes,
// inline fragments and text runs are flat arrays in the document,
// numbered in tree order; every rectangle is in CSS px from the top left
// of the initial containing block (the page, at scroll 0).

// Box kinds.
enum {
    GAL_BOX_BLOCK,       // a block container (block, flow-root, list-item,
                         // inline-block, table-cell, caption ...)
    GAL_BOX_INLINE,      // an inline box (its fragments are in doc->frags)
    GAL_BOX_TEXT,        // a text node's text (its pieces are in doc->runs)
    GAL_BOX_FLEX,        // a flex container
    GAL_BOX_GRID,        // a grid container
    GAL_BOX_TABLE,       // table parts: the table grid box, rows, cells ...
    GAL_BOX_REPLACED,    // an image or other replaced element
    GAL_BOX_BR,          // a <br>
    GAL_BOX_MARKER,      // a list item's marker (its text is in runs)
    GAL_BOX_CUSTOM,      // a custom display type (gal_ext_display)
};

// Box flags.
enum {
    GAL_BF_ANON     = 1<<0,   // anonymous: generated, not an element's
    GAL_BF_INLINE   = 1<<1,   // inline-level (else block-level)
    GAL_BF_FLOAT    = 1<<2,
    GAL_BF_ABS      = 1<<3,   // absolutely or fixed positioned
    GAL_BF_BFC      = 1<<4,   // establishes a block formatting context
    GAL_BF_SCROLL   = 1<<5,   // overflow is not visible: a scroll container
};

typedef struct gal_box gal_box;
struct gal_box {
    int32_t node;          // the element (or text, or for anonymous boxes the
                           // parent element) node
    int32_t parent;        // box tree links (box numbers, -1 none)
    int32_t first, last, next, prev;
    uint8_t kind;          // GAL_BOX_
    uint8_t pseudo;        // GAL_PSEUDO_ for generated content
    uint16_t flags;        // GAL_BF_
    gal_cstyle const *style;
    float x, y, w, h;      // the border box (for a box in fragments,
                           // their union, as getBoundingClientRect)
    float margin[4];       // used margins, top right bottom left
    float border[4];
    float padding[4];
    float ox, oy, ow, oh;  // scrollable overflow: the union of the box's
                           // padding box and its descendants' (data only)
    float baseline;        // first baseline, from the top of the border
                           // box (-1: none)
    int32_t line, nlines;  // its line boxes (block containers), in doc->lines
    int32_t frag, nfrags;  // fragments, in doc->frags: an inline box's
                           // pieces on its lines; a block split across
                           // columns (multicol), its piece in each column
                           // (else 0: the box is one piece)
    int32_t run, nruns;    // text, br and markers: runs, in doc->runs
};

// A line box of a block container.
typedef struct gal_line {
    int32_t box;           // the block container
    float x, y, w, h;      // the line box
    float baseline;        // from the top of the page
} gal_line;

// One piece of an inline box on one line, or of a block box in one
// column. A block's pieces are its border box cut at the column breaks:
// paint its top border and padding on the first only, the bottom ones on
// the last only (box-decoration-break: slice).
typedef struct gal_frag {
    int32_t box, line;     // line: -1 for a block's piece
    float x, y, w, h;      // its border box on that line (or in that column)
} gal_frag;

// A run of text on one line: part of one text node (or generated text).
typedef struct gal_run {
    int32_t box, line;     // the text box (or marker), and its line
    int32_t node;          // the text node, or -1 for generated text
    int32_t off, len;      // the source bytes it covers in the node's text
    gal_str text;          // the text as rendered: white space processed,
                           // transformed (text-transform); in the document's
                           // memory
    float x, y, w, h;      // its box: the font's ascent plus descent tall,
                           // on the baseline
    float baseline;        // from the top of the page
    int32_t font;          // the host's font handle
    float size;            // font size, px
    int32_t hyphen;        // ends where a hyphen should be drawn
    int32_t ellipsis;      // an ellipsis (U+2026, the run's font) is drawn
                           // at x + w: the last line a line-clamp keeps
                           // (the run's text was cut to make room for it)
} gal_run;

// A column rule (column-rule) of a multi-column container: the rectangle
// between two columns that have content, column-rule-width wide and the
// column set's height tall. Paint it with the box's column_rule_style and
// column_rule_color (as one side of a border).
typedef struct gal_colrule {
    int32_t box;           // the multicol container
    float x, y, w, h;
} gal_colrule;

// Lay out the styled document (gal_style first) for the media. Returns 0
// on failure (out of memory: see gal_failed).
int32_t gal_layout(gal_doc *, gal_media const *);

// The first box generated by a node (-1 when it has none).
int32_t gal_box_of(gal_doc *, int32_t node);

// A box's transform (transform, translate, rotate, scale with
// transform-origin and transform-box), as the 2D affine matrix
// {a, b, c, d, e, f} that maps page coordinates of the untransformed box
// to where it is drawn: x' = a x + c y + e, y' = b x + d y + f. Nested
// transforms compose: apply the box's, then its ancestors'. 3D functions
// are flattened (z dropped, as Chromium does when flattening). Returns 0
// when the box has no transform (out is the identity), 1 when it has one,
// 2 when it has one that is the identity (it still makes a stacking
// context and a containing block for absolute and fixed descendants).
// Inline boxes and text are not transformable: 0.
int32_t gal_box_transform(gal_doc const *, int32_t box, float out[6]);

// The image an element shows, chosen as HTML's "select an image source"
// does: for <img>, the first <source> of a <picture> parent whose media
// and type (png, jpeg, gif, webp, avif, svg+xml, bmp, ico) fit, then its
// own srcset (x and w descriptors, w through sizes, src as 1x), then
// src; the smallest density at least media->dpr, else the largest. For
// <video> its poster; other replaced elements their src (object: data).
// url is as written; density divides the image's natural size (layout
// does this before host.image's size is used). Returns 0 when none.
int32_t gal_image_source(gal_doc *, int32_t node, gal_media const *, gal_str *url, float *density);

// A box's clip-path as a shape in page px. Returns 0 when it has none (or
// only a url(), which is the host's: see style->clip_path->url), else
// the GAL_CLIP_ kind: GAL_CLIP_INSET and GAL_CLIP_BOX give a rectangle
// with corner radii, GAL_CLIP_CIRCLE and GAL_CLIP_ELLIPSE a center and
// radii, GAL_CLIP_POLYGON points (x, y pairs: up to cap of them written
// to pts; npts is the full count). In the box's untransformed space:
// apply gal_box_transform as for the box itself.
typedef struct {
    float x, y, w, h;          // rectangles
    float radii[4][2];         // top-left, top-right, bottom-right, bottom-left: x, y
    float cx, cy, rx, ry;      // circles (rx == ry) and ellipses
    int32_t npts;              // polygons
    uint8_t evenodd;
    uint8_t pad[3];
} gal_clipshape;
int32_t gal_box_clip(gal_doc const *, int32_t box, gal_clipshape *out, float *pts, int32_t cap);

// The node at a point (page coordinates): the deepest element (or text)
// whose box contains it, in painting order (transforms applied); 0 when
// none.
int32_t gal_hit(gal_doc *, float x, float y);

// The box tree as text, one box per line, indented by depth. Returns the
// length needed (the text is cut at cap).
ptrdiff_t gal_dump_layout(gal_doc *, char *buf, ptrdiff_t cap);

// Custom display types. "display: <name>" (an identifier registered with
// gal_ext_display; names like --masonry keep clear of future CSS) lays a
// box's children out with the registered function. The box is block-level
// and establishes a formatting context. Box numbers here are the layout's
// own: use them only inside the callback, through the gal_lctx_ functions.
typedef struct gal_lctx gal_lctx;

// The callback: lay out the children of box within the available inline
// size availw (availh: the definite block size, or negative when it is
// not known) and store the content box size in *w and *h.
typedef void (*gal_layoutfn)(void *ctx, gal_lctx *, int32_t box,
                             float availw, float availh, float *w, float *h);
int32_t gal_ext_display(gal_ctx *, gal_str name, gal_layoutfn fn, void *ctx);

// Walk a box's children (-1 after the last), and read a box's style.
int32_t gal_lctx_first(gal_lctx *, int32_t box);
int32_t gal_lctx_next(gal_lctx *, int32_t child);
gal_cstyle const *gal_lctx_style(gal_lctx *, int32_t box);
// Lay out a child for an available inline size (and a definite block
// size, or negative), returning its margin box size in *w and *h; then
// place it at (x, y), its margin box relative to the container's content
// box.
void gal_lctx_layout(gal_lctx *, int32_t child, float availw, float availh, float *w, float *h);
void gal_lctx_place(gal_lctx *, int32_t child, float x, float y);
