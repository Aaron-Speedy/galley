// galley.h: HTML and CSS without a browser: parse, style, compute, lay out
//
// Galley parses HTML (the WHATWG tokenizer and tree construction, with all
// of its error recovery) into a document tree, parses CSS (Syntax Level 3)
// from <style> elements, style attributes and linked sheets, matches
// selectors (Level 4), runs the cascade, and computes every property's
// value for every element. It then lays the document out: block and inline
// formatting, floats, positioning, flexbox and grid, producing a box tree
// of fragments with resolved positions and sizes, line boxes and text runs.
// It draws nothing. Everything it knows of the world (text measurement,
// fonts, images, line breaking, linked resources, the viewport) comes from
// the host, through gal_host, with deterministic defaults.
//
// There is no scripting: no JavaScript, no DOM APIs, no document.write.
//
// A galley is the tray where type is set into columns and proofed before
// printing: it composes and measures, and never prints.
//
// This is a single-file library. In exactly one translation unit:
//
//     #define GALLEY_IMPLEMENTATION
//     #include "galley.h"
//
// The core performs no I/O and allocates only from arenas the caller
// provides. GALLEY_HOSTED adds a malloc-backed arena, file loading, and
// workers on pthreads. See "Requirements" below for exactly what the core
// needs from the C implementation.
//
// Example: lay out a page and print every element's border box.
//
//     gal_arena  a   = gal_newarena(1 << 20);          // GALLEY_HOSTED
//     gal_ctx   *cx  = gal_new(&a, 0);                 // default host
//     gal_doc   *d   = gal_parse(cx, &a, GAL_S("<p>Hello <b>world</b>"));
//     gal_media  m   = gal_screen(800, 600);
//     gal_style(d, &m);                                 // cascade, values
//     gal_layout(d, &m);                                // boxes
//     for (int32_t i = 0; i < d->nboxes; i++) {
//         gal_box *b = &d->boxes[i];
//         ... b->x, b->y, b->w, b->h is the border box of node b->node
//     }
//
// Errors never crash or abort. Hostile input is bounded by the limits in
// "Limits" below: nesting is cut off at a fixed depth, counts and sizes are
// capped, nothing recurses on the C stack in proportion to the input, and
// no algorithm is quadratic in the input. Running out of memory unwinds to
// the public entry point, which returns failure (see gal_failed).
//
// Requirements. The core includes only <stddef.h> and <stdint.h>. It calls
// no library function. Compilers may still emit calls to memcpy, memset
// and memmove for struct copies and loops, as freestanding C allows, so
// those symbols must exist (any libc or compiler runtime has them).
// Unwinding on out-of-memory uses __builtin_setjmp and __builtin_longjmp
// under GCC and Clang (no libc involved); elsewhere the host must supply
// execute and raise in gal_host (setjmp and longjmp, or C++ exceptions).
// Math (cube roots, powers, trigonometry for color spaces; number parsing
// and printing) is done by the library's own routines, the same on every
// platform, so results do not depend on the libm.
//
// Threads. Galley has no global state: separate documents may be parsed,
// styled and laid out on separate threads with no locking. Within one
// document, gal_threads gives galley host workers to use, as anvil does
// (the hosted layer's gal_hostthreads sets this up on pthreads). The
// parallel work is chosen where the dependencies make it free of locks:
//
//   - stylesheets parse in parallel, one job per sheet;
//   - style is resolved level by level down the tree: every element of a
//     level depends only on its parent (already done) and on the immutable
//     DOM and rules, so a level is split into chunks of elements, one job
//     each, writing results into slots fixed by element index (this is the
//     data dependency Firefox's Stylo exploits, without its work stealing:
//     a barrier per level is cheap next to selector matching, and keeps
//     scheduling trivially deterministic);
//   - text is measured in one batched pass before layout: every text node
//     is segmented into words and measured, chunked across workers, so
//     the host's measurer is called in large batches and layout itself is
//     arithmetic on stored widths;
//   - intrinsic sizes (min- and max-content) are computed bottom-up, level
//     by level from the deepest, in parallel.
//
// Each worker allocates from its own arena (grown with the document
// arena's grow function, so that must be thread-safe when workers are
// used; malloc is) and nothing is shared that is written. Every result is
// placed by index, never by order of completion, so the output is
// byte-identical whatever the number of threads; the test suite checks
// this under ThreadSanitizer.
//
// This is free and unencumbered software released into the public domain.
#ifndef GALLEY_H
#define GALLEY_H

#define GALLEY_VERSION "0.1.0"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ----------------------------------------------------------------------
// Strings and arenas
// ----------------------------------------------------------------------

// A byte string, not necessarily 0-terminated. Text is UTF-8 throughout.
typedef struct { char const *data; ptrdiff_t len; } gal_str;
#define GAL_S(s) (gal_str){(char const *)(s), (ptrdiff_t)sizeof(s)-1}

// Everything is allocated from an arena: [beg, end) is the free space.
// A plain arena is one fixed block; when it runs out, the operation that
// needed memory fails cleanly. Set grow to let it expand: grow(ctx, &size)
// returns a new block of at least size bytes and stores the block's real
// size back, or returns null. Blocks are chained, never moved, so pointers
// stay valid. drop(ctx, block, size) gives a block back; it is called by
// gal_reset and gal_freechain. With workers (gal_threads), grow and drop
// are called from several threads at once.
typedef struct gal_arena gal_arena;
struct gal_arena {
    char  *beg;
    char  *end;
    void *(*grow)(void *ctx, ptrdiff_t *size);
    void  (*drop)(void *ctx, void *block, ptrdiff_t size);
    void  *ctx;
    void  *chain;   // grown blocks, newest first (managed by the library)
};

// A saved arena position. gal_reset frees everything allocated since
// gal_save, including whole blocks grown since then.
typedef struct { char *beg, *end; void *chain; } gal_mark;
gal_mark gal_save(gal_arena *);
void     gal_reset(gal_arena *, gal_mark);
// Give every grown block back through drop. The arena is empty after.
void     gal_freechain(gal_arena *);
// Raw allocation, zeroed; null when out of memory.
void    *gal_alloc(gal_arena *, ptrdiff_t size, ptrdiff_t align);

// ----------------------------------------------------------------------
// The host
// ----------------------------------------------------------------------

// Diagnostics: parse errors, invalid declarations, failed loads. They are
// reported, never fatal. code is a GAL_D_ value; where is a byte offset in
// the source named by src (the document, or a stylesheet's URL), or -1.
enum {
#define GAL_DIAGS(X) \
    X(OOM,        "out of memory") \
    X(LIMIT,      "a limit was reached (see Limits)") \
    X(HTML,       "HTML parse error") \
    X(CSS,        "CSS parse error") \
    X(DECL,       "invalid declaration, ignored") \
    X(SELECTOR,   "invalid selector, rule ignored") \
    X(LOAD,       "a linked resource could not be loaded") \
    X(CYCLE,      "custom property cycle") \
    X(EXT,        "extension reported an error")
#define X(n, s) GAL_D_##n,
    GAL_DIAGS(X)
#undef X
    GAL_D_COUNT
};
typedef struct {
    int32_t   code;
    gal_str   msg;     // detail, e.g. the spec's parse error name
    gal_str   src;     // URL of the sheet, or empty for the document
    ptrdiff_t where;   // byte offset into src, -1 if not known
} gal_diag;

// A font request: what font matching sees of an element's computed style.
// families lists font-family in order, generics included ("serif",
// "sans-serif", "monospace", "cursive", "fantasy", "system-ui").
typedef struct {
    gal_str const *families;
    int32_t        nfamilies;
    int32_t        weight;    // 1..1000
    int32_t        style;     // 0 normal, 1 italic, 2 oblique
    float          stretch;   // percent, 100 normal
} gal_fontreq;

// Vertical metrics of a font at a size, in CSS pixels.
typedef struct {
    float ascent, descent;   // both positive
    float linegap;           // added to ascent+descent for line-height: normal
    float xheight;           // ex unit
    float capheight;         // cap unit
    float zero;              // advance of "0" (ch unit)
    float ideo;              // advance of U+6C34 (ic unit)
    float underline;         // not used in layout; for the host's renderer
} gal_metrics;

// Break opportunities for line breaking, one class per byte of text (the
// class of a byte that does not start a code point is ignored).
enum {
    GAL_BRK_NONE,      // no break before this byte
    GAL_BRK_ALLOW,     // a break is allowed before this byte
    GAL_BRK_HYPHEN,    // a break before this byte needs a hyphen drawn
    GAL_BRK_MUST,      // a forced break (newline under preserved white-space)
};

typedef struct gal_host gal_host;
struct gal_host {
    void *ctx;   // passed to every callback

    // Unwinding. execute calls fn(arg) and returns 1 when it returns, or
    // 0 when raise(env) was called during it; raise never returns. env
    // is GAL_ENV_WORDS words that execute may use as it likes (a jmp_buf
    // pointer, say). Null: __builtin_setjmp and __builtin_longjmp, which
    // only GCC and Clang have.
    int32_t (*execute)(void **env, void (*fn)(void *arg), void *arg);
    void    (*raise)(void **env);

    // Every diagnostic, as it happens. Null: dropped. Called only from the
    // thread that called the entry point.
    void    (*diag)(void *ctx, gal_diag const *);

    // Font matching: a handle for the best font for the request (any
    // value the host likes; galley only passes it back). Null: 0.
    int32_t (*font)(void *ctx, gal_fontreq const *);
    // Metrics of a font at a size. Null: the Ahem font's (ascent 0.8em,
    // descent 0.2em, x-height 0.8em, every advance 1em).
    void    (*metrics)(void *ctx, int32_t font, float size, gal_metrics *);
    // Advance widths of n runs of text in a font at a size, in CSS
    // pixels, into widths[0..n). Runs never contain line breaks; their
    // spaces are already collapsed. Galley calls this in batches, from
    // worker threads when workers are given. Null: every code point
    // advances 1em (the Ahem font).
    void    (*measure)(void *ctx, int32_t font, float size,
                       gal_str const *runs, int32_t n, float *widths);
    // Break opportunities in text, a class per byte into out (see
    // GAL_BRK_). lang is the content language, or empty. Null: breaks
    // after spaces and tabs, after hyphens between letters, and between
    // ideographs (a subset of UAX #14).
    void    (*breaks)(void *ctx, gal_str text, gal_str lang, uint8_t *out);
    // The intrinsic size of an image or other replaced element, in CSS
    // pixels; return 0 when it has none (it is then sized as an empty
    // replaced element). tag is the element's local name. Null: no size.
    int32_t (*image)(void *ctx, gal_str tag, gal_str url, float *w, float *h);
    // Load a linked resource (a stylesheet) into the arena. base is the
    // document's or importing sheet's URL, url as written; resolving it is
    // the host's business. Return 0 when it cannot be loaded. Null: none.
    int32_t (*fetch)(void *ctx, gal_str base, gal_str url, gal_arena *,
                     gal_str *out);
};
#define GAL_ENV_WORDS 32

// ----------------------------------------------------------------------
// Limits
// ----------------------------------------------------------------------

// Every limit that bounds work on untrusted input. Input past a limit is
// handled as documented below, and reported as a GAL_D_LIMIT diagnostic.
//
// Deepest element nesting in the tree. The HTML parser inserts elements
// deeper than this as siblings of the deepest open element (the tree stays
// at most this deep); style and layout walk the tree with explicit stacks
// sized by it.
#ifndef GAL_MAX_DEPTH
#define GAL_MAX_DEPTH 512
#endif
// Most nodes in one document. Tokens past it are dropped.
#ifndef GAL_MAX_NODES
#define GAL_MAX_NODES (1 << 24)
#endif
// Most attributes on one element; later ones are dropped.
#ifndef GAL_MAX_ATTRS
#define GAL_MAX_ATTRS 256
#endif
// Deepest nesting of CSS blocks and functions. Deeper input is skipped
// to its end as one opaque value (CSS's own error recovery).
#ifndef GAL_MAX_CSS_DEPTH
#define GAL_MAX_CSS_DEPTH 64
#endif
// Most stylesheets loaded through @import and <link> per document, and
// deepest @import chain. Sheets past them are not loaded.
#ifndef GAL_MAX_SHEETS
#define GAL_MAX_SHEETS 256
#endif
#ifndef GAL_MAX_IMPORT_DEPTH
#define GAL_MAX_IMPORT_DEPTH 8
#endif
// Most simple selectors in one complex selector, and deepest nesting of
// :is(), :not(), :has() and the like. Longer selectors are invalid.
#ifndef GAL_MAX_SELECTOR
#define GAL_MAX_SELECTOR 256
#endif
#ifndef GAL_MAX_SELECTOR_DEPTH
#define GAL_MAX_SELECTOR_DEPTH 16
#endif
// var() substitution: the most tokens one property value may grow to,
// counted over all substitutions. A value past it is invalid at computed-
// value time (this stops the "billion laughs" of nested var()s).
#ifndef GAL_MAX_VAR_TOKENS
#define GAL_MAX_VAR_TOKENS 65536
#endif
// calc() trees: most nodes in one expression.
#ifndef GAL_MAX_CALC
#define GAL_MAX_CALC 256
#endif
// Grid: most explicit tracks per axis (repeat() included), and the
// largest line number placement accepts; larger placements are clamped.
#ifndef GAL_MAX_TRACKS
#define GAL_MAX_TRACKS 1000
#endif

// ----------------------------------------------------------------------
// The context
// ----------------------------------------------------------------------

// A context holds the host, the user-agent stylesheet and extensions. It
// is set up once (gal_new, then gal_ext_ registrations), and is read-only
// once a document uses it, so documents on many threads can share it.
typedef struct gal_ctx gal_ctx;

// A new context in the arena, with the host's callbacks (null: all
// defaults). The host struct is copied. Null if out of memory.
gal_ctx *gal_new(gal_arena *, gal_host const *);

// Workers for parallel work inside one document (see "Threads" above).
// run(ctx, n, job, arg) must call job(arg, i, w) for every i in [0, n),
// each exactly once, on threads numbered w in [0, nworkers), and return
// when all have run. Null: one thread.
typedef struct {
    void  (*run)(void *ctx, int32_t n, void (*job)(void *arg, int32_t i, int32_t w), void *arg);
    void   *ctx;
    int32_t nworkers;
} gal_workers;
void gal_threads(gal_ctx *, gal_workers const *);

// ----------------------------------------------------------------------
// Atoms
// ----------------------------------------------------------------------

// Names (tags, attributes, CSS identifiers used by selectors) are interned
// as atoms: small integers, equal for equal names. Known names have fixed
// values (GAL_A_div and so on, below); others get numbers per document.
// HTML element and attribute names are lowercase; SVG and MathML ones keep
// the case the parser gives them (viewBox, foreignObject).
typedef int32_t gal_atom;

// Known names, with fixed atom numbers (GAL_A_div and so on): HTML,
// SVG and MathML element names and common attribute names. Names that
// are not C identifiers are spelled with _ (GAL_A_http_equiv).
#define GAL_ATOMS(X) \
    X(a, "a") \
    X(abbr, "abbr") \
    X(acronym, "acronym") \
    X(address, "address") \
    X(applet, "applet") \
    X(area, "area") \
    X(article, "article") \
    X(aside, "aside") \
    X(audio, "audio") \
    X(b, "b") \
    X(base, "base") \
    X(basefont, "basefont") \
    X(bdi, "bdi") \
    X(bdo, "bdo") \
    X(bgsound, "bgsound") \
    X(big, "big") \
    X(blink, "blink") \
    X(blockquote, "blockquote") \
    X(body, "body") \
    X(br, "br") \
    X(button, "button") \
    X(canvas, "canvas") \
    X(caption, "caption") \
    X(center, "center") \
    X(cite, "cite") \
    X(code, "code") \
    X(col, "col") \
    X(colgroup, "colgroup") \
    X(data, "data") \
    X(datalist, "datalist") \
    X(dd, "dd") \
    X(del, "del") \
    X(details, "details") \
    X(dfn, "dfn") \
    X(dialog, "dialog") \
    X(dir, "dir") \
    X(div, "div") \
    X(dl, "dl") \
    X(dt, "dt") \
    X(em, "em") \
    X(embed, "embed") \
    X(fieldset, "fieldset") \
    X(figcaption, "figcaption") \
    X(figure, "figure") \
    X(font, "font") \
    X(footer, "footer") \
    X(form, "form") \
    X(frame, "frame") \
    X(frameset, "frameset") \
    X(h1, "h1") \
    X(h2, "h2") \
    X(h3, "h3") \
    X(h4, "h4") \
    X(h5, "h5") \
    X(h6, "h6") \
    X(head, "head") \
    X(header, "header") \
    X(hgroup, "hgroup") \
    X(hr, "hr") \
    X(html, "html") \
    X(i, "i") \
    X(iframe, "iframe") \
    X(image, "image") \
    X(img, "img") \
    X(input, "input") \
    X(ins, "ins") \
    X(isindex, "isindex") \
    X(kbd, "kbd") \
    X(keygen, "keygen") \
    X(label, "label") \
    X(legend, "legend") \
    X(li, "li") \
    X(link, "link") \
    X(listing, "listing") \
    X(main, "main") \
    X(map, "map") \
    X(mark, "mark") \
    X(marquee, "marquee") \
    X(math, "math") \
    X(menu, "menu") \
    X(menuitem, "menuitem") \
    X(meta, "meta") \
    X(meter, "meter") \
    X(nav, "nav") \
    X(nobr, "nobr") \
    X(noembed, "noembed") \
    X(noframes, "noframes") \
    X(noscript, "noscript") \
    X(object, "object") \
    X(ol, "ol") \
    X(optgroup, "optgroup") \
    X(option, "option") \
    X(output, "output") \
    X(p, "p") \
    X(param, "param") \
    X(picture, "picture") \
    X(plaintext, "plaintext") \
    X(pre, "pre") \
    X(progress, "progress") \
    X(q, "q") \
    X(rb, "rb") \
    X(rp, "rp") \
    X(rt, "rt") \
    X(rtc, "rtc") \
    X(ruby, "ruby") \
    X(s, "s") \
    X(samp, "samp") \
    X(script, "script") \
    X(search, "search") \
    X(section, "section") \
    X(select, "select") \
    X(selectedcontent, "selectedcontent") \
    X(slot, "slot") \
    X(small, "small") \
    X(source, "source") \
    X(span, "span") \
    X(strike, "strike") \
    X(strong, "strong") \
    X(style, "style") \
    X(sub, "sub") \
    X(summary, "summary") \
    X(sup, "sup") \
    X(svg, "svg") \
    X(table, "table") \
    X(tbody, "tbody") \
    X(td, "td") \
    X(template, "template") \
    X(textarea, "textarea") \
    X(tfoot, "tfoot") \
    X(th, "th") \
    X(thead, "thead") \
    X(time, "time") \
    X(title, "title") \
    X(tr, "tr") \
    X(track, "track") \
    X(tt, "tt") \
    X(u, "u") \
    X(ul, "ul") \
    X(var, "var") \
    X(video, "video") \
    X(wbr, "wbr") \
    X(xmp, "xmp") \
    X(mi, "mi") \
    X(mo, "mo") \
    X(mn, "mn") \
    X(ms, "ms") \
    X(mtext, "mtext") \
    X(malignmark, "malignmark") \
    X(mglyph, "mglyph") \
    X(mrow, "mrow") \
    X(mfrac, "mfrac") \
    X(msqrt, "msqrt") \
    X(mroot, "mroot") \
    X(msub, "msub") \
    X(msup, "msup") \
    X(msubsup, "msubsup") \
    X(munder, "munder") \
    X(mover, "mover") \
    X(munderover, "munderover") \
    X(mtable, "mtable") \
    X(mtr, "mtr") \
    X(mtd, "mtd") \
    X(mspace, "mspace") \
    X(mstyle, "mstyle") \
    X(semantics, "semantics") \
    X(annotation, "annotation") \
    X(desc, "desc") \
    X(foreignObject, "foreignObject") \
    X(g, "g") \
    X(path, "path") \
    X(rect, "rect") \
    X(circle, "circle") \
    X(ellipse, "ellipse") \
    X(line, "line") \
    X(polyline, "polyline") \
    X(polygon, "polygon") \
    X(text, "text") \
    X(tspan, "tspan") \
    X(use, "use") \
    X(defs, "defs") \
    X(symbol, "symbol") \
    X(clipPath, "clipPath") \
    X(linearGradient, "linearGradient") \
    X(radialGradient, "radialGradient") \
    X(stop, "stop") \
    X(id, "id") \
    X(class, "class") \
    X(href, "href") \
    X(rel, "rel") \
    X(type, "type") \
    X(media, "media") \
    X(src, "src") \
    X(srcset, "srcset") \
    X(sizes, "sizes") \
    X(width, "width") \
    X(height, "height") \
    X(alt, "alt") \
    X(name, "name") \
    X(content, "content") \
    X(charset, "charset") \
    X(lang, "lang") \
    X(hidden, "hidden") \
    X(colspan, "colspan") \
    X(rowspan, "rowspan") \
    X(start, "start") \
    X(reversed, "reversed") \
    X(value, "value") \
    X(action, "action") \
    X(encoding, "encoding") \
    X(color, "color") \
    X(face, "face") \
    X(size, "size") \
    X(cols, "cols") \
    X(rows, "rows") \
    X(border, "border") \
    X(cellpadding, "cellpadding") \
    X(cellspacing, "cellspacing") \
    X(align, "align") \
    X(valign, "valign") \
    X(bgcolor, "bgcolor") \
    X(background, "background") \
    X(nowrap, "nowrap") \
    X(clear, "clear") \
    X(noshade, "noshade") \
    X(disabled, "disabled") \
    X(checked, "checked") \
    X(selected, "selected") \
    X(multiple, "multiple") \
    X(placeholder, "placeholder") \
    X(for, "for") \
    X(list, "list") \
    X(max, "max") \
    X(min, "min") \
    X(step, "step") \
    X(pattern, "pattern") \
    X(readonly, "readonly") \
    X(required, "required") \
    X(target, "target") \
    X(download, "download") \
    X(hreflang, "hreflang") \
    X(crossorigin, "crossorigin") \
    X(integrity, "integrity") \
    X(referrerpolicy, "referrerpolicy") \
    X(loading, "loading") \
    X(decoding, "decoding") \
    X(usemap, "usemap") \
    X(ismap, "ismap") \
    X(poster, "poster") \
    X(controls, "controls") \
    X(autoplay, "autoplay") \
    X(loop, "loop") \
    X(muted, "muted") \
    X(preload, "preload") \
    X(kind, "kind") \
    X(srclang, "srclang") \
    X(default, "default") \
    X(open, "open") \
    X(datetime, "datetime") \
    X(headers, "headers") \
    X(scope, "scope") \
    X(rules, "rules") \
    X(char, "char") \
    X(charoff, "charoff") \
    X(axis, "axis") \
    X(compact, "compact") \
    X(noresize, "noresize") \
    X(scrolling, "scrolling") \
    X(frameborder, "frameborder") \
    X(marginwidth, "marginwidth") \
    X(marginheight, "marginheight") \
    X(longdesc, "longdesc") \
    X(hspace, "hspace") \
    X(vspace, "vspace") \
    X(vlink, "vlink") \
    X(alink, "alink") \
    X(prompt, "prompt") \
    X(xmlns, "xmlns") \
    X(definitionURL, "definitionURL") \
    X(viewBox, "viewBox") \
    X(preserveAspectRatio, "preserveAspectRatio") \
    X(x, "x") \
    X(y, "y") \
    X(dx, "dx") \
    X(dy, "dy") \
    X(cx, "cx") \
    X(cy, "cy") \
    X(r, "r") \
    X(rx, "rx") \
    X(ry, "ry") \
    X(d, "d") \
    X(points, "points") \
    X(fill, "fill") \
    X(stroke, "stroke") \
    X(transform, "transform") \
    X(role, "role") \
    X(tabindex, "tabindex") \
    X(accesskey, "accesskey") \
    X(contenteditable, "contenteditable") \
    X(draggable, "draggable") \
    X(translate, "translate") \
    X(is, "is") \
    X(part, "part") \
    X(popover, "popover") \
    X(inert, "inert") \
    X(annotation_xml, "annotation-xml") \
    X(font_face, "font-face") \
    X(http_equiv, "http-equiv") \
    X(accept_charset, "accept-charset") \
    X(xlink_href, "xlink:href") \
    X(xml_lang, "xml:lang") \
    X(xml_space, "xml:space") \
    X(xmlns_xlink, "xmlns:xlink") \
    X(aria_hidden, "aria-hidden") \

enum {
    GAL_A_NONE,
#define GAL_X_(id, s) GAL_A_##id,
    GAL_ATOMS(GAL_X_)
#undef GAL_X_
    GAL_A_COUNT
};

// ----------------------------------------------------------------------
// Documents
// ----------------------------------------------------------------------

// Node types.
enum { GAL_DOCUMENT, GAL_DOCTYPE, GAL_ELEMENT, GAL_TEXT, GAL_COMMENT };

// Namespaces of elements and attributes.
enum { GAL_NS_NONE, GAL_NS_HTML, GAL_NS_SVG, GAL_NS_MATHML,
       GAL_NS_XLINK, GAL_NS_XML, GAL_NS_XMLNS };

// Document modes, from the doctype.
enum { GAL_NO_QUIRKS, GAL_QUIRKS, GAL_LIMITED_QUIRKS };

// A node. Nodes are numbered in the order the parser made them; node 0 is
// the document. Links are node numbers, 0 for none (the document is never
// a child or sibling). The tree may be read freely; galley never moves a
// node once parsing is done.
typedef struct {
    int32_t  parent, first, last, next, prev;
    uint8_t  type;    // GAL_ELEMENT and so on
    uint8_t  ns;      // elements: GAL_NS_
    uint16_t flags;   // GAL_N_
    gal_atom name;    // elements: local name; doctype: name (or 0)
    int32_t  attr;    // elements: first attribute in doc->attrs
    int32_t  nattr;
    gal_str  text;    // text and comments: the data; doctype: see below
    int32_t  elem;    // elements: index in doc->elems (styles, boxes)
} gal_node;

// Node flags.
enum {
    GAL_N_SELFCLOSING = 1<<0,  // the start tag was written <x/>
    GAL_N_TEMPLATE    = 1<<1,  // the children are a template's contents
    GAL_N_FORMLESS    = 1<<2,  // (internal) form element pointer unset
};

// A doctype's public and system identifiers follow its name in text, as
// "public\0system"; doctype_public and doctype_system split them, and
// tell missing identifiers from empty ones.
typedef struct {
    gal_atom name;
    uint8_t  ns;     // GAL_NS_NONE, or XLINK, XML, XMLNS for foreign
    gal_str  value;
} gal_attr;

typedef struct gal_doc gal_doc;
struct gal_doc {
    gal_ctx  *cx;
    gal_arena *arena;
    gal_node *nodes;   int32_t nnodes;
    gal_attr *attrs;   int32_t nattrs;
    int32_t  *elems;   int32_t nelems;   // element node numbers, in tree order
    int32_t   mode;    // GAL_NO_QUIRKS and so on
    int32_t   nerrors; // HTML parse errors seen
    int32_t   failed;  // out of memory or another fatal error: see gal_failed
    gal_str   url;     // base URL for linked resources (set before gal_style)

    // Filled by gal_style and gal_layout (see below).
    struct gal_cstyle *styles;   // per element, by elem index
    struct gal_box    *boxes;  int32_t nboxes;
    struct gal_line   *lines;  int32_t nlines;
    struct gal_run    *runs;   int32_t nruns;

    struct gal_docx *x;          // internal state
};

// Parse a whole document. The source is not copied: it must live as long
// as the document. Null only when the arena cannot hold the document
// itself; on later out-of-memory the document is returned with failed
// set, holding what was parsed. Bytes are UTF-8; a byte order mark is
// skipped; invalid sequences become U+FFFD.
gal_doc *gal_parse(gal_ctx *, gal_arena *, gal_str html);

// Parse options for gal_parse_ex.
typedef struct {
    int32_t  scripting;    // parse as if scripting were on (<noscript> is raw text)
    gal_atom context;      // fragment parsing: the context element's name, 0 for a document
    uint8_t  context_ns;   // and its namespace (0: HTML)
    int32_t  iframe_srcdoc;
} gal_parseopts;
gal_doc *gal_parse_ex(gal_ctx *, gal_arena *, gal_str html, gal_parseopts const *);

// 1 if the document hit out-of-memory or a fatal error (its contents are
// then partial).
int32_t gal_failed(gal_doc *);

// Atoms of a document: the atom of a name (0 if no node uses it and it is
// not a known name), and the name of an atom.
gal_atom gal_atom_find(gal_doc *, gal_str name);
gal_str  gal_atom_name(gal_doc *, gal_atom);

// Attribute lookup on an element node: its value, or a null string (data
// 0) when it has none. name is an HTML attribute (no namespace).
gal_str gal_attr_get(gal_doc *, int32_t node, gal_atom name);

// A doctype node's identifiers; *present is set to whether it was given.
gal_str gal_doctype_public(gal_doc *, int32_t node, int32_t *present);
gal_str gal_doctype_system(gal_doc *, int32_t node, int32_t *present);

// Append the tree in html5lib's test format ("| <html>" lines) to a
// buffer the caller owns; returns the length the whole dump needs, which
// may be more than cap (then the text is cut short).
ptrdiff_t gal_dump_tree(gal_doc *, char *buf, ptrdiff_t cap);


// ----------------------------------------------------------------------
// CSS syntax
// ----------------------------------------------------------------------

// The CSS Syntax Level 3 layer, public because extensions (custom
// at-rules, functions and properties) receive their input as tokens, and
// for tools and tests.
//
// A sheet is tokenized once into a flat array. Blocks and functions are
// not nested structures: an opening token ({, [, (, or a function) holds
// in match the index of its closing token (or of the final EOF token
// when unclosed), so a component value is the range [i, match+1) and
// walking the tree needs no recursion. Strings point into the source when
// it needs no unescaping, else into the arena.

enum {
    GAL_T_EOF, GAL_T_IDENT, GAL_T_FUNCTION, GAL_T_ATKEYWORD, GAL_T_HASH,
    GAL_T_STRING, GAL_T_BADSTRING, GAL_T_URL, GAL_T_BADURL, GAL_T_DELIM,
    GAL_T_NUMBER, GAL_T_PERCENTAGE, GAL_T_DIMENSION, GAL_T_URANGE,
    GAL_T_WS, GAL_T_CDO, GAL_T_CDC, GAL_T_COLON, GAL_T_SEMICOLON,
    GAL_T_COMMA, GAL_T_LBRACKET, GAL_T_RBRACKET, GAL_T_LPAREN,
    GAL_T_RPAREN, GAL_T_LBRACE, GAL_T_RBRACE,
    // Attribute-selector operators, two-character tokens: ~= |= ^= $= *= ||
    GAL_T_INCLUDES, GAL_T_DASHMATCH, GAL_T_PREFIX, GAL_T_SUFFIX,
    GAL_T_SUBSTRING, GAL_T_COLUMN,
};

// Token flags.
enum {
    GAL_TF_INTEGER = 1<<0,   // number, percentage, dimension: integer type
    GAL_TF_ID      = 1<<1,   // hash: the "id" type (would start an ident)
    GAL_TF_EOF     = 1<<2,   // string or url ended by the end of input
    GAL_TF_UNMATCHED = 1<<3, // a closing bracket with no opening one
};

typedef struct {
    uint8_t  type;    // GAL_T_
    uint8_t  flags;   // GAL_TF_
    uint16_t pad;
    int32_t  match;   // opening tokens: index of the closing token; urange: end
    int32_t  pos;     // byte offset of the token in the source
    int32_t  len;     // its length in the source (the representation)
    gal_str  s;       // ident, function, at-keyword, hash, string, url: the
                      // value; dimension: the unit; delim: the code point
    double   num;     // number, percentage, dimension; urange: start
} gal_ctok;

// A tokenized source.
typedef struct {
    gal_str   src;
    gal_ctok *t;
    int32_t   n;      // tokens, the last being GAL_T_EOF
} gal_ctoks;

// Tokenize CSS text. Null when out of memory. The source is not copied
// unless it needs preprocessing (CR, form feed, NUL, or invalid UTF-8).
// urange: make unicode-range tokens (U+0-7F) as the 2014 syntax did; only
// @font-face's unicode-range wants them, so this is off for sheets.
gal_ctoks *gal_css_tokenize(gal_ctx *, gal_arena *, gal_str css, int32_t urange);

// Generic parse results: rules, declarations and errors, with their parts
// as token ranges [beg, end) of the gal_ctoks they came from.
enum { GAL_CN_QUALIFIED, GAL_CN_AT, GAL_CN_DECL, GAL_CN_ERROR };
typedef struct {
    uint8_t  kind;       // GAL_CN_
    uint8_t  important;  // declarations: !important was given (and removed)
    uint8_t  hasblock;   // at-rules: a {} block follows the prelude
    uint8_t  pad;
    gal_str  name;       // at-rule and declaration name; error: its kind
    int32_t  pre, npre;  // prelude, or declaration value
    int32_t  blk, nblk;  // the block's contents (inside the braces)
} gal_cssnode;

// What to parse a token range as (the spec's entry points).
enum {
    GAL_CP_STYLESHEET,   // top level: <!-- and --> are ignored
    GAL_CP_RULES,        // a list of rules
    GAL_CP_DECLS,        // a list of declarations (and at-rules)
    GAL_CP_BLOCK,        // a block's contents: declarations, at-rules and
                         // nested qualified rules (CSS Nesting)
    GAL_CP_RULE,         // exactly one rule
    GAL_CP_DECL,         // exactly one declaration
};

// Parse tokens [beg, end) of ts as the given entry point; the nodes are
// stored in *out (in the arena), their count returned (-1: out of memory).
int32_t gal_css_parse(gal_ctx *, gal_arena *, gal_ctoks const *ts,
                      int32_t beg, int32_t end, int32_t what,
                      gal_cssnode **out);

// Parse An+B (as in :nth-child) from tokens [beg, end); 1 on success.
int32_t gal_css_anb(gal_ctoks const *ts, int32_t beg, int32_t end,
                    int32_t *a, int32_t *b);
#ifdef GALLEY_HOSTED
// A growable arena backed by malloc, with blocks of at least blocksize.
// Free it with gal_freechain.
gal_arena gal_newarena(ptrdiff_t blocksize);
// Read a whole file into the arena; a null string on failure.
gal_str   gal_readfile(gal_arena *, char const *path);
// gal_threads on pthreads: n threads (0: one per processor), in the
// context's arena. The threads live for each run only.
void      gal_hostthreads(gal_ctx *, int32_t n);
#endif

#ifdef __cplusplus
}
#endif
#endif  // GALLEY_H
// ======================================================================
//                            IMPLEMENTATION
// ======================================================================
#ifdef GALLEY_IMPLEMENTATION

// Out of memory unwinds to the public entry point, which returns at once
// without touching its locals, so GCC's warning that they might be
// clobbered does not apply.
#if defined(__GNUC__) && !defined(__clang__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wclobbered"
#endif

// Short names for the implementation only; undefined again at the end.
#define i8  int8_t
#define i16 int16_t
#define i32 int32_t
#define i64 int64_t
#define u8  uint8_t
#define u16 uint16_t
#define u32 uint32_t
#define u64 uint64_t
#define iz  ptrdiff_t
#define uz  size_t
#define b32 int32_t
#define f32 float
#define f64 double

#if defined(__GNUC__) || defined(__clang__)
#  define gal_alignof_(t) __alignof__(t)
#  define GAL_NOINLINE __attribute__((noinline))
#  define GAL_LIKELY(x) __builtin_expect(!!(x), 1)
#  define GAL_UNLIKELY(x) __builtin_expect(!!(x), 0)
#  ifdef GALLEY_DEBUG
#    define gal_assert(c) while (!(c)) __builtin_trap()
#  else
#    define gal_assert(c) while (!(c)) __builtin_unreachable()
#  endif
#else
#  define gal_alignof_(t) 16
#  define GAL_NOINLINE
#  define GAL_LIKELY(x) (x)
#  define GAL_UNLIKELY(x) (x)
#  define gal_assert(c) (void)0
#endif

#define countof(a)  ((iz)(sizeof(a) / sizeof(*(a))))
#define S(s)        GAL_S(s)
#define GAL_MIN(a, b) ((a) < (b) ? (a) : (b))
#define GAL_MAX(a, b) ((a) > (b) ? (a) : (b))

// ----------------------------------------------------------------------
// Memory
// ----------------------------------------------------------------------

typedef struct gal_chunk gal_chunk;
struct gal_chunk {
    gal_chunk *prev;
    iz         size;
};

// Plain loops: compilers turn them into memset and memcpy (see
// "Requirements"), and they keep the core free of <string.h>.
static void gal_zero_(void *p, iz n)
{
    u8 *d = (u8 *)p;
    for (iz i = 0; i < n; i++) d[i] = 0;
}

static void gal_cpy_(void *dst, void const *src, iz n)
{
    u8 *d = (u8 *)dst;
    u8 const *s = (u8 const *)src;
    for (iz i = 0; i < n; i++) d[i] = s[i];
}

static void gal_move_(void *dst, void const *src, iz n)
{
    u8 *d = (u8 *)dst;
    u8 const *s = (u8 const *)src;
    if (d < s) for (iz i = 0; i < n; i++) d[i] = s[i];
    else for (iz i = n; i-- > 0;) d[i] = s[i];
}

void *gal_alloc(gal_arena *a, iz size, iz align)
{
    if (size < 0 || align <= 0 || (align & (align-1))) return 0;
    for (;;) {
        if (a->beg) {
            iz pad = (iz)(-(uintptr_t)a->beg & (uintptr_t)(align - 1));
            if (size <= a->end - a->beg - pad) {
                char *r = a->beg + pad;
                a->beg = r + size;
                gal_zero_(r, size);
                return r;
            }
        }
        if (!a->grow) return 0;
        iz hdr = (iz)sizeof(gal_chunk);
        if (size > PTRDIFF_MAX/2 - hdr - align) return 0;
        iz want = size + hdr + align;
        iz got  = want;
        void *blk = a->grow(a->ctx, &got);
        if (!blk) return 0;
        if (got < want) {
            if (a->drop) a->drop(a->ctx, blk, got);
            return 0;
        }
        gal_chunk *c = (gal_chunk *)blk;
        c->prev  = (gal_chunk *)a->chain;
        c->size  = got;
        a->chain = c;
        a->beg   = (char *)(c + 1);
        a->end   = (char *)blk + got;
    }
}

gal_mark gal_save(gal_arena *a)
{
    gal_mark m = {a->beg, a->end, a->chain};
    return m;
}

void gal_reset(gal_arena *a, gal_mark m)
{
    while (a->chain && a->chain != m.chain) {
        gal_chunk *c = (gal_chunk *)a->chain;
        a->chain = c->prev;
        if (a->drop) a->drop(a->ctx, c, c->size);
    }
    a->beg = m.beg;
    a->end = m.end;
}

void gal_freechain(gal_arena *a)
{
    gal_mark none = {0, 0, 0};
    gal_reset(a, none);
}

// Move every block grown in src onto dst's chain, so that dst frees them;
// src is left empty. Used to hand worker arenas back to the document.
static void gal_splice_(gal_arena *dst, gal_arena *src)
{
    gal_chunk *newest = (gal_chunk *)src->chain;
    if (!newest) return;
    gal_chunk *oldest = newest;
    while (oldest->prev) oldest = oldest->prev;
    // dst's current block stays the one it allocates from; the spliced
    // blocks go below it in the chain, so a later gal_reset to a mark
    // taken before them still frees them.
    oldest->prev = (gal_chunk *)dst->chain;
    if (dst->chain) {
        gal_chunk *top = (gal_chunk *)dst->chain;
        oldest->prev = top->prev;
        top->prev = newest;
    } else {
        dst->chain = newest;
    }
    src->chain = 0;
    src->beg = src->end = 0;
}

// ----------------------------------------------------------------------
// Work: an arena and a place to unwind to
// ----------------------------------------------------------------------

// A gal_t is the state of one thread of work inside an entry point: the
// arena it allocates from, and where out-of-memory unwinds to. Workers
// each get their own. Every internal function that may allocate takes one.
typedef struct gal_t gal_t;
struct gal_t {
    gal_ctx   *cx;
    gal_arena *arena;
    gal_doc   *doc;
    void      *env[GAL_ENV_WORDS];
    b32        oom;
    i32        limit;     // a GAL_D_LIMIT was reported (once per entry)
    i32        worker;    // worker number, 0 on the calling thread
};

#if defined(__GNUC__) || defined(__clang__)
#  define GAL_BUILTIN_UNWIND 1
GAL_NOINLINE static i32 gal_bexec_(void **env, void (*fn)(void *), void *arg)
{
    if (__builtin_setjmp(env)) return 0;
    fn(arg);
    return 1;
}
GAL_NOINLINE static void gal_braise_(void **env)
{
    __builtin_longjmp(env, 1);
}
#endif

// Run fn(arg) under t; 0 if it unwound (out of memory).
static b32 gal_run_(gal_t *t, gal_host const *h, void (*fn)(void *), void *arg)
{
    if (h && h->execute) return h->execute(t->env, fn, arg);
#ifdef GAL_BUILTIN_UNWIND
    return gal_bexec_(t->env, fn, arg);
#else
    fn(arg);
    return 1;
#endif
}

static void gal_raise_(gal_t *t);

// Out of memory: unwind to the entry point.
static void gal_oom_(gal_t *t)
{
    t->oom = 1;
    gal_raise_(t);
}

static void *gal_new_(gal_t *t, iz count, iz size, iz align)
{
    if (count < 0 || (size && count > PTRDIFF_MAX/size)) gal_oom_(t);
    void *p = gal_alloc(t->arena, count*size, align);
    if (!p) gal_oom_(t);
    return p;
}
#define NEW(t, n, ty) ((ty *)gal_new_(t, n, (iz)sizeof(ty), (iz)gal_alignof_(ty)))

// Allocation without zeroing, for buffers about to be filled.
static void *gal_newraw_(gal_t *t, iz count, iz size, iz align)
{
    if (count < 0 || (size && count > PTRDIFF_MAX/size)) gal_oom_(t);
    gal_arena *a = t->arena;
    iz n = count*size;
    if (a->beg) {
        iz pad = (iz)(-(uintptr_t)a->beg & (uintptr_t)(align - 1));
        if (n <= a->end - a->beg - pad) {
            char *r = a->beg + pad;
            a->beg = r + n;
            return r;
        }
    }
    return gal_new_(t, count, size, align);
}
#define NEWRAW(t, n, ty) ((ty *)gal_newraw_(t, n, (iz)sizeof(ty), (iz)gal_alignof_(ty)))

// Grow an array allocated in the arena to hold at least need elements.
// When the array is the last allocation in the arena it is extended in
// place; otherwise it moves (the old copy is garbage until the arena is
// freed, at most doubling the space used).
static void *gal_grow_(gal_t *t, void *p, i32 *cap, iz need, iz size, iz align)
{
    if (need <= *cap) return p;
    if (need > 0x3fffffff) gal_oom_(t);
    iz c = *cap ? *cap : 8;
    while (c < need) c *= 2;
    gal_arena *a = t->arena;
    if (p && (char *)p + *cap*size == a->beg && (c - *cap)*size <= a->end - a->beg) {
        gal_zero_(a->beg, (c - *cap)*size);
        a->beg += (c - *cap)*size;
        *cap = (i32)c;
        return p;
    }
    void *n = gal_newraw_(t, c, size, align);
    if (p) gal_cpy_(n, p, (iz)*cap*size);
    gal_zero_((char *)n + *cap*size, (c - *cap)*size);
    *cap = (i32)c;
    return n;
}
#define GROW(t, arr, cap, need) \
    ((arr) = gal_grow_(t, arr, &(cap), need, (iz)sizeof(*(arr)), (iz)gal_alignof_(*(arr))))
#define PUSH(t, arr, n, cap) (GROW(t, arr, cap, (iz)(n)+1), &(arr)[(n)++])

// A growable byte buffer.
typedef struct { char *data; i32 len, cap; } gal_buf;

static void gal_bput_(gal_t *t, gal_buf *b, char const *s, iz n)
{
    if (n <= 0) return;
    if (n > 0x3fffffff - b->len) gal_oom_(t);
    GROW(t, b->data, b->cap, b->len + n);
    gal_cpy_(b->data + b->len, s, n);
    b->len += (i32)n;
}
static void gal_bputc_(gal_t *t, gal_buf *b, char c)
{
    if (b->len < b->cap) b->data[b->len++] = c;
    else gal_bput_(t, b, &c, 1);
}
static void gal_bputs_(gal_t *t, gal_buf *b, gal_str s) { gal_bput_(t, b, s.data, s.len); }

static gal_str gal_strdup_(gal_t *t, gal_str s)
{
    gal_str r = {0, 0};
    if (s.len <= 0) { r.data = ""; return r; }
    char *p = NEWRAW(t, s.len, char);
    gal_cpy_(p, s.data, s.len);
    r.data = p;
    r.len = s.len;
    return r;
}

// ----------------------------------------------------------------------
// Strings and characters
// ----------------------------------------------------------------------

static b32 gal_streq_(gal_str a, gal_str b)
{
    if (a.len != b.len) return 0;
    for (iz i = 0; i < a.len; i++) if (a.data[i] != b.data[i]) return 0;
    return 1;
}

static u8 gal_lower_(u8 c) { return c >= 'A' && c <= 'Z' ? (u8)(c + 32) : c; }
static u8 gal_upper_(u8 c) { return c >= 'a' && c <= 'z' ? (u8)(c - 32) : c; }

// ASCII case-insensitive equality.
static b32 gal_strieq_(gal_str a, gal_str b)
{
    if (a.len != b.len) return 0;
    for (iz i = 0; i < a.len; i++) {
        if (gal_lower_((u8)a.data[i]) != gal_lower_((u8)b.data[i])) return 0;
    }
    return 1;
}

static b32 gal_isdigit_(i32 c) { return c >= '0' && c <= '9'; }
static b32 gal_isalpha_(i32 c) { return (c|32) >= 'a' && (c|32) <= 'z'; }
static b32 gal_ishex_(i32 c) { return gal_isdigit_(c) || ((c|32) >= 'a' && (c|32) <= 'f'); }
static i32 gal_hexval_(i32 c) { return c <= '9' ? c - '0' : (c|32) - 'a' + 10; }
// HTML's ASCII whitespace: tab, newline, form feed, carriage return, space.
static b32 gal_isspace_(i32 c) { return c == ' ' || c == '\t' || c == '\n' || c == '\f' || c == '\r'; }

static gal_str gal_trim_(gal_str s)
{
    while (s.len && gal_isspace_((u8)s.data[0])) { s.data++; s.len--; }
    while (s.len && gal_isspace_((u8)s.data[s.len-1])) s.len--;
    return s;
}

// Decode one code point of UTF-8 at s[*i], advancing *i. Invalid or
// truncated sequences give U+FFFD and advance by the maximal subpart, as
// the WHATWG decoder does.
static i32 gal_utf8_(u8 const *s, iz n, iz *i)
{
    iz k = *i;
    u8 c = s[k];
    if (c < 0x80) { *i = k + 1; return c; }
    i32 cp, need;
    u8 lo = 0x80, hi = 0xbf;
    if (c >= 0xc2 && c <= 0xdf)      { need = 1; cp = c & 0x1f; }
    else if (c >= 0xe0 && c <= 0xef) { need = 2; cp = c & 0x0f;
                                       if (c == 0xe0) lo = 0xa0;
                                       if (c == 0xed) hi = 0x9f; }
    else if (c >= 0xf0 && c <= 0xf4) { need = 3; cp = c & 0x07;
                                       if (c == 0xf0) lo = 0x90;
                                       if (c == 0xf4) hi = 0x8f; }
    else { *i = k + 1; return 0xfffd; }
    k++;
    for (i32 j = 0; j < need; j++, k++) {
        if (k >= n) { *i = k; return 0xfffd; }
        u8 b = s[k];
        if (b < lo || b > hi) { *i = k; return 0xfffd; }
        lo = 0x80; hi = 0xbf;
        cp = cp << 6 | (b & 0x3f);
    }
    *i = k;
    return cp;
}

// Encode a code point as UTF-8 into out (4 bytes room); returns the length.
static i32 gal_utf8enc_(i32 cp, char *out)
{
    u8 *o = (u8 *)out;
    if (cp < 0 || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) cp = 0xfffd;
    if (cp < 0x80) { o[0] = (u8)cp; return 1; }
    if (cp < 0x800) { o[0] = (u8)(0xc0 | cp >> 6); o[1] = (u8)(0x80 | (cp & 63)); return 2; }
    if (cp < 0x10000) {
        o[0] = (u8)(0xe0 | cp >> 12); o[1] = (u8)(0x80 | (cp >> 6 & 63));
        o[2] = (u8)(0x80 | (cp & 63)); return 3;
    }
    o[0] = (u8)(0xf0 | cp >> 18); o[1] = (u8)(0x80 | (cp >> 12 & 63));
    o[2] = (u8)(0x80 | (cp >> 6 & 63)); o[3] = (u8)(0x80 | (cp & 63));
    return 4;
}

static u32 gal_hash_(gal_str s)
{
    u32 h = 0x811c9dc5u;
    for (iz i = 0; i < s.len; i++) h = (h ^ (u8)s.data[i]) * 0x01000193u;
    return h;
}

// Append a number to a buffer: integers exactly, others with up to
// `digits` decimals, trailing zeros dropped ("12.5", "-0.33").
static void gal_bputnum_(gal_t *t, gal_buf *b, f64 v, i32 digits)
{
    char tmp[64];
    i32 n = 0;
    if (v != v) { gal_bput_(t, b, "NaN", 3); return; }
    if (v < 0) { tmp[n++] = '-'; v = -v; }
    if (v > 1e15) { gal_bput_(t, b, tmp, n); gal_bput_(t, b, "inf", 3); return; }
    f64 scale = 1;
    for (i32 k = 0; k < digits; k++) scale *= 10;
    u64 whole = (u64)(v * scale + 0.5);
    u64 ip = whole / (u64)scale, fp = whole % (u64)scale;
    if (n == 1 && whole == 0) n = 0;   // no "-0"
    char rev[24];
    i32 r = 0;
    do { rev[r++] = (char)('0' + ip % 10); ip /= 10; } while (ip);
    while (r) tmp[n++] = rev[--r];
    if (fp) {
        tmp[n++] = '.';
        for (i32 k = digits - 1; k >= 0; k--) {
            u64 p = 1;
            for (i32 j = 0; j < k; j++) p *= 10;
            tmp[n++] = (char)('0' + fp / p % 10);
        }
        while (tmp[n-1] == '0') n--;
    }
    gal_bput_(t, b, tmp, n);
}

static void gal_bputint_(gal_t *t, gal_buf *b, i64 v)
{
    char tmp[24];
    i32 n = 0;
    u64 u = v < 0 ? (u64)0 - (u64)v : (u64)v;
    do { tmp[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    if (v < 0) tmp[n++] = '-';
    while (n) gal_bputc_(t, b, tmp[--n]);
}
// ----------------------------------------------------------------------
// Context, atoms, documents
// ----------------------------------------------------------------------

static gal_str const gal_atomnames_[] = {
    {"", 0},
#define GAL_X_(id, s) {s, (iz)sizeof(s)-1},
    GAL_ATOMS(GAL_X_)
#undef GAL_X_
};

// An atom table: names by number, and an open-addressed hash of them.
typedef struct {
    gal_str *names;  i32 n, cap;   // names[i] is atom base+i
    i32     *slots;  i32 nslots;   // atom numbers, 0 empty; power of two
    i32      base;
} gal_atoms;

static i32 gal_atoms_find_(gal_atoms const *A, gal_str s, u32 h)
{
    if (!A->nslots) return 0;
    u32 mask = (u32)A->nslots - 1;
    for (u32 i = h & mask;; i = (i + 1) & mask) {
        i32 a = A->slots[i];
        if (!a) return 0;
        if (gal_streq_(A->names[a - A->base], s)) return a;
    }
}

static i32 gal_atoms_add_(gal_t *t, gal_atoms *A, gal_str s, u32 h)
{
    if ((A->n + 1) * 2 > A->nslots) {
        i32 ns = A->nslots ? A->nslots * 2 : 256;
        i32 *slots = NEW(t, ns, i32);
        u32 mask = (u32)ns - 1;
        for (i32 k = 0; k < A->nslots; k++) {
            i32 a = A->slots[k];
            if (!a) continue;
            u32 j = gal_hash_(A->names[a - A->base]) & mask;
            while (slots[j]) j = (j + 1) & mask;
            slots[j] = a;
        }
        A->slots = slots;
        A->nslots = ns;
    }
    i32 a = A->base + A->n;
    *PUSH(t, A->names, A->n, A->cap) = gal_strdup_(t, s);
    u32 mask = (u32)A->nslots - 1, j = h & mask;
    while (A->slots[j]) j = (j + 1) & mask;
    A->slots[j] = a;
    return a;
}

struct gal_ctx {
    gal_host    host;
    gal_arena  *arena;
    gal_workers workers;
    b32         sealed;     // a document has used it: no more changes
    gal_atoms   atoms;      // known names, then names from extensions
    struct gal_ctxx *x;     // style and extension state (later sections)
};

typedef struct gal_docx gal_docx;
struct gal_docx {
    gal_atoms atoms;        // the document's own names, after the context's
    char     *tb;           // text block being filled
    iz        tblen, tbcap;
    i32       nodecap, attrcap;
    i32       nfreed;
    gal_t     t;            // the calling thread's work state
};

static void gal_ctxinit_(void *arg)
{
    gal_t *t = (gal_t *)arg;
    gal_ctx *cx = t->cx;
    cx->atoms.base = 0;
    for (i32 i = 0; i < countof(gal_atomnames_); i++) {
        gal_str s = gal_atomnames_[i];
        if (i == 0) { *PUSH(t, cx->atoms.names, cx->atoms.n, cx->atoms.cap) = s; continue; }
        gal_atoms_add_(t, &cx->atoms, s, gal_hash_(s));
    }
}

gal_ctx *gal_new(gal_arena *a, gal_host const *h)
{
    if (!a) return 0;
    gal_ctx *cx = (gal_ctx *)gal_alloc(a, (iz)sizeof(gal_ctx), (iz)gal_alignof_(gal_ctx));
    if (!cx) return 0;
    if (h) cx->host = *h;
    cx->arena = a;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = a;
    if (!gal_run_(&t, &cx->host, gal_ctxinit_, &t)) return 0;
    return cx;
}

void gal_threads(gal_ctx *cx, gal_workers const *w)
{
    if (!cx) return;
    if (w && w->run && w->nworkers > 1) cx->workers = *w;
    else gal_zero_(&cx->workers, (iz)sizeof(cx->workers));
}

static void gal_raise_(gal_t *t)
{
    gal_host const *h = &t->cx->host;
    if (h->raise) h->raise(t->env);
#ifdef GAL_BUILTIN_UNWIND
    gal_braise_(t->env);
#endif
    // A host that gives execute must give raise; with neither and no
    // builtins there is nowhere to go.
    for (;;) {}
}

static void gal_diag_(gal_t *t, i32 code, gal_str msg, gal_str src, iz where)
{
    if (t->worker) return;   // workers report through their results
    gal_host const *h = &t->cx->host;
    if (!h->diag) return;
    gal_diag d;
    d.code = code;
    d.msg = msg;
    d.src = src;
    d.where = where;
    h->diag(h->ctx, &d);
}

// A limit was reached: reported once per entry point.
static void gal_limit_(gal_t *t, gal_str what)
{
    if (t->limit) return;
    t->limit = 1;
    gal_diag_(t, GAL_D_LIMIT, what, S(""), -1);
}

// The atom of a name, made if new (in the document's table).
static gal_atom gal_intern_(gal_t *t, gal_doc *d, gal_str s)
{
    u32 h = gal_hash_(s);
    i32 a = gal_atoms_find_(&d->cx->atoms, s, h);
    if (a) return a;
    gal_atoms *A = &d->x->atoms;
    a = gal_atoms_find_(A, s, h);
    if (a) return a;
    return gal_atoms_add_(t, A, s, h);
}

// The atom of a name with ASCII letters lowered.
static gal_atom gal_internlower_(gal_t *t, gal_doc *d, gal_str s)
{
    char tmp[64];
    if (s.len <= (iz)sizeof(tmp)) {
        b32 up = 0;
        for (iz i = 0; i < s.len; i++) up |= s.data[i] >= 'A' && s.data[i] <= 'Z';
        if (!up) return gal_intern_(t, d, s);
        for (iz i = 0; i < s.len; i++) tmp[i] = (char)gal_lower_((u8)s.data[i]);
        gal_str l = {tmp, s.len};
        return gal_intern_(t, d, l);
    }
    char *p = NEWRAW(t, s.len, char);
    for (iz i = 0; i < s.len; i++) p[i] = (char)gal_lower_((u8)s.data[i]);
    gal_str l = {p, s.len};
    return gal_intern_(t, d, l);
}

gal_atom gal_atom_find(gal_doc *d, gal_str s)
{
    if (!d) return 0;
    u32 h = gal_hash_(s);
    i32 a = gal_atoms_find_(&d->cx->atoms, s, h);
    if (!a && d->x) a = gal_atoms_find_(&d->x->atoms, s, h);
    return a;
}

// Lookup in both tables without a document (the context alone).
static gal_atom gal_atom_find2_(gal_ctx *cx, gal_docx *x, gal_str s)
{
    u32 h = gal_hash_(s);
    i32 a = gal_atoms_find_(&cx->atoms, s, h);
    if (!a && x) a = gal_atoms_find_(&x->atoms, s, h);
    return a;
}

gal_str gal_atom_name(gal_doc *d, gal_atom a)
{
    gal_str none = {"", 0};
    if (!d || a <= 0) return none;
    if (a < d->cx->atoms.n) return d->cx->atoms.names[a];
    a -= d->x->atoms.base;
    if (a < d->x->atoms.n) return d->x->atoms.names[a];
    return none;
}

int32_t gal_failed(gal_doc *d) { return !d || d->failed; }

// A new document with its node 0, under t (t->arena is the document's).
static gal_doc *gal_docnew_(gal_t *t, gal_ctx *cx, gal_arena *a)
{
    gal_doc *d = NEW(t, 1, gal_doc);
    d->cx = cx;
    d->arena = a;
    d->x = NEW(t, 1, gal_docx);
    d->x->atoms.base = cx->atoms.n;
    GROW(t, d->nodes, d->x->nodecap, 64);
    d->nnodes = 1;
    d->nodes[0].type = GAL_DOCUMENT;
    t->doc = d;
    cx->sealed = 1;
    return d;
}

static i32 gal_nodenew_(gal_t *t, gal_doc *d, i32 type)
{
    if (d->nnodes >= GAL_MAX_NODES) gal_oom_(t);
    gal_node *n = PUSH(t, d->nodes, d->nnodes, d->x->nodecap);
    n->type = (u8)type;
    return (i32)(n - d->nodes);
}

// Unlink node c from its parent.
static void gal_unlink_(gal_doc *d, i32 c)
{
    gal_node *N = d->nodes, *n = &N[c];
    i32 p = n->parent;
    if (!p && c != N[0].first) return;   // not in the tree
    if (n->prev) N[n->prev].next = n->next; else N[p].first = n->next;
    if (n->next) N[n->next].prev = n->prev; else N[p].last = n->prev;
    n->parent = n->next = n->prev = 0;
}

// Insert c into p before ref (0: at the end), unlinking it first.
static void gal_insert_(gal_doc *d, i32 p, i32 c, i32 ref)
{
    gal_node *N = d->nodes;
    if (N[c].parent || N[0].first == c) gal_unlink_(d, c);
    gal_node *n = &N[c];
    n->parent = p;
    if (ref) {
        n->next = ref;
        n->prev = N[ref].prev;
        if (n->prev) N[n->prev].next = c; else N[p].first = c;
        N[ref].prev = c;
    } else {
        n->prev = N[p].last;
        n->next = 0;
        if (n->prev) N[n->prev].next = c; else N[p].first = c;
        N[p].last = c;
    }
}

// Append bytes to text node c's data. Text grows in blocks; data that
// is the last thing in the current block is extended where it lies.
static void gal_textappend_(gal_t *t, gal_doc *d, i32 c, char const *s, iz n)
{
    gal_docx *x = d->x;
    gal_node *nd = &d->nodes[c];
    iz old = nd->text.len;
    if (n <= 0) return;
    if (n > PTRDIFF_MAX/4 - old) gal_oom_(t);
    b32 last = old && nd->text.data + old == x->tb + x->tblen;
    if (!(last && x->tblen + n <= x->tbcap) && !(!old && x->tblen + n <= x->tbcap)) {
        iz need = old + n, cap = 4096;
        while (cap < need * 2) cap *= 2;
        char *nb = NEWRAW(t, cap, char);
        gal_cpy_(nb, nd->text.data, old);
        x->tb = nb;
        x->tbcap = cap;
        x->tblen = old;
        nd = &d->nodes[c];
        nd->text.data = nb;
    } else if (!old) {
        nd->text.data = x->tb + x->tblen;
    }
    gal_cpy_(x->tb + x->tblen, s, n);
    x->tblen += n;
    nd->text.len = old + n;
}

// Number the elements in tree order (doc->elems, node.elem). Iterative.
static void gal_numberelems_(gal_t *t, gal_doc *d)
{
    gal_node *N = d->nodes;
    i32 count = 0;
    for (i32 i = 1; i < d->nnodes; i++) count += N[i].type == GAL_ELEMENT;
    d->elems = NEW(t, count + 1, i32);
    d->nelems = 0;
    i32 c = N[0].first;
    while (c) {
        if (N[c].type == GAL_ELEMENT) {
            N[c].elem = d->nelems;
            d->elems[d->nelems++] = c;
        }
        if (N[c].first) { c = N[c].first; continue; }
        while (c && !N[c].next) c = N[c].parent;
        if (c) c = N[c].next;
    }
}

gal_str gal_attr_get(gal_doc *d, int32_t node, gal_atom name)
{
    gal_str none = {0, 0};
    if (!d || node <= 0 || node >= d->nnodes) return none;
    gal_node *n = &d->nodes[node];
    if (n->type != GAL_ELEMENT) return none;
    for (i32 i = 0; i < n->nattr; i++) {
        gal_attr *a = &d->attrs[n->attr + i];
        if (a->name == name && a->ns == GAL_NS_NONE) return a->value;
    }
    return none;
}

// A doctype's text is "public\0system", with a byte before each part
// saying whether it was present: "\1public\0\1system" (\0 for missing).
static gal_str gal_doctype_part_(gal_doc *d, i32 node, i32 which, i32 *present)
{
    gal_str r = {"", 0};
    if (present) *present = 0;
    if (!d || node <= 0 || node >= d->nnodes || d->nodes[node].type != GAL_DOCTYPE) return r;
    gal_str s = d->nodes[node].text;
    iz i = 0;
    for (i32 k = 0; k < which; k++) {
        while (i < s.len && s.data[i]) i++;
        i++;
    }
    if (i >= s.len) return r;
    if (present) *present = s.data[i] == 1;
    i++;
    iz j = i;
    while (j < s.len && s.data[j]) j++;
    r.data = s.data + i;
    r.len = j - i;
    return r;
}
gal_str gal_doctype_public(gal_doc *d, int32_t node, int32_t *present) { return gal_doctype_part_(d, node, 0, present); }
gal_str gal_doctype_system(gal_doc *d, int32_t node, int32_t *present) { return gal_doctype_part_(d, node, 1, present); }

// ----------------------------------------------------------------------
// Dumps into caller buffers
// ----------------------------------------------------------------------

typedef struct { char *buf; iz cap, len; } gal_out;
static void gal_out_(gal_out *o, char const *s, iz n)
{
    for (iz i = 0; i < n; i++, o->len++) if (o->len < o->cap) o->buf[o->len] = s[i];
}
static void gal_outs_(gal_out *o, gal_str s) { gal_out_(o, s.data, s.len); }
static void gal_outz_(gal_out *o, char const *z) { iz n = 0; while (z[n]) n++; gal_out_(o, z, n); }
static void gal_outindent_(gal_out *o, i32 depth)
{
    gal_out_(o, "| ", 2);
    for (i32 i = 0; i < depth; i++) gal_out_(o, "  ", 2);
}

static char const *gal_nsprefix_(i32 ns)
{
    switch (ns) {
    case GAL_NS_SVG: return "svg ";
    case GAL_NS_MATHML: return "math ";
    case GAL_NS_XLINK: return "xlink ";
    case GAL_NS_XML: return "xml ";
    case GAL_NS_XMLNS: return "xmlns ";
    }
    return "";
}

ptrdiff_t gal_dump_tree(gal_doc *d, char *buf, ptrdiff_t cap)
{
    gal_out o = {buf, cap < 0 ? 0 : cap, 0};
    if (!d) return 0;
    gal_node *N = d->nodes;
    i32 c = N[0].first, depth = 0;
    while (c) {
        gal_node *n = &N[c];
        gal_outindent_(&o, depth);
        switch (n->type) {
        case GAL_DOCTYPE: {
            gal_outz_(&o, "<!DOCTYPE ");
            gal_outs_(&o, gal_atom_name(d, n->name));
            i32 hp, hs;
            gal_str pub = gal_doctype_public(d, c, &hp), sys = gal_doctype_system(d, c, &hs);
            if (hp || hs) {
                gal_outz_(&o, " \""); gal_outs_(&o, pub); gal_outz_(&o, "\" \"");
                gal_outs_(&o, sys); gal_outz_(&o, "\"");
            }
            gal_outz_(&o, ">\n");
            break;
        }
        case GAL_COMMENT:
            gal_outz_(&o, "<!-- "); gal_outs_(&o, n->text); gal_outz_(&o, " -->\n");
            break;
        case GAL_TEXT:
            gal_outz_(&o, "\""); gal_outs_(&o, n->text); gal_outz_(&o, "\"\n");
            break;
        case GAL_ELEMENT: {
            gal_outz_(&o, "<");
            gal_outz_(&o, n->ns == GAL_NS_SVG || n->ns == GAL_NS_MATHML ? gal_nsprefix_(n->ns) : "");
            gal_outs_(&o, gal_atom_name(d, n->name));
            gal_outz_(&o, ">\n");
            // attributes sorted by (prefix name), as html5lib's format wants
            i32 na = n->nattr;
            gal_attr *A = d->attrs + n->attr;
            i32 order[GAL_MAX_ATTRS];
            for (i32 i = 0; i < na; i++) order[i] = i;
            for (i32 i = 1; i < na; i++) {   // insertion sort, na is small
                i32 k = order[i], j = i;
                for (; j > 0; j--) {
                    gal_attr *x = &A[order[j-1]], *y = &A[k];
                    gal_str xs = gal_atom_name(d, x->name), ys = gal_atom_name(d, y->name);
                    char const *xp = x->ns >= GAL_NS_XLINK ? gal_nsprefix_(x->ns) : "";
                    char const *yp = y->ns >= GAL_NS_XLINK ? gal_nsprefix_(y->ns) : "";
                    // compare prefix then name, bytewise
                    i32 cmp = 0;
                    iz pi = 0;
                    while (!cmp && (xp[pi] || yp[pi])) { cmp = (u8)xp[pi] - (u8)yp[pi]; if (xp[pi] && yp[pi]) pi++; else break; }
                    for (iz q = 0; !cmp && q < xs.len && q < ys.len; q++) cmp = (u8)xs.data[q] - (u8)ys.data[q];
                    if (!cmp) cmp = (i32)(xs.len - ys.len);
                    if (cmp <= 0) break;
                    order[j] = order[j-1];
                }
                order[j] = k;
            }
            for (i32 i = 0; i < na; i++) {
                gal_attr *a = &A[order[i]];
                gal_outindent_(&o, depth + 1);
                if (a->ns >= GAL_NS_XLINK) gal_outz_(&o, gal_nsprefix_(a->ns));
                gal_outs_(&o, gal_atom_name(d, a->name));
                gal_outz_(&o, "=\""); gal_outs_(&o, a->value); gal_outz_(&o, "\"\n");
            }
            if (n->flags & GAL_N_TEMPLATE) {
                gal_outindent_(&o, depth + 1);
                gal_outz_(&o, "content\n");
                depth++;
            }
            break;
        }
        }
        if (n->first) { c = n->first; depth++; continue; }
        while (c && !N[c].next) {
            c = N[c].parent;
            depth--;
            if (c && (N[c].flags & GAL_N_TEMPLATE)) depth--;
        }
        if (c) c = N[c].next;
    }
    return o.len;
}
// ----------------------------------------------------------------------
// CSS syntax: tokenizer
// ----------------------------------------------------------------------

typedef struct {
    gal_t    *t;
    u8 const *s;
    iz        n, i;
    b32       urange;
    gal_ctok *tok;  i32 ntok, ctok;
} gal_ctz;

static b32 gal_cnl_(i32 c) { return c == '\n'; }   // input is preprocessed
static b32 gal_cws_(i32 c) { return c == ' ' || c == '\t' || c == '\n'; }
static b32 gal_cnamestart_(i32 c) { return gal_isalpha_(c) || c == '_' || c >= 0x80; }
static b32 gal_cname_(i32 c) { return gal_cnamestart_(c) || gal_isdigit_(c) || c == '-'; }

static i32 gal_cat_(gal_ctz *z, iz k) { return z->i + k < z->n ? z->s[z->i + k] : -1; }

// Two code points starting at offset k are a valid escape.
static b32 gal_cvalidesc_(gal_ctz *z, iz k)
{
    return gal_cat_(z, k) == '\\' && gal_cat_(z, k + 1) != '\n' && gal_cat_(z, k + 1) != -1;
}
static b32 gal_cvalidesc2_(gal_ctz *z, iz k)   // a backslash at EOF still starts an ident (U+FFFD)
{
    return gal_cat_(z, k) == '\\' && gal_cat_(z, k + 1) != '\n';
}

// Three code points at offset k would start an ident sequence.
static b32 gal_cstartsident_(gal_ctz *z, iz k)
{
    i32 c = gal_cat_(z, k);
    if (c == '-') {
        i32 d = gal_cat_(z, k + 1);
        return gal_cnamestart_(d) || d == '-' || gal_cvalidesc_(z, k + 1);
    }
    if (gal_cnamestart_(c)) return 1;
    return gal_cvalidesc_(z, k);
}

// Three code points at offset k would start a number.
static b32 gal_cstartsnum_(gal_ctz *z, iz k)
{
    i32 c = gal_cat_(z, k);
    if (c == '+' || c == '-') {
        i32 d = gal_cat_(z, k + 1);
        if (gal_isdigit_(d)) return 1;
        return d == '.' && gal_isdigit_(gal_cat_(z, k + 2));
    }
    if (c == '.') return gal_isdigit_(gal_cat_(z, k + 1));
    return gal_isdigit_(c);
}

// Consume an escape (the backslash already consumed); append its UTF-8.
static void gal_cescape_(gal_ctz *z, gal_buf *b)
{
    char u[4];
    if (z->i >= z->n) { gal_bput_(z->t, b, u, gal_utf8enc_(0xfffd, u)); return; }
    i32 c = z->s[z->i];
    if (gal_ishex_(c)) {
        u32 v = 0;
        i32 k = 0;
        while (k < 6 && z->i < z->n && gal_ishex_(z->s[z->i])) {
            v = v * 16 + (u32)gal_hexval_(z->s[z->i]);
            z->i++;
            k++;
        }
        if (z->i < z->n && gal_cws_(z->s[z->i])) z->i++;
        if (v == 0 || (v >= 0xd800 && v <= 0xdfff) || v > 0x10ffff) v = 0xfffd;
        gal_bput_(z->t, b, u, gal_utf8enc_((i32)v, u));
        return;
    }
    // any other code point stands for itself (copy its UTF-8 bytes)
    iz j = z->i;
    gal_utf8_(z->s, z->n, &j);
    gal_bput_(z->t, b, (char const *)z->s + z->i, j - z->i);
    z->i = j;
}

// Consume an ident sequence. The common case (no escapes) points into the
// source; with escapes the value is built in the arena.
static gal_str gal_cname_seq_(gal_ctz *z)
{
    iz beg = z->i;
    while (z->i < z->n && gal_cname_(z->s[z->i])) z->i++;
    gal_str r = {(char const *)z->s + beg, z->i - beg};
    if (!gal_cvalidesc2_(z, 0)) return r;
    gal_buf b = {0, 0, 0};
    gal_bput_(z->t, &b, r.data, r.len);
    for (;;) {
        if (z->i < z->n && gal_cname_(z->s[z->i])) {
            iz k = z->i;
            while (z->i < z->n && gal_cname_(z->s[z->i])) z->i++;
            gal_bput_(z->t, &b, (char const *)z->s + k, z->i - k);
        } else if (gal_cvalidesc2_(z, 0)) {
            z->i++;
            gal_cescape_(z, &b);
        } else break;
    }
    r.data = b.data ? b.data : "";
    r.len = b.len;
    return r;
}

// Decimal text to a double, correctly for the digits CSS uses (up to 19
// significant digits are kept; powers of ten are exact up to 1e22).
static f64 gal_pow10_(i32 e)
{
    f64 r = 1, p = 10;
    u32 k = (u32)(e < 0 ? -e : e);
    if (k > 400) k = 400;
    while (k) { if (k & 1) r *= p; p *= p; k >>= 1; }
    return e < 0 ? 1 / r : r;
}

// Parse a number at s (sign, digits, fraction, exponent); returns the
// length consumed; *integer is set when it has no fraction or exponent.
static iz gal_numparse_(u8 const *s, iz n, f64 *out, b32 *integer)
{
    iz i = 0;
    f64 sign = 1;
    u64 mant = 0;
    i32 exp10 = 0, ndig = 0;
    *integer = 1;
    if (i < n && (s[i] == '+' || s[i] == '-')) { if (s[i] == '-') sign = -1; i++; }
    while (i < n && gal_isdigit_(s[i])) {
        if (ndig < 19) { mant = mant * 10 + (u64)(s[i] - '0'); if (mant) ndig++; }
        else exp10++;
        i++;
    }
    if (i + 1 < n && s[i] == '.' && gal_isdigit_(s[i+1])) {
        *integer = 0;
        i++;
        while (i < n && gal_isdigit_(s[i])) {
            if (ndig < 19) { mant = mant * 10 + (u64)(s[i] - '0'); if (mant) ndig++; exp10--; }
            i++;
        }
    }
    if (i < n && (s[i] | 32) == 'e') {
        iz k = i + 1;
        i32 es = 1;
        if (k < n && (s[k] == '+' || s[k] == '-')) { if (s[k] == '-') es = -1; k++; }
        if (k < n && gal_isdigit_(s[k])) {
            *integer = 0;
            i32 e = 0;
            while (k < n && gal_isdigit_(s[k])) { if (e < 100000) e = e * 10 + (s[k] - '0'); k++; }
            exp10 += es * e;
            i = k;
        }
    }
    f64 v = (f64)mant;
    if (exp10 < 0 && exp10 >= -22) v /= gal_pow10_(-exp10);
    else if (exp10) v *= gal_pow10_(exp10);
    *out = sign * v;
    return i;
}

static gal_ctok *gal_ctpush_(gal_ctz *z, i32 type, iz pos)
{
    gal_ctok *k = PUSH(z->t, z->tok, z->ntok, z->ctok);
    k->type = (u8)type;
    k->pos = (i32)pos;
    return k;
}

static void gal_cnumeric_(gal_ctz *z, iz pos)
{
    f64 v;
    b32 integer;
    iz len = gal_numparse_(z->s + z->i, z->n - z->i, &v, &integer);
    z->i += len;
    gal_ctok *k;
    if (gal_cstartsident_(z, 0)) {
        gal_str unit = gal_cname_seq_(z);
        k = gal_ctpush_(z, GAL_T_DIMENSION, pos);
        k->s = unit;
    } else if (gal_cat_(z, 0) == '%') {
        z->i++;
        k = gal_ctpush_(z, GAL_T_PERCENTAGE, pos);
    } else {
        k = gal_ctpush_(z, GAL_T_NUMBER, pos);
    }
    k->num = v;
    if (integer) k->flags |= GAL_TF_INTEGER;
}

static void gal_cstring_(gal_ctz *z, iz pos, i32 q)
{
    iz beg = z->i;
    gal_buf b = {0, 0, 0};
    b32 copied = 0;
    i32 type = GAL_T_STRING;
    u8 flags = 0;
    for (;;) {
        if (z->i >= z->n) { flags |= GAL_TF_EOF; break; }
        i32 c = z->s[z->i];
        if (c == q) { z->i++; break; }
        if (c == '\n') { type = GAL_T_BADSTRING; break; }
        if (c == '\\') {
            if (!copied) { gal_bput_(z->t, &b, (char const *)z->s + beg, z->i - beg); copied = 1; }
            z->i++;
            if (z->i >= z->n) continue;
            if (z->s[z->i] == '\n') { z->i++; continue; }
            gal_cescape_(z, &b);
            continue;
        }
        if (copied) gal_bputc_(z->t, &b, (char)c);
        z->i++;
    }
    gal_ctok *k = gal_ctpush_(z, type, pos);
    k->flags = flags;
    if (copied) { k->s.data = b.data ? b.data : ""; k->s.len = b.len; }
    else {
        k->s.data = (char const *)z->s + beg;
        k->s.len = z->i - beg - (z->i > beg && !(flags & GAL_TF_EOF) && type == GAL_T_STRING ? 1 : 0);
    }
}

// The remnants of a bad url: up to and including ')' or EOF.
static void gal_cbadurl_(gal_ctz *z)
{
    while (z->i < z->n) {
        i32 c = z->s[z->i];
        if (c == ')') { z->i++; return; }
        if (gal_cvalidesc_(z, 0)) { z->i += 2; continue; }
        z->i++;
    }
}

static void gal_curl_(gal_ctz *z, iz pos)
{
    while (z->i < z->n && gal_cws_(z->s[z->i])) z->i++;
    gal_buf b = {0, 0, 0};
    u8 flags = 0;
    for (;;) {
        if (z->i >= z->n) { flags |= GAL_TF_EOF; break; }
        i32 c = z->s[z->i];
        if (c == ')') { z->i++; break; }
        if (gal_cws_(c)) {
            while (z->i < z->n && gal_cws_(z->s[z->i])) z->i++;
            if (z->i >= z->n) { flags |= GAL_TF_EOF; break; }
            if (z->s[z->i] == ')') { z->i++; break; }
            gal_cbadurl_(z);
            gal_ctpush_(z, GAL_T_BADURL, pos);
            return;
        }
        if (c == '"' || c == '\'' || c == '(' || (c <= 8) || c == 0x0b || (c >= 0x0e && c <= 0x1f) || c == 0x7f) {
            gal_cbadurl_(z);
            gal_ctpush_(z, GAL_T_BADURL, pos);
            return;
        }
        if (c == '\\') {
            if (gal_cvalidesc2_(z, 0)) { z->i++; gal_cescape_(z, &b); continue; }
            gal_cbadurl_(z);
            gal_ctpush_(z, GAL_T_BADURL, pos);
            return;
        }
        gal_bputc_(z->t, &b, (char)c);
        z->i++;
    }
    gal_ctok *k = gal_ctpush_(z, GAL_T_URL, pos);
    k->flags = flags;
    k->s.data = b.data ? b.data : "";
    k->s.len = b.len;
}

static void gal_cidentlike_(gal_ctz *z, iz pos)
{
    gal_str name = gal_cname_seq_(z);
    if (gal_cat_(z, 0) == '(') {
        z->i++;
        if (gal_strieq_(name, S("url"))) {
            // up to two whitespace code points may precede a quote
            iz k = 0;
            while (gal_cws_(gal_cat_(z, k)) && gal_cws_(gal_cat_(z, k + 1))) k++;
            i32 c = gal_cat_(z, k), d = gal_cat_(z, k + 1);
            if (c == '"' || c == '\'' || (gal_cws_(c) && (d == '"' || d == '\''))) {
                z->i += k;
            } else {
                gal_curl_(z, pos);
                return;
            }
        }
        gal_ctok *t = gal_ctpush_(z, GAL_T_FUNCTION, pos);
        t->s = name;
        return;
    }
    gal_ctok *t = gal_ctpush_(z, GAL_T_IDENT, pos);
    t->s = name;
}

// unicode-range (2014 syntax): u+ followed by hex digits and ?s, or a
// range of hex digits.
static b32 gal_curange_(gal_ctz *z, iz pos)
{
    i32 c = gal_cat_(z, 2);
    if (!(gal_ishex_(c) || c == '?')) return 0;
    z->i += 2;
    u32 lo = 0, hi = 0;
    i32 k = 0;
    while (k < 6 && z->i < z->n && gal_ishex_(z->s[z->i])) {
        lo = lo * 16 + (u32)gal_hexval_(z->s[z->i]); z->i++; k++;
    }
    hi = lo;
    if (k < 6 && z->i < z->n && z->s[z->i] == '?') {
        while (k < 6 && z->i < z->n && z->s[z->i] == '?') { lo = lo * 16; hi = hi * 16 + 15; z->i++; k++; }
    } else if (gal_cat_(z, 0) == '-' && gal_ishex_(gal_cat_(z, 1))) {
        z->i++;
        hi = 0;
        k = 0;
        while (k < 6 && z->i < z->n && gal_ishex_(z->s[z->i])) {
            hi = hi * 16 + (u32)gal_hexval_(z->s[z->i]); z->i++; k++;
        }
    }
    gal_ctok *t = gal_ctpush_(z, GAL_T_URANGE, pos);
    if (hi > 0x10ffff && lo <= 0x10ffff) hi = hi;   // as written; consumers clamp
    t->num = lo;
    t->match = (i32)(hi > 0x7fffffff ? 0x7fffffff : hi);
    return 1;
}

// Preprocess: CR LF, CR and FF to LF, NUL to U+FFFD, invalid UTF-8 to
// U+FFFD. Returns the input when it needs none of that.
static gal_str gal_cpre_(gal_t *t, gal_str in)
{
    u8 const *s = (u8 const *)in.data;
    iz n = in.len, i = 0;
    while (i < n) {
        u8 c = s[i];
        if (c == '\r' || c == '\f' || c == 0) break;
        if (c >= 0x80) {
            iz j = i;
            if (gal_utf8_(s, n, &j) == 0xfffd && !(j - i == 3 && s[i] == 0xef)) break;
            i = j;
            continue;
        }
        i++;
    }
    if (i == n) return in;
    gal_buf b = {0, 0, 0};
    GROW(t, b.data, b.cap, n + 16);
    gal_bput_(t, &b, (char const *)s, i);
    char u[4];
    while (i < n) {
        u8 c = s[i];
        if (c == '\r') { gal_bputc_(t, &b, '\n'); i += (i + 1 < n && s[i+1] == '\n') ? 2 : 1; continue; }
        if (c == '\f') { gal_bputc_(t, &b, '\n'); i++; continue; }
        if (c == 0) { gal_bput_(t, &b, u, gal_utf8enc_(0xfffd, u)); i++; continue; }
        if (c >= 0x80) {
            iz j = i;
            i32 cp = gal_utf8_(s, n, &j);
            gal_bput_(t, &b, u, gal_utf8enc_(cp, u));
            i = j;
            continue;
        }
        gal_bputc_(t, &b, (char)c);
        i++;
    }
    gal_str r = {b.data, b.len};
    return r;
}

// Tokenize all of src; the token array ends with an EOF token. Opening
// tokens get their match (an explicit stack, no recursion).
static gal_ctoks *gal_ctokenize_(gal_t *t, gal_str src, b32 urange)
{
    gal_ctz z;
    gal_zero_(&z, (iz)sizeof(z));
    z.t = t;
    src = gal_cpre_(t, src);
    z.s = (u8 const *)src.data;
    z.n = src.len;
    z.urange = urange;
    GROW(t, z.tok, z.ctok, 16 + src.len / 3);
    while (z.i < z.n) {
        iz pos = z.i;
        i32 c = z.s[z.i];
        // comments
        if (c == '/' && gal_cat_(&z, 1) == '*') {
            z.i += 2;
            while (z.i < z.n && !(z.s[z.i] == '*' && gal_cat_(&z, 1) == '/')) z.i++;
            z.i = z.i < z.n ? z.i + 2 : z.n;
            continue;
        }
        if (gal_cws_(c)) {
            while (z.i < z.n && gal_cws_(z.s[z.i])) z.i++;
            gal_ctpush_(&z, GAL_T_WS, pos);
        } else if (c == '"' || c == '\'') {
            z.i++;
            gal_cstring_(&z, pos, c);
        } else if (c == '#') {
            if (z.i + 1 < z.n && (gal_cname_(z.s[z.i+1]) || gal_cvalidesc_(&z, 1))) {
                z.i++;
                b32 id = gal_cstartsident_(&z, 0);
                gal_str name = gal_cname_seq_(&z);
                gal_ctok *k = gal_ctpush_(&z, GAL_T_HASH, pos);
                k->s = name;
                if (id) k->flags |= GAL_TF_ID;
            } else {
                z.i++;
                gal_ctok *k = gal_ctpush_(&z, GAL_T_DELIM, pos);
                k->s.data = (char const *)z.s + pos; k->s.len = 1;
            }
        } else if (c == '(' || c == ')' || c == '[' || c == ']' || c == '{' || c == '}' ||
                   c == ',' || c == ':' || c == ';') {
            z.i++;
            i32 ty = c == '(' ? GAL_T_LPAREN : c == ')' ? GAL_T_RPAREN : c == '[' ? GAL_T_LBRACKET :
                     c == ']' ? GAL_T_RBRACKET : c == '{' ? GAL_T_LBRACE : c == '}' ? GAL_T_RBRACE :
                     c == ',' ? GAL_T_COMMA : c == ':' ? GAL_T_COLON : GAL_T_SEMICOLON;
            gal_ctpush_(&z, ty, pos);
        } else if ((c == '+' || c == '.') && gal_cstartsnum_(&z, 0)) {
            gal_cnumeric_(&z, pos);
        } else if (c == '-') {
            if (gal_cstartsnum_(&z, 0)) gal_cnumeric_(&z, pos);
            else if (gal_cat_(&z, 1) == '-' && gal_cat_(&z, 2) == '>') { z.i += 3; gal_ctpush_(&z, GAL_T_CDC, pos); }
            else if (gal_cstartsident_(&z, 0)) gal_cidentlike_(&z, pos);
            else { z.i++; gal_ctok *k = gal_ctpush_(&z, GAL_T_DELIM, pos); k->s.data = "-"; k->s.len = 1; }
        } else if (c == '<' && gal_cat_(&z, 1) == '!' && gal_cat_(&z, 2) == '-' && gal_cat_(&z, 3) == '-') {
            z.i += 4;
            gal_ctpush_(&z, GAL_T_CDO, pos);
        } else if (c == '@' && gal_cstartsident_(&z, 1)) {
            z.i++;
            gal_str name = gal_cname_seq_(&z);
            gal_ctok *k = gal_ctpush_(&z, GAL_T_ATKEYWORD, pos);
            k->s = name;
        } else if (c == '\\') {
            if (gal_cvalidesc_(&z, 0)) gal_cidentlike_(&z, pos);
            else { z.i++; gal_ctok *k = gal_ctpush_(&z, GAL_T_DELIM, pos); k->s.data = "\\"; k->s.len = 1; }
        } else if (gal_isdigit_(c)) {
            gal_cnumeric_(&z, pos);
        } else if (gal_cnamestart_(c)) {
            if (z.urange && (c|32) == 'u' && gal_cat_(&z, 1) == '+' && gal_curange_(&z, pos)) {
            } else gal_cidentlike_(&z, pos);
        } else if ((c == '~' || c == '|' || c == '^' || c == '$' || c == '*') && gal_cat_(&z, 1) == '=') {
            z.i += 2;
            gal_ctpush_(&z, c == '~' ? GAL_T_INCLUDES : c == '|' ? GAL_T_DASHMATCH :
                            c == '^' ? GAL_T_PREFIX : c == '$' ? GAL_T_SUFFIX : GAL_T_SUBSTRING, pos);
        } else if (c == '|' && gal_cat_(&z, 1) == '|') {
            z.i += 2;
            gal_ctpush_(&z, GAL_T_COLUMN, pos);
        } else {
            iz j = z.i;
            gal_utf8_(z.s, z.n, &j);
            z.i = j;
            gal_ctok *k = gal_ctpush_(&z, GAL_T_DELIM, pos);
            k->s.data = (char const *)z.s + pos;
            k->s.len = j - pos;
        }
        gal_ctok *last = &z.tok[z.ntok - 1];
        last->len = (i32)(z.i - pos);
    }
    gal_ctok *e = gal_ctpush_(&z, GAL_T_EOF, z.n);
    e->len = 0;

    // Match brackets. A closing token that does not match the innermost
    // open one is an ordinary token inside it; at the top level it is
    // unmatched. Unclosed openers match the EOF token.
    i32 *stack = 0, ns = 0, cs = 0;
    for (i32 i = 0; i < z.ntok; i++) {
        gal_ctok *k = &z.tok[i];
        i32 ty = k->type;
        if (ty == GAL_T_LBRACE || ty == GAL_T_LBRACKET || ty == GAL_T_LPAREN || ty == GAL_T_FUNCTION) {
            *PUSH(t, stack, ns, cs) = i;
        } else if (ty == GAL_T_RBRACE || ty == GAL_T_RBRACKET || ty == GAL_T_RPAREN) {
            if (!ns) { k->flags |= GAL_TF_UNMATCHED; continue; }
            i32 o = z.tok[stack[ns-1]].type;
            i32 want = o == GAL_T_LBRACE ? GAL_T_RBRACE : o == GAL_T_LBRACKET ? GAL_T_RBRACKET : GAL_T_RPAREN;
            if (ty == want) z.tok[stack[--ns]].match = i;
            else k->flags |= GAL_TF_UNMATCHED;   // an ordinary token, but an error
        } else if (ty != GAL_T_URANGE) {
            k->match = 0;
        }
    }
    while (ns) z.tok[stack[--ns]].match = z.ntok - 1;

    gal_ctoks *r = NEW(t, 1, gal_ctoks);
    r->src = src;
    r->t = z.tok;
    r->n = z.ntok;
    return r;
}

// The index after the component value starting at i (bounded by end).
static i32 gal_cnext_(gal_ctoks const *ts, i32 i, i32 end)
{
    i32 ty = ts->t[i].type;
    if (ty == GAL_T_LBRACE || ty == GAL_T_LBRACKET || ty == GAL_T_LPAREN || ty == GAL_T_FUNCTION) {
        i32 m = ts->t[i].match;
        i32 nx = m + (ts->t[m].type == GAL_T_EOF ? 0 : 1);
        return nx > end ? end : nx;
    }
    return i + 1;
}

// ----------------------------------------------------------------------
// CSS syntax: rules and declarations
// ----------------------------------------------------------------------

typedef struct {
    gal_t *t;
    gal_ctoks const *ts;
    gal_cssnode *v;  i32 n, cap;
} gal_cpar;

static gal_cssnode *gal_cnode_(gal_cpar *p, i32 kind)
{
    gal_cssnode *c = PUSH(p->t, p->v, p->n, p->cap);
    c->kind = (u8)kind;
    c->blk = -1;
    return c;
}

static void gal_cerror_(gal_cpar *p, gal_str kind)
{
    gal_cssnode *c = gal_cnode_(p, GAL_CN_ERROR);
    c->name = kind;
}

// The end of a {} block's contents starting at the brace at i.
static i32 gal_cblockend_(gal_ctoks const *ts, i32 i, i32 end)
{
    i32 m = ts->t[i].match;
    return m > end ? end : m;
}

// An at-rule at i; returns the index after it. nested: a } ends it too.
static i32 gal_catrule_(gal_cpar *p, i32 i, i32 end, b32 stopsemi)
{
    gal_ctoks const *ts = p->ts;
    gal_cssnode *c = gal_cnode_(p, GAL_CN_AT);
    c->name = ts->t[i].s;
    i32 at = (i32)(c - p->v);
    i++;
    i32 pre = i;
    while (i < end) {
        i32 ty = ts->t[i].type;
        if (ty == GAL_T_SEMICOLON && stopsemi) {
            p->v[at].pre = pre; p->v[at].npre = i - pre;
            return i + 1;
        }
        if (ty == GAL_T_LBRACE) {
            i32 be = gal_cblockend_(ts, i, end);
            p->v[at].pre = pre; p->v[at].npre = i - pre;
            p->v[at].hasblock = 1;
            p->v[at].blk = i + 1; p->v[at].nblk = be - (i + 1);
            return be < end ? be + 1 : end;
        }
        i = gal_cnext_(ts, i, end);
    }
    p->v[at].pre = pre; p->v[at].npre = i - pre;
    return end;
}

// A qualified rule at i. nested: a ; before the block ends it (an error).
static i32 gal_cqualified_(gal_cpar *p, i32 i, i32 end, b32 nested)
{
    gal_ctoks const *ts = p->ts;
    i32 pre = i;
    while (i < end) {
        i32 ty = ts->t[i].type;
        if (ty == GAL_T_SEMICOLON && nested) {
            gal_cerror_(p, S("invalid"));
            return i + 1;
        }
        if (ty == GAL_T_LBRACE) {
            i32 be = gal_cblockend_(ts, i, end);
            gal_cssnode *c = gal_cnode_(p, GAL_CN_QUALIFIED);
            c->pre = pre; c->npre = i - pre;
            c->blk = i + 1; c->nblk = be - (i + 1);
            return be < end ? be + 1 : end;
        }
        i = gal_cnext_(ts, i, end);
    }
    gal_cerror_(p, S("invalid"));
    return end;
}

// A declaration from tokens [i, end): name, colon, value. Returns 1 and
// adds the node, or 0 (nothing added) when it is not a declaration.
// noblock: a value with a top-level {} block is not a declaration
// (unless a custom property), as nested blocks want.
static b32 gal_cdecl_(gal_cpar *p, i32 i, i32 end, b32 noblock)
{
    gal_ctoks const *ts = p->ts;
    if (i >= end || ts->t[i].type != GAL_T_IDENT) return 0;
    gal_str name = ts->t[i].s;
    i++;
    while (i < end && ts->t[i].type == GAL_T_WS) i++;
    if (i >= end || ts->t[i].type != GAL_T_COLON) return 0;
    i++;
    i32 vb = i, ve = end;
    // !important: the last two non-whitespace tokens
    b32 imp = 0;
    {
        i32 k = ve - 1;
        while (k >= vb && ts->t[k].type == GAL_T_WS) k--;
        if (k >= vb && ts->t[k].type == GAL_T_IDENT && gal_strieq_(ts->t[k].s, S("important"))) {
            i32 j = k - 1;
            while (j >= vb && ts->t[j].type == GAL_T_WS) j--;
            if (j >= vb && ts->t[j].type == GAL_T_DELIM && ts->t[j].s.len == 1 && ts->t[j].s.data[0] == '!') {
                imp = 1;
                ve = j;
            }
        }
    }
    if (noblock && !(name.len >= 2 && name.data[0] == '-' && name.data[1] == '-')) {
        for (i32 k = vb; k < ve; k = gal_cnext_(ts, k, ve)) {
            if (ts->t[k].type == GAL_T_LBRACE) return 0;
        }
    }
    gal_cssnode *c = gal_cnode_(p, GAL_CN_DECL);
    c->name = name;
    c->important = (u8)imp;
    c->pre = vb;
    c->npre = ve - vb;
    return 1;
}

// The end of the run of component values from i up to a top-level ;
static i32 gal_cuntilsemi_(gal_ctoks const *ts, i32 i, i32 end)
{
    while (i < end && ts->t[i].type != GAL_T_SEMICOLON) i = gal_cnext_(ts, i, end);
    return i;
}

static void gal_cparse_(gal_cpar *p, i32 beg, i32 end, i32 what)
{
    gal_ctoks const *ts = p->ts;
    i32 i = beg;
    switch (what) {
    case GAL_CP_STYLESHEET:
    case GAL_CP_RULES:
        while (i < end) {
            i32 ty = ts->t[i].type;
            if (ty == GAL_T_WS) { i++; continue; }
            if ((ty == GAL_T_CDO || ty == GAL_T_CDC) && what == GAL_CP_STYLESHEET) { i++; continue; }
            if (ty == GAL_T_ATKEYWORD) { i = gal_catrule_(p, i, end, 1); continue; }
            i = gal_cqualified_(p, i, end, 0);
        }
        break;
    case GAL_CP_DECLS:
        while (i < end) {
            i32 ty = ts->t[i].type;
            if (ty == GAL_T_WS || ty == GAL_T_SEMICOLON) { i++; continue; }
            if (ty == GAL_T_ATKEYWORD) { i = gal_catrule_(p, i, end, 1); continue; }
            i32 e = gal_cuntilsemi_(ts, i, end);
            if (ty != GAL_T_IDENT || !gal_cdecl_(p, i, e, 0)) gal_cerror_(p, S("invalid"));
            i = e;
        }
        break;
    case GAL_CP_BLOCK:
        while (i < end) {
            i32 ty = ts->t[i].type;
            if (ty == GAL_T_WS || ty == GAL_T_SEMICOLON) { i++; continue; }
            if (ty == GAL_T_ATKEYWORD) { i = gal_catrule_(p, i, end, 1); continue; }
            if (ty == GAL_T_IDENT) {
                i32 e = gal_cuntilsemi_(ts, i, end);
                if (gal_cdecl_(p, i, e, 1)) { i = e; continue; }
            }
            i = gal_cqualified_(p, i, end, 1);
        }
        break;
    case GAL_CP_RULE: {
        while (i < end && ts->t[i].type == GAL_T_WS) i++;
        if (i >= end) { gal_cerror_(p, S("empty")); return; }
        i32 n0 = p->n;
        if (ts->t[i].type == GAL_T_ATKEYWORD) i = gal_catrule_(p, i, end, 1);
        else i = gal_cqualified_(p, i, end, 0);
        if (p->n > n0 && p->v[p->n-1].kind == GAL_CN_ERROR) return;
        while (i < end && ts->t[i].type == GAL_T_WS) i++;
        if (i < end) { p->n = n0; gal_cerror_(p, S("extra-input")); }
        break;
    }
    case GAL_CP_DECL:
        while (i < end && ts->t[i].type == GAL_T_WS) i++;
        if (i >= end) { gal_cerror_(p, S("empty")); return; }
        if (!gal_cdecl_(p, i, end, 0)) gal_cerror_(p, S("invalid"));
        break;
    }
}

typedef struct {
    gal_t *t;
    gal_str src;
    b32 urange;
    gal_ctoks *out;
    gal_ctoks const *ts;
    i32 beg, end, what, n;
    gal_cssnode *nodes;
} gal_cssjob;

static void gal_csstokjob_(void *arg)
{
    gal_cssjob *j = (gal_cssjob *)arg;
    j->out = gal_ctokenize_(j->t, j->src, j->urange);
}

gal_ctoks *gal_css_tokenize(gal_ctx *cx, gal_arena *a, gal_str css, int32_t urange)
{
    if (!cx || !a) return 0;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = a;
    gal_cssjob j;
    gal_zero_(&j, (iz)sizeof(j));
    j.t = &t;
    j.src = css;
    j.urange = urange;
    if (!gal_run_(&t, &cx->host, gal_csstokjob_, &j)) return 0;
    return j.out;
}

static void gal_cssparsejob_(void *arg)
{
    gal_cssjob *j = (gal_cssjob *)arg;
    gal_cpar p;
    gal_zero_(&p, (iz)sizeof(p));
    p.t = j->t;
    p.ts = j->ts;
    gal_cparse_(&p, j->beg, j->end, j->what);
    j->nodes = p.v;
    j->n = p.n;
}

int32_t gal_css_parse(gal_ctx *cx, gal_arena *a, gal_ctoks const *ts, int32_t beg,
                      int32_t end, int32_t what, gal_cssnode **out)
{
    if (out) *out = 0;
    if (!cx || !a || !ts || beg < 0 || end > ts->n || beg > end) return -1;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = a;
    gal_cssjob j;
    gal_zero_(&j, (iz)sizeof(j));
    j.t = &t;
    j.ts = ts;
    j.beg = beg;
    j.end = end;
    j.what = what;
    if (!gal_run_(&t, &cx->host, gal_cssparsejob_, &j)) return -1;
    if (out) *out = j.nodes;
    return j.n;
}

// ----------------------------------------------------------------------
// An+B
// ----------------------------------------------------------------------

// Parse an integer from s (digits only, optional sign handled by caller);
// 0 when s is not all digits. Values saturate.
static b32 gal_digits_(gal_str s, i32 *v)
{
    if (s.len <= 0) return 0;
    i64 r = 0;
    for (iz i = 0; i < s.len; i++) {
        if (!gal_isdigit_(s.data[i])) return 0;
        if (r < 1000000000) r = r * 10 + (s.data[i] - '0');
    }
    *v = (i32)r;
    return 1;
}

static i32 gal_clampi_(f64 v)
{
    if (v > 2147483647.0) return 2147483647;
    if (v < -2147483648.0) return (i32)-2147483647 - 1;
    return (i32)v;
}

int32_t gal_css_anb(gal_ctoks const *ts, int32_t beg, int32_t end, int32_t *pa, int32_t *pb)
{
    if (!ts) return 0;
    gal_ctok const *T = ts->t;
    i32 i = beg;
    i32 a = 0, b = 0;
#define WS_() while (i < end && T[i].type == GAL_T_WS) i++
    WS_();
    if (i >= end) return 0;
    gal_ctok const *k = &T[i];
    // the n part and what follows it: "n", "n-", "n- B", "n + B", "n -B", "n-B"
    // handled by examining the ident after the A part.
    i32 sign = 1;
    gal_str id = {0, 0};
    b32 haveid = 0;
    if (k->type == GAL_T_NUMBER) {
        if (!(k->flags & GAL_TF_INTEGER)) return 0;
        i++; WS_();
        if (i != end) return 0;
        *pa = 0; *pb = gal_clampi_(k->num);
        return 1;
    }
    if (k->type == GAL_T_IDENT) {
        if (gal_strieq_(k->s, S("odd"))) { i++; WS_(); if (i != end) return 0; *pa = 2; *pb = 1; return 1; }
        if (gal_strieq_(k->s, S("even"))) { i++; WS_(); if (i != end) return 0; *pa = 2; *pb = 0; return 1; }
        id = k->s;
        haveid = 1;
        if (id.len && id.data[0] == '-') { a = -1; id.data++; id.len--; }
        else a = 1;
        i++;
    } else if (k->type == GAL_T_DELIM && k->s.data[0] == '+' && i + 1 < end && T[i+1].type == GAL_T_IDENT) {
        id = T[i+1].s;
        if (id.len && id.data[0] == '-') return 0;
        haveid = 1;
        a = 1;
        i += 2;
    } else if (k->type == GAL_T_DIMENSION) {
        if (!(k->flags & GAL_TF_INTEGER)) return 0;
        a = gal_clampi_(k->num);
        id = k->s;
        haveid = 1;
        i++;
    } else {
        return 0;
    }
    if (!haveid || !id.len || (id.data[0] | 32) != 'n') return 0;
    // after the n: "", "-", "-<digits>"
    gal_str rest = {id.data + 1, id.len - 1};
    if (rest.len == 0) {
        WS_();
        if (i == end) { *pa = a; *pb = 0; return 1; }
        k = &T[i];
        if (k->type == GAL_T_NUMBER && (k->flags & GAL_TF_INTEGER)) {
            // signed integer required: its representation starts with + or -
            char c0 = ts->src.data[k->pos];
            if (c0 != '+' && c0 != '-') return 0;
            b = gal_clampi_(k->num);
            i++; WS_();
            if (i != end) return 0;
            *pa = a; *pb = b; return 1;
        }
        if (k->type == GAL_T_DELIM && (k->s.data[0] == '+' || k->s.data[0] == '-')) {
            sign = k->s.data[0] == '-' ? -1 : 1;
            i++; WS_();
            if (i >= end) return 0;
            k = &T[i];
            if (k->type != GAL_T_NUMBER || !(k->flags & GAL_TF_INTEGER)) return 0;
            char c0 = ts->src.data[k->pos];
            if (c0 == '+' || c0 == '-') return 0;
            b = sign * gal_clampi_(k->num);
            i++; WS_();
            if (i != end) return 0;
            *pa = a; *pb = b; return 1;
        }
        return 0;
    }
    if (rest.data[0] != '-') return 0;
    if (rest.len == 1) {
        WS_();
        if (i >= end) return 0;
        k = &T[i];
        if (k->type != GAL_T_NUMBER || !(k->flags & GAL_TF_INTEGER)) return 0;
        char c0 = ts->src.data[k->pos];
        if (c0 == '+' || c0 == '-') return 0;
        b = -gal_clampi_(k->num);
        i++; WS_();
        if (i != end) return 0;
        *pa = a; *pb = b; return 1;
    }
    gal_str digs = {rest.data + 1, rest.len - 1};
    i32 v;
    if (!gal_digits_(digs, &v)) return 0;
    WS_();
    if (i != end) return 0;
    *pa = a; *pb = -v;
    return 1;
#undef WS_
}
// ----------------------------------------------------------------------
// The hosted layer: malloc, files, pthreads
// ----------------------------------------------------------------------
#ifdef GALLEY_HOSTED
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>

static void *gal_hostgrow_(void *ctx, iz *size)
{
    iz want = *size, block = (iz)(uintptr_t)ctx;
    if (want < block) want = block;
    void *p = malloc((size_t)want);
    if (p) *size = want;
    return p;
}

static void gal_hostdrop_(void *ctx, void *p, iz size)
{
    (void)ctx;
    (void)size;
    free(p);
}

gal_arena gal_newarena(ptrdiff_t blocksize)
{
    gal_arena a;
    gal_zero_(&a, (iz)sizeof(a));
    a.grow = gal_hostgrow_;
    a.drop = gal_hostdrop_;
    a.ctx  = (void *)(uintptr_t)(blocksize > 4096 ? blocksize : 4096);
    return a;
}

gal_str gal_readfile(gal_arena *a, char const *path)
{
    gal_str r = {0, 0};
    FILE *f = fopen(path, "rb");
    if (!f) return r;
    iz cap = 1 << 16, len = 0;
    char *buf = (char *)gal_alloc(a, cap, 16);
    while (buf) {
        size_t n = fread(buf + len, 1, (size_t)(cap - len), f);
        len += (iz)n;
        if (len < cap) break;
        char *nb = (char *)gal_alloc(a, cap*2, 16);
        if (nb) gal_cpy_(nb, buf, len);
        buf = nb;
        cap *= 2;
    }
    if (buf && !ferror(f)) {
        r.data = buf;
        r.len = len;
    }
    fclose(f);
    return r;
}

// gal_hostthreads: each run makes its threads and joins them; jobs are
// taken from a shared counter. Runs are few (a handful per document
// stage), so thread creation is not worth a pool's complexity.
long sysconf(int);
typedef struct {
    pthread_mutex_t take;
    i32 n;
} gal_hpool;

typedef struct {
    gal_hpool *p;
    void (*job)(void *, i32, i32);
    void *arg;
    i32   n, *next, w;
} gal_hrun;

static void *gal_hwork_(void *arg)
{
    gal_hrun *r = (gal_hrun *)arg;
    for (;;) {
        pthread_mutex_lock(&r->p->take);
        i32 i = (*r->next)++;
        pthread_mutex_unlock(&r->p->take);
        if (i >= r->n) break;
        r->job(r->arg, i, r->w);
    }
    return 0;
}

static void gal_hrunall_(void *ctx, i32 n, void (*job)(void *, i32, i32), void *arg)
{
    gal_hpool *p = (gal_hpool *)ctx;
    i32 nt = p->n < n ? p->n : n, next = 0;
    gal_hrun r[64];
    pthread_t t[64];
    b32 made[64] = {0};
    for (i32 k = 0; k < nt; k++) {
        r[k].p = p; r[k].job = job; r[k].arg = arg; r[k].n = n; r[k].next = &next; r[k].w = k;
        if (k) made[k] = !pthread_create(&t[k], 0, gal_hwork_, &r[k]);
    }
    gal_hwork_(&r[0]);   // this thread too (and any work a thread failed to take)
    for (i32 k = 1; k < nt; k++) if (made[k]) pthread_join(t[k], 0);
}

void gal_hostthreads(gal_ctx *cx, int32_t n)
{
    if (!cx) return;
    if (n <= 0) n = (i32)sysconf(84);   // _SC_NPROCESSORS_ONLN (Linux)
    if (n > 64) n = 64;
    if (n < 2) { gal_threads(cx, 0); return; }
    gal_hpool *p = (gal_hpool *)gal_alloc(cx->arena, (iz)sizeof(gal_hpool), (iz)gal_alignof_(gal_hpool));
    if (!p) return;
    pthread_mutex_init(&p->take, 0);
    p->n = n;
    gal_workers w;
    w.run = gal_hrunall_;
    w.ctx = p;
    w.nworkers = n;
    gal_threads(cx, &w);
}
#endif  // GALLEY_HOSTED

#undef i8
#undef i16
#undef i32
#undef i64
#undef u8
#undef u16
#undef u32
#undef u64
#undef iz
#undef uz
#undef b32
#undef f32
#undef f64
#undef countof
#undef S
#if defined(__GNUC__) && !defined(__clang__)
#  pragma GCC diagnostic pop
#endif
#endif  // GALLEY_IMPLEMENTATION
