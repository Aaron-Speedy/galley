// Unlicense (public domain): see LICENSE in the repository root
//
// gb.h: the Galley browser's modules and the types they share.
//
//   font.c   fonts: fontconfig matching, FreeType and HarfBuzz shaping,
//            the measure/metrics/font host callbacks, a glyph raster cache
//   net.c    URLs, fetching (http, https, file, data, about), charsets
//   image.c  image decoding (stb_image, libwebp) and an image cache
//   page.c   a page: its resources, and Galley's parse, style and layout
//   paint.c  the rasterizer and the page painter
//   ui.c     the browser: chrome, navigation, palette, find, debug views
//   main.c   the SDL window, headless shots, scripted runs
//
// Everything is plain C99 and procedural. Pixels are 0xAARRGGBB words.
#ifndef GB_H
#define GB_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <pthread.h>
#define GALLEY_HOSTED
#include "../galley.h"

#define GB_NAME    "Galley Browser"
#define GB_VERSION GALLEY_VERSION
#define GB_UA      "Mozilla/5.0 (X11; Linux x86_64) GalleyBrowser/" GALLEY_VERSION " Galley/" GALLEY_VERSION

// ---------------------------------------------------------------- utility

// A growable byte buffer (malloc). Always keeps a 0 after the data.
typedef struct { char *data; ptrdiff_t len, cap; } gb_buf;
void  buf_put(gb_buf *, void const *, ptrdiff_t);
void  buf_puts(gb_buf *, char const *);
void  buf_printf(gb_buf *, char const *fmt, ...);
void  buf_html(gb_buf *, char const *, ptrdiff_t);   // escaped for HTML text
void  buf_free(gb_buf *);
char *gb_strdup(char const *);
char *gb_strndup(char const *, ptrdiff_t);
double gb_now(void);                                // seconds, monotonic
uint64_t gb_hash(void const *, ptrdiff_t, uint64_t seed);
void *gb_xalloc(ptrdiff_t);                          // calloc or abort

// ---------------------------------------------------------------- fonts

void    font_init(void);
// gal_host callbacks (ctx is unused; the font system is global and
// guarded by one lock, so they may be called from any thread).
int32_t font_match(void *ctx, gal_fontreq const *);
// Web fonts: register an @font-face with its font file's absolute URL
// (the same declaration returns the same id); then match with a page's
// declared faces, fetching a family's files when first named (canfetch).
// webhash identifies the page's set of faces.
int32_t font_web_add(gal_fontface const *, char const *url);
int32_t font_match_web(gal_fontreq const *, int32_t const *web, int nweb, uint64_t webhash, int canfetch);
void    font_metrics(void *ctx, int32_t font, float size, gal_metrics *);
// ctx points to the device scale (a float), part of the cache key.
void    font_measure(void *ctx, int32_t font, float size, gal_str const *runs, int32_t n, float *w);

// A shaped glyph: face, glyph id, pen position in CSS px from the start of
// the text, and the byte offset of its cluster.
typedef struct { int32_t face; uint32_t gid; float x, y; int32_t cluster; } gb_glyph;
// Shape text in a font (a Galley font handle) at a size, for a device
// scale. Writes up to cap glyphs; returns the number of glyphs and the
// advance in *width (CSS px).
int32_t font_shape(int32_t font, float size, float scale, char const *s, ptrdiff_t n,
                   gb_glyph *out, int32_t cap, float *width);
// The advance of text, as font_shape gives it.
float   font_width(int32_t font, float size, float scale, char const *s, ptrdiff_t n);

// A glyph image: gray coverage (color 0) or premultiplied BGRA (color 1).
typedef struct {
    int16_t left, top;     // bitmap origin from the pen, device px (top: up)
    uint16_t w, h;
    uint8_t color;
    uint8_t *px;
} gb_glyphimg;
// The image of a glyph at a device pixel size, with the pen at a
// subpixel offset subx in [0, 1). Valid until the next font_glyph call
// that clears the cache; callers hold the font lock (font_lock).
gb_glyphimg const *font_glyph(int32_t face, uint32_t gid, float pxsize, float subx);
void    font_lock(void);
void    font_unlock(void);
// The name of a face (for the debug panel), and of a font handle.
char const *font_facename(int32_t face);
int32_t font_primary(int32_t font);

// ---------------------------------------------------------------- network

// Resolve a reference against a base URL (RFC 3986). Returns malloc'd.
char   *url_resolve(char const *base, char const *ref);
// The scheme of a URL, lowercased, into out (empty if none).
void    url_scheme(char const *url, char *out, int cap);
// Turn what the user typed into a URL (adds https:// or file://).
char   *url_from_input(char const *typed);
// Strip the fragment: returns its start (the '#') or the end of the string.
char const *url_fragment(char const *url);

typedef struct {
    gb_buf body;
    char  *url;        // the final URL, after redirects (malloc)
    char  *ctype;      // content type, lowercased, without parameters
    char  *charset;    // from the content type, or null
    int    status;     // HTTP status, or 200 for local files; 0 on failure
    char   err[160];
} gb_fetch;
void net_init(void);
// Fetch one resource, synchronously. Returns 1 on success (2xx and a body).
int  net_get(char const *url, gb_fetch *out, ptrdiff_t maxbytes);
// Fetch many at once (up to 8 connections). out[i] for urls[i].
void net_get_many(char const *const *urls, int n, gb_fetch *out, ptrdiff_t maxbytes);
void net_free(gb_fetch *);
// Convert a body to UTF-8 given its charset (windows-1252, iso-8859-1,
// utf-16; others are left alone). Sniffs <meta charset> when charset is
// null and the data is HTML.
void net_to_utf8(gb_buf *, char const *charset, int html);

// ---------------------------------------------------------------- images

typedef struct {
    int w, h;              // intrinsic size, CSS px
    uint32_t *px;          // w*h premultiplied ARGB, or null (svg, failed)
    int ok;                // a size is known
    void *svg;             // a parsed SVG (nanosvg), drawn at any size
    uint32_t *rpx; int rw, rh;   // the SVG's last rasterization
    int stretch;           // an SVG without a viewBox: scaled to the box on each axis
    float xs;              // the x scale applied to its paths so far (stretching)
} gb_image;
// Decode bytes into an image. Returns 1 when a size is known.
int  image_decode(void const *data, ptrdiff_t len, char const *ctype, gb_image *out);
void image_free(gb_image *);
// An SVG image rasterized at w by h device px (cached until the size
// changes); null when it is not an SVG.
uint32_t const *image_raster(gb_image *, int w, int h);

// ---------------------------------------------------------------- pages

typedef struct { char *url; gb_image img; } gb_imgent;
typedef struct { char *url; gb_buf data; int ok; } gb_sheetent;

typedef struct {
    double fetch, parse, style, layout, paint;   // ms
} gb_times;

typedef struct gb_page gb_page;
struct gb_page {
    char   *url;           // the document's URL (final, after redirects)
    char   *base;          // base URL for references (<base href>)
    char   *title;
    gb_buf  src;           // the document, UTF-8
    char   *srctext;       // view-source: the text shown (else null)
    int     status;
    char    err[200];

    // Resources, fetched once and kept across rebuilds. Guarded by lock.
    pthread_mutex_t lock;
    gb_sheetent *sheets; int nsheets, capsheets;
    gb_imgent   *imgs;   int nimgs, capimgs;
    int     offline;       // rebuilds never touch the network
    int32_t *web; int nweb, capweb;   // the @font-face rules that apply (font.c ids)
    uint64_t webhash;

    // The built document, for one viewport.
    gal_arena arena;
    gal_ctx  *cx;
    gal_doc  *doc;
    gal_media media;
    float     scale;       // device px per CSS px (zoom times dpr)
    float     docw, doch;  // scrollable size, CSS px
    gal_color canvas;      // the canvas background
    int32_t   canvasbox;   // the box whose background went to the canvas
    float   (*clip)[4];    // per box: x0 y0 x1 y1 clip in page px
    uint8_t  *fixed;       // per box: inside position: fixed
    float   (*bscroll)[2]; // per scroll container: its scroll position, CSS px
    float   (*boff)[2];    // per box: the offset its scrolled ancestors give it
    int       scrolled;    // some container is scrolled (hit testing is ours)
    gb_times  t;
    int       ndiags;
};

// Load a URL: fetch the document and its style sheets and images, then
// build it for a viewport of w by h CSS px at a device scale. Never
// returns null; failures become an error page.
gb_page *page_load(char const *url, float w, float h, float scale, int dark);
// A page from HTML text (help pages, view-source, errors).
gb_page *page_from_html(char const *url, char const *html, float w, float h, float scale, int dark);
// Lay the page out again for another viewport or scale.
void     page_build(gb_page *, float w, float h, float scale, int dark);
void     page_free(gb_page *);
// The image for a URL as written in the document, or null.
gb_image *page_image(gb_page *, char const *url);
// An inline <svg> element rasterizable by nanosvg (serialized once, its
// size set to w by h CSS px), or null.
gb_image *page_inline_svg(gb_page *, int32_t node, float w, float h);
// The element node of a link (<a href>, <area href>) at or above a node,
// or 0, and its absolute URL (malloc) in *href.
int32_t  page_link(gb_page *, int32_t node, char **href);
// The node with an id or a name (for #fragments), or 0.
int32_t  page_anchor(gb_page *, char const *frag);
// Scroll containers inside the page: the one at or above node that can
// scroll by (dx, dy) (or -1), its scroll range, and recomputing offsets
// and clips after p->bscroll changed.
int32_t  page_scroller(gb_page *, int32_t node, float dx, float dy);
void     page_scroll_range(gb_page *, int32_t box, float *mx, float *my);
void     page_rescroll(gb_page *);
// The node at a point in viewport coordinates, given the scroll.
int32_t  page_hit(gb_page *, float vx, float vy, float sx, float sy);

// ---------------------------------------------------------------- painting

typedef struct {
    uint32_t *px;
    int w, h, stride;          // stride in pixels
    int cx0, cy0, cx1, cy1;    // clip, device px
} gb_canvas;

void pt_clip(gb_canvas *, int x0, int y0, int x1, int y1);   // intersect
void pt_noclip(gb_canvas *);
void pt_fill(gb_canvas *, uint32_t argb);
void pt_rect(gb_canvas *, float x0, float y0, float x1, float y1, uint32_t argb);
// A rounded rectangle; r[corner][axis], corners tl tr br bl.
void pt_rrect(gb_canvas *, float x0, float y0, float x1, float y1, float const r[4][2], uint32_t argb);
// A border ring: widths top right bottom left, radii, colors and
// GAL_BORDERSTYLE_ styles per side.
void pt_border(gb_canvas *, float x0, float y0, float x1, float y1, float const bw[4],
               float const r[4][2], uint32_t const col[4], uint8_t const sty[4]);
void pt_poly(gb_canvas *, float const *xy, int n, uint32_t argb);
void pt_frame(gb_canvas *, float x0, float y0, float x1, float y1, float t, uint32_t argb);
void pt_image(gb_canvas *, gb_image const *, float x0, float y0, float x1, float y1, float alpha);
// Text in a Galley font handle, pen at (x, baseline) in device px.
// extra[i], when given, is added after glyph cluster... (see paint.c).
float pt_text(gb_canvas *, int32_t font, float size, float scale, float x, float y,
              char const *s, ptrdiff_t n, uint32_t argb);
uint32_t pt_color(gal_color, float opacity);

typedef struct {
    float sx, sy;             // scroll, CSS px
    int   ox, oy, w, h;       // the viewport's rectangle on the canvas, device px
    int32_t hover;            // debug overlay: the element under the pointer
    int   outlines;           // debug: outline every box
    int   scrollbars;         // show where scroll containers are scrolled to
    // find highlights: runs and byte ranges
    int32_t const *hl_run; int32_t const *hl_off, *hl_len; int nhl; int hl_cur;
} gb_view;
void page_paint(gb_page *, gb_canvas *, gb_view const *);

// Write a canvas as PNG.
int  pt_png(gb_canvas const *, char const *path);

// ---------------------------------------------------------------- the browser

// Keys the browser understands (main.c maps SDL's to these). Printable
// keys with Ctrl or Alt arrive as their lowercase ASCII.
enum {
    K_NONE, K_ESC = 0x100, K_ENTER, K_BACKSPACE, K_DELETE, K_TAB, K_LEFT, K_RIGHT, K_UP, K_DOWN,
    K_PGUP, K_PGDN, K_HOME, K_END, K_SPACE, K_F1, K_F3, K_F5, K_F12, K_BACK, K_FORWARD,
};
enum { M_CTRL = 1, M_SHIFT = 2, M_ALT = 4 };
enum { CUR_ARROW, CUR_HAND, CUR_TEXT, CUR_WAIT };

typedef struct gb_app gb_app;
gb_app *app_new(int w, int h, float dpr);
void    app_free(gb_app *);
void    app_open(gb_app *, char const *url);       // navigate (a new history entry)
void    app_resize(gb_app *, int w, int h, float dpr);
void    app_key(gb_app *, int key, int mods);
void    app_text(gb_app *, char const *utf8);
void    app_mouse(gb_app *, float x, float y);    // device px
void    app_click(gb_app *, float x, float y, int button);
void    app_wheel(gb_app *, float dx, float dy, int mods);
int     app_tick(gb_app *);       // poll loading; 1 when a repaint is due
int     app_busy(gb_app *);       // a page is loading
gb_canvas *app_paint(gb_app *);   // paint everything; the canvas stays valid
char const *app_title(gb_app *);
int     app_cursor(gb_app *);
int     app_quit(gb_app *);
gb_page *app_page(gb_app *);
void    app_set_clipboard(gb_app *, void (*set)(char const *), char *(*get)(void));
void    app_command(gb_app *, char const *name);   // run a palette command by name
// The help page (keyboard and palette reference) as HTML.
char const *ui_about(char const *name);

#endif
