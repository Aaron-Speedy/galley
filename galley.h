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
#define GAL_KWS_OBJECTFIT(X) X(OBJECTFIT, FILL, "fill") X(OBJECTFIT, CONTAIN, "contain") \
    X(OBJECTFIT, COVER, "cover") X(OBJECTFIT, NONE, "none") X(OBJECTFIT, SCALE_DOWN, "scale-down")
#define GAL_KWS_TEXTOVERFLOW(X) X(TEXTOVERFLOW, CLIP, "clip") X(TEXTOVERFLOW, ELLIPSIS, "ellipsis")
#define GAL_KWS_POINTEREVENTS(X) X(POINTEREVENTS, AUTO, "auto") X(POINTEREVENTS, NONE, "none")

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
enum { GAL_KWS_TEXTOVERFLOW(GAL_KWENUM_) };
enum { GAL_KWS_POINTEREVENTS(GAL_KWENUM_) };
// Custom display types registered with gal_ext_display are numbered from
// GAL_DISPLAY_CUSTOM up.
#define GAL_DISPLAY_CUSTOM 64

// Grid track sizes: min and max sizing functions (for a plain size, both
// the same; fit-content(x) is min auto, max fit-content with arg).
typedef struct { gal_len min, max; } gal_track;
// A track list (grid-template-rows/columns, grid-auto-*). Line names are
// atoms of the document. A repeat(auto-fill|auto-fit, ...) is stored as
// the tracks [rep, rep+nrep) with autorep set; layout repeats them.
typedef struct {
    gal_track const *t;      int32_t n;
    gal_atom  const *names;  // names[k*maxnames ..]: names of line k
    int32_t   const *nnames; // count of names per line (n+1 lines)
    int32_t   maxnames;
    int32_t   rep, nrep;
    int32_t   autorep;       // 0 none, 1 auto-fill, 2 auto-fit
    int32_t   subgrid;
} gal_tracks;
// grid-template-areas, resolved to rectangles (lines are 1-based).
typedef struct { gal_atom name; int32_t row0, col0, row1, col1; } gal_area;
// A grid placement (grid-row-start and the like).
enum { GAL_GRIDLINE_AUTO, GAL_GRIDLINE_LINE, GAL_GRIDLINE_SPAN };
typedef struct { int32_t kind, n; gal_atom name; } gal_gridline;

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
    gal_color color, background_color;
    float   border_radius[4];        // data only (px of horizontal radii)
    uint8_t object_fit, pointer_events, text_overflow, pad0;

    // fonts
    gal_str const *font_family; int32_t nfont_family;
    float   font_size;               // px
    int32_t font_weight;             // 1..1000
    uint8_t font_style, pad1[3];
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
    gal_str list_style_image;        // url, or empty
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

// Parse a color (CSS Color 4: named, hex, rgb(), hsl(), hwb(), lab(),
// lch(), oklab(), oklch(), color()) for tools and tests. Returns 1 when
// valid; *out is the color resolved to sRGB. When serial is not null, the
// color's CSS serialization (as Color 4 specifies, in its own space) is
// written to serial (cut at cap) and its length stored in *nserial.
int32_t gal_parse_color(gal_ctx *, gal_str css, gal_color *out,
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

// ----------------------------------------------------------------------
// Layout
// ----------------------------------------------------------------------

typedef struct gal_lctx gal_lctx;

// A custom display type's layout (gal_ext_display): lay out the children
// of box within the available inline size, place them with
// gal_place_child, and store the content size in *w and *h. availh is
// the definite block size, or a negative number when it is not known.
typedef void (*gal_layoutfn)(void *ctx, gal_lctx *, int32_t box,
                             float availw, float availh, float *w, float *h);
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

static b32 gal_compileua_(gal_ctx *cx);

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
    struct gal_sstate_ *style;          // style state (gal_style)
    struct gal_extrasheet *extra;       // sheets from gal_add_sheet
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
    if (!gal_compileua_(cx)) return 0;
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
// Math, without libm: the same results on every platform
// ----------------------------------------------------------------------

typedef union { f64 f; u64 u; } gal_f64bits;

static f64 gal_fabs_(f64 x) { return x < 0 ? -x : x; }
static b32 gal_isnan_(f64 x) { return x != x; }
static b32 gal_isinf_(f64 x) { return !gal_isnan_(x) && gal_isnan_(x - x); }
static f64 gal_inf_(void) { gal_f64bits b; b.u = 0x7ff0000000000000ull; return b.f; }
static f64 gal_nan_(void) { gal_f64bits b; b.u = 0x7ff8000000000000ull; return b.f; }

// x = m * 2^e with m in [0.5, 1).
static f64 gal_frexp_(f64 x, i32 *e)
{
    gal_f64bits b;
    b.f = x;
    i32 ex = (i32)(b.u >> 52 & 0x7ff);
    if (!ex) {   // subnormal or zero
        if (x == 0) { *e = 0; return x; }
        x *= 18014398509481984.0;   // 2^54
        b.f = x;
        ex = (i32)(b.u >> 52 & 0x7ff) - 54;
    }
    *e = ex - 1022;
    b.u = (b.u & ~(0x7ffull << 52)) | (1022ull << 52);
    return b.f;
}

static f64 gal_ldexp_(f64 x, i32 e)
{
    while (e > 1000) { x *= 1.0715086071862673e301; e -= 1000; }   // 2^1000
    while (e < -1000) { x *= 9.332636185032189e-302; e += 1000; }  // 2^-1000
    gal_f64bits b;
    b.u = (u64)(e + 1023) << 52;
    return x * b.f;
}

static f64 gal_floor_(f64 x)
{
    if (gal_isnan_(x) || gal_fabs_(x) >= 4503599627370496.0) return x;
    f64 t = (f64)(i64)x;
    return t > x ? t - 1 : t;
}
static f64 gal_ceil_(f64 x) { return -gal_floor_(-x); }
static f64 gal_trunc_(f64 x) { return x < 0 ? gal_ceil_(x) : gal_floor_(x); }

static f64 gal_sqrt_(f64 x)
{
    if (x <= 0 || gal_isnan_(x) || gal_isinf_(x)) return x == 0 ? x : x > 0 ? x : gal_nan_();
    i32 e;
    f64 m = gal_frexp_(x, &e);
    if (e & 1) { m *= 2; e--; }
    f64 r = gal_ldexp_(0.5 + 0.5 * m, e / 2);   // rough start
    for (i32 k = 0; k < 6; k++) r = 0.5 * (r + x / r);
    return r;
}

static f64 const gal_ln2_ = 0.69314718055994530942;
static f64 const gal_pi_ = 3.14159265358979323846;

static f64 gal_exp_(f64 x)
{
    if (gal_isnan_(x)) return x;
    if (x > 709.7) return gal_inf_();
    if (x < -745.2) return 0;
    f64 kf = gal_floor_(x / gal_ln2_ + 0.5);
    i32 k = (i32)kf;
    f64 r = x - kf * 0.6931471803691238 - kf * 1.9082149292705877e-10;
    // Taylor series of exp(r), |r| <= 0.35: 18 terms is past double precision
    f64 s = 1, term = 1;
    for (i32 n = 1; n < 18; n++) { term *= r / n; s += term; }
    return gal_ldexp_(s, k);
}

static f64 gal_log_(f64 x)
{
    if (gal_isnan_(x) || x < 0) return gal_nan_();
    if (x == 0) return -gal_inf_();
    if (gal_isinf_(x)) return x;
    i32 e;
    f64 m = gal_frexp_(x, &e);
    if (m < 0.70710678118654752) { m *= 2; e--; }
    // log(m) = 2 atanh((m-1)/(m+1))
    f64 z = (m - 1) / (m + 1), z2 = z * z, s = 0, p = z;
    for (i32 n = 1; n < 60; n += 2) { s += p / n; p *= z2; }
    return 2 * s + e * gal_ln2_;
}

static f64 gal_pow_(f64 x, f64 y)
{
    if (y == 0) return 1;
    if (gal_isnan_(x) || gal_isnan_(y)) return gal_nan_();
    if (x == 0) return y > 0 ? 0 : gal_inf_();
    b32 yint = gal_floor_(y) == y;
    if (x < 0) {
        if (!yint) return gal_nan_();
        f64 r = gal_exp_(y * gal_log_(-x));
        f64 half = y / 2;
        return gal_floor_(half) == half ? r : -r;
    }
    if (yint && gal_fabs_(y) <= 64) {   // exact for small integer powers
        f64 r = 1, b = x;
        u32 k = (u32)gal_fabs_(y);
        while (k) { if (k & 1) r *= b; b *= b; k >>= 1; }
        return y < 0 ? 1 / r : r;
    }
    return gal_exp_(y * gal_log_(x));
}

static f64 gal_cbrt_(f64 x)
{
    if (x == 0 || gal_isnan_(x) || gal_isinf_(x)) return x;
    f64 a = gal_fabs_(x);
    f64 r = gal_exp_(gal_log_(a) / 3);
    r = r - (r * r * r - a) / (3 * r * r);   // one Newton step
    return x < 0 ? -r : r;
}

// sin and cos on [-pi/4, pi/4] by Taylor series, after reduction.
static f64 gal_sinpoly_(f64 x)
{
    f64 x2 = x * x, s = x, t = x;
    for (i32 n = 1; n < 12; n++) { t *= -x2 / ((2*n) * (2*n + 1)); s += t; }
    return s;
}
static f64 gal_cospoly_(f64 x)
{
    f64 x2 = x * x, s = 1, t = 1;
    for (i32 n = 1; n < 12; n++) { t *= -x2 / ((2*n - 1) * (2*n)); s += t; }
    return s;
}
// quadrant q and remainder r with x = q pi/2 + r
static f64 gal_reduce_(f64 x, i64 *q)
{
    f64 k = gal_floor_(x / (gal_pi_ / 2) + 0.5);
    *q = (i64)k;
    return (x - k * 1.5707963267341256) - k * 6.077100506506192e-11;
}
static f64 gal_sin_(f64 x)
{
    if (gal_isnan_(x) || gal_isinf_(x)) return gal_nan_();
    i64 q;
    f64 r = gal_reduce_(x, &q);
    switch (q & 3) {
    case 0: return gal_sinpoly_(r);
    case 1: return gal_cospoly_(r);
    case 2: return -gal_sinpoly_(r);
    default: return -gal_cospoly_(r);
    }
}
static f64 gal_cos_(f64 x)
{
    if (gal_isnan_(x) || gal_isinf_(x)) return gal_nan_();
    i64 q;
    f64 r = gal_reduce_(x, &q);
    switch (q & 3) {
    case 0: return gal_cospoly_(r);
    case 1: return -gal_sinpoly_(r);
    case 2: return -gal_cospoly_(r);
    default: return gal_sinpoly_(r);
    }
}

static f64 gal_atan_(f64 x)
{
    if (gal_isnan_(x)) return x;
    b32 neg = x < 0;
    if (neg) x = -x;
    b32 inv = x > 1;
    if (inv) x = 1 / x;
    // reduce further: atan(x) = atan(c) + atan((x-c)/(1+xc)), c = 0.5
    f64 base = 0;
    if (x > 0.4142135623730950) {
        base = 0.46364760900080611621;   // atan(0.5)
        x = (x - 0.5) / (1 + 0.5 * x);
    }
    f64 x2 = x * x, s = 0, p = x;
    for (i32 n = 1; n < 80; n += 2) {
        f64 term = p / n;
        s += (n / 2) & 1 ? -term : term;
        p *= x2;
        if (gal_fabs_(p) < 1e-18) break;
    }
    f64 r = base + s;
    if (inv) r = gal_pi_ / 2 - r;
    return neg ? -r : r;
}

static f64 gal_atan2_(f64 y, f64 x)
{
    if (gal_isnan_(x) || gal_isnan_(y)) return gal_nan_();
    if (x == 0) {
        if (y == 0) return 0;
        return y > 0 ? gal_pi_ / 2 : -gal_pi_ / 2;
    }
    f64 a = gal_atan_(y / x);
    if (x < 0) a += y < 0 ? -gal_pi_ : gal_pi_;
    return a;
}

static f64 gal_asin_(f64 x)
{
    if (x < -1 || x > 1) return gal_nan_();
    if (x == 1) return gal_pi_ / 2;
    if (x == -1) return -gal_pi_ / 2;
    return gal_atan_(x / gal_sqrt_(1 - x * x));
}
static f64 gal_acos_(f64 x)
{
    if (x < -1 || x > 1) return gal_nan_();
    return gal_pi_ / 2 - gal_asin_(x);
}

static f64 gal_fmod_(f64 a, f64 b)
{
    if (b == 0 || gal_isnan_(a) || gal_isnan_(b) || gal_isinf_(a)) return gal_nan_();
    if (gal_isinf_(b)) return a;
    return a - gal_trunc_(a / b) * b;
}

static f32 gal_clampf_(f32 v, f32 lo, f32 hi) { return v < lo ? lo : v > hi ? hi : v; }

// ----------------------------------------------------------------------
// Units
// ----------------------------------------------------------------------

// Base types of CSS values (CSS Values 4, "types").
enum { GAL_TY_LENGTH, GAL_TY_ANGLE, GAL_TY_TIME, GAL_TY_FREQ, GAL_TY_RES,
       GAL_TY_FLEX, GAL_TY_PERCENT, GAL_TY_N };

// Units: name, base type, factor to the canonical unit (px, deg, s, Hz,
// dppx), and for relative lengths a nonzero code saying what they
// depend on (resolved at computed-value time).
enum {
    GAL_REL_NONE, GAL_REL_EM, GAL_REL_REM, GAL_REL_EX, GAL_REL_REX,
    GAL_REL_CH, GAL_REL_RCH, GAL_REL_CAP, GAL_REL_RCAP, GAL_REL_IC,
    GAL_REL_RIC, GAL_REL_LH, GAL_REL_RLH, GAL_REL_VW, GAL_REL_VH,
    GAL_REL_VMIN, GAL_REL_VMAX, GAL_REL_VI, GAL_REL_VB,
};
#define GAL_UNITS(X) \
    X(NONE, "",     GAL_TY_N,      1, NONE) \
    X(PX,   "px",   GAL_TY_LENGTH, 1, NONE) \
    X(CM,   "cm",   GAL_TY_LENGTH, 37.79527559055118, NONE) \
    X(MM,   "mm",   GAL_TY_LENGTH, 3.779527559055118, NONE) \
    X(Q,    "q",    GAL_TY_LENGTH, 0.9448818897637795, NONE) \
    X(IN,   "in",   GAL_TY_LENGTH, 96, NONE) \
    X(PT,   "pt",   GAL_TY_LENGTH, 1.3333333333333333, NONE) \
    X(PC,   "pc",   GAL_TY_LENGTH, 16, NONE) \
    X(EM,   "em",   GAL_TY_LENGTH, 1, EM) \
    X(REM,  "rem",  GAL_TY_LENGTH, 1, REM) \
    X(EX,   "ex",   GAL_TY_LENGTH, 1, EX) \
    X(REX,  "rex",  GAL_TY_LENGTH, 1, REX) \
    X(CH,   "ch",   GAL_TY_LENGTH, 1, CH) \
    X(RCH,  "rch",  GAL_TY_LENGTH, 1, RCH) \
    X(CAP,  "cap",  GAL_TY_LENGTH, 1, CAP) \
    X(RCAP, "rcap", GAL_TY_LENGTH, 1, RCAP) \
    X(IC,   "ic",   GAL_TY_LENGTH, 1, IC) \
    X(RIC,  "ric",  GAL_TY_LENGTH, 1, RIC) \
    X(LH,   "lh",   GAL_TY_LENGTH, 1, LH) \
    X(RLH,  "rlh",  GAL_TY_LENGTH, 1, RLH) \
    X(VW,   "vw",   GAL_TY_LENGTH, 1, VW) \
    X(VH,   "vh",   GAL_TY_LENGTH, 1, VH) \
    X(VMIN, "vmin", GAL_TY_LENGTH, 1, VMIN) \
    X(VMAX, "vmax", GAL_TY_LENGTH, 1, VMAX) \
    X(VI,   "vi",   GAL_TY_LENGTH, 1, VI) \
    X(VB,   "vb",   GAL_TY_LENGTH, 1, VB) \
    X(SVW,  "svw",  GAL_TY_LENGTH, 1, VW) X(SVH, "svh", GAL_TY_LENGTH, 1, VH) \
    X(LVW,  "lvw",  GAL_TY_LENGTH, 1, VW) X(LVH, "lvh", GAL_TY_LENGTH, 1, VH) \
    X(DVW,  "dvw",  GAL_TY_LENGTH, 1, VW) X(DVH, "dvh", GAL_TY_LENGTH, 1, VH) \
    X(SVMIN, "svmin", GAL_TY_LENGTH, 1, VMIN) X(SVMAX, "svmax", GAL_TY_LENGTH, 1, VMAX) \
    X(LVMIN, "lvmin", GAL_TY_LENGTH, 1, VMIN) X(LVMAX, "lvmax", GAL_TY_LENGTH, 1, VMAX) \
    X(DVMIN, "dvmin", GAL_TY_LENGTH, 1, VMIN) X(DVMAX, "dvmax", GAL_TY_LENGTH, 1, VMAX) \
    X(SVI,  "svi",  GAL_TY_LENGTH, 1, VI) X(SVB, "svb", GAL_TY_LENGTH, 1, VB) \
    X(LVI,  "lvi",  GAL_TY_LENGTH, 1, VI) X(LVB, "lvb", GAL_TY_LENGTH, 1, VB) \
    X(DVI,  "dvi",  GAL_TY_LENGTH, 1, VI) X(DVB, "dvb", GAL_TY_LENGTH, 1, VB) \
    X(DEG,  "deg",  GAL_TY_ANGLE,  1, NONE) \
    X(GRAD, "grad", GAL_TY_ANGLE,  0.9, NONE) \
    X(RAD,  "rad",  GAL_TY_ANGLE,  57.29577951308232, NONE) \
    X(TURN, "turn", GAL_TY_ANGLE,  360, NONE) \
    X(S,    "s",    GAL_TY_TIME,   1, NONE) \
    X(MS,   "ms",   GAL_TY_TIME,   0.001, NONE) \
    X(HZ,   "hz",   GAL_TY_FREQ,   1, NONE) \
    X(KHZ,  "khz",  GAL_TY_FREQ,   1000, NONE) \
    X(DPPX, "dppx", GAL_TY_RES,    1, NONE) \
    X(X,    "x",    GAL_TY_RES,    1, NONE) \
    X(DPI,  "dpi",  GAL_TY_RES,    0.010416666666666666, NONE) \
    X(DPCM, "dpcm", GAL_TY_RES,    0.026458333333333334, NONE) \
    X(FR,   "fr",   GAL_TY_FLEX,   1, NONE) \
    X(PCT,  "%",    GAL_TY_PERCENT, 1, NONE)

enum {
#define X(id, s, ty, f, rel) GAL_U_##id,
    GAL_UNITS(X)
#undef X
    GAL_U_COUNT,
    GAL_U_CUSTOM = 128,   // units from gal_ext_unit: GAL_U_CUSTOM + index
};
typedef struct { gal_str name; u8 type, rel; f64 factor; } gal_unitdef;
static gal_unitdef const gal_units_[] = {
#define X(id, s, ty, f, rel) {{s, (iz)sizeof(s)-1}, ty, GAL_REL_##rel, f},
    GAL_UNITS(X)
#undef X
};

// The unit with the name (ASCII case-insensitive), or -1.
static i32 gal_unitfind_(gal_str s)
{
    for (i32 i = 1; i < GAL_U_COUNT; i++) {
        if (gal_strieq_(gal_units_[i].name, s)) return i;
    }
    return -1;
}

// ----------------------------------------------------------------------
// Math functions: calc(), min(), max(), clamp() and the rest of Values 4
// ----------------------------------------------------------------------

// An expression is stored in postfix order: leaves push a value, an
// operator pops its arity and pushes its result. Evaluation needs only a
// stack of at most GAL_MAX_CALC entries; nothing recurses.
enum {
    GAL_C_LEAF,          // v in unit
    GAL_C_ADD, GAL_C_MUL, GAL_C_NEG, GAL_C_INV,
    GAL_C_MIN, GAL_C_MAX, GAL_C_CLAMP,
    GAL_C_ROUND,         // unit holds the strategy: 0 nearest, 1 up, 2 down, 3 to-zero
    GAL_C_MOD, GAL_C_REM,
    GAL_C_SIN, GAL_C_COS, GAL_C_TAN, GAL_C_ASIN, GAL_C_ACOS, GAL_C_ATAN, GAL_C_ATAN2,
    GAL_C_POW, GAL_C_SQRT, GAL_C_HYPOT, GAL_C_LOG, GAL_C_EXP, GAL_C_ABS, GAL_C_SIGN,
};
typedef struct { u8 op, unit; u16 arity; f64 v; } gal_cop;
struct gal_calc {
    gal_cop const *op;
    i32 n;
    u8  type;          // base type of the result (GAL_TY_), GAL_TY_N for numbers
    u8  haspct;
    u8  integer;       // round to an integer (in <integer> contexts)
};

// A type: exponents of each base type, and whether a percentage was
// resolved into it.
typedef struct { i8 e[GAL_TY_PERCENT]; u8 pct; u8 bad; } gal_ctype;

static gal_ctype gal_ctype_of_(i32 unit)
{
    gal_ctype t;
    gal_zero_(&t, (iz)sizeof(t));
    if (unit == GAL_U_NONE) return t;
    i32 ty = unit >= GAL_U_CUSTOM ? GAL_TY_LENGTH : gal_units_[unit].type;
    if (ty < GAL_TY_PERCENT) t.e[ty] = 1;
    return t;
}

static b32 gal_ctype_eq_(gal_ctype a, gal_ctype b)
{
    for (i32 i = 0; i < GAL_TY_PERCENT; i++) if (a.e[i] != b.e[i]) return 0;
    return 1;
}
static b32 gal_ctype_isnum_(gal_ctype a)
{
    for (i32 i = 0; i < GAL_TY_PERCENT; i++) if (a.e[i]) return 0;
    return 1;
}

// A value parser: tokens [i, end) of ts.
typedef struct gal_vp gal_vp;
struct gal_vp {
    gal_t *t;
    gal_ctx *cx;
    gal_ctoks const *ts;
    i32 i, end;
    i32 depth;
    // calc parsing
    gal_cop *ops; i32 nops, cops;
    i32 pctas;      // the base type % resolves to here, GAL_TY_N for numbers, -1 none
    b32 bad;
};

static gal_ctok const *gal_vpeek_(gal_vp *p)
{
    while (p->i < p->end && p->ts->t[p->i].type == GAL_T_WS) p->i++;
    if (p->i >= p->end) return 0;
    return &p->ts->t[p->i];
}
static b32 gal_vdone_(gal_vp *p) { return !gal_vpeek_(p); }
static b32 gal_vdelim_(gal_ctok const *k, char c) { return k && k->type == GAL_T_DELIM && k->s.len == 1 && k->s.data[0] == c; }
static b32 gal_vident_(gal_ctok const *k, char const *z)
{
    if (!k || k->type != GAL_T_IDENT) return 0;
    iz n = 0;
    while (z[n]) n++;
    gal_str s = {z, n};
    return gal_strieq_(k->s, s);
}
static b32 gal_vfunc_(gal_ctok const *k, char const *z)
{
    if (!k || k->type != GAL_T_FUNCTION) return 0;
    iz n = 0;
    while (z[n]) n++;
    gal_str s = {z, n};
    return gal_strieq_(k->s, s);
}

static void gal_cemit_(gal_vp *p, i32 op, i32 unit, i32 arity, f64 v)
{
    if (p->nops >= GAL_MAX_CALC) { p->bad = 1; return; }
    gal_cop *o = PUSH(p->t, p->ops, p->nops, p->cops);
    o->op = (u8)op;
    o->unit = (u8)unit;
    o->arity = (u16)arity;
    o->v = v;
}

static b32 gal_isfuncname_math_(gal_str s);
static void gal_csum_(gal_vp *p);
static i32 gal_unitfind2_(gal_ctx *cx, gal_str s);

// Parse the comma-separated arguments of a function whose opening token
// is at p->i - 1 (its contents [p->i, close)). Returns the count, -1 bad.
static i32 gal_cargs_(gal_vp *p, i32 close)
{
    i32 n = 0, end = p->end;
    for (;;) {
        // each argument runs to the next top-level comma
        i32 j = p->i;
        while (j < close && p->ts->t[j].type != GAL_T_COMMA) j = gal_cnext_(p->ts, j, close);
        p->end = j;
        gal_csum_(p);
        if (!gal_vdone_(p)) p->bad = 1;
        p->end = end;
        n++;
        if (p->bad) return -1;
        if (j >= close) break;
        p->i = j + 1;
    }
    p->i = close + 1;
    return n;
}

// A value: number, dimension, percentage, constant, ( sum ), or function.
static void gal_cvalue_(gal_vp *p)
{
    gal_ctok const *k = gal_vpeek_(p);
    if (!k || p->bad) { p->bad = 1; return; }
    if (k->type == GAL_T_NUMBER) { gal_cemit_(p, GAL_C_LEAF, GAL_U_NONE, 0, k->num); p->i++; return; }
    if (k->type == GAL_T_PERCENTAGE) {
        if (p->pctas < 0) { p->bad = 1; return; }
        if (p->pctas == GAL_TY_N) gal_cemit_(p, GAL_C_LEAF, GAL_U_NONE, 0, k->num / 100);
        else gal_cemit_(p, GAL_C_LEAF, GAL_U_PCT, 0, k->num);
        p->i++;
        return;
    }
    if (k->type == GAL_T_DIMENSION) {
        i32 u = gal_unitfind2_(p->cx, k->s);
        if (u < 0 || u == GAL_U_PCT) { p->bad = 1; return; }
        gal_cemit_(p, GAL_C_LEAF, u, 0, k->num);
        p->i++;
        return;
    }
    if (k->type == GAL_T_IDENT) {
        f64 v;
        if (gal_vident_(k, "e")) v = 2.718281828459045;
        else if (gal_vident_(k, "pi")) v = gal_pi_;
        else if (gal_vident_(k, "infinity")) v = gal_inf_();
        else if (gal_vident_(k, "-infinity")) v = -gal_inf_();
        else if (gal_vident_(k, "nan")) v = gal_nan_();
        else { p->bad = 1; return; }
        gal_cemit_(p, GAL_C_LEAF, GAL_U_NONE, 0, v);
        p->i++;
        return;
    }
    if (k->type == GAL_T_LPAREN || k->type == GAL_T_FUNCTION) {
        if (++p->depth > GAL_MAX_CSS_DEPTH) { p->bad = 1; return; }
        i32 close = k->match;
        if (p->ts->t[close].type == GAL_T_EOF || close > p->end) close = close > p->end ? p->end : close;
        gal_str name = k->s;
        p->i++;
        if (k->type == GAL_T_LPAREN || gal_strieq_(name, S("calc"))) {
            i32 end = p->end;
            p->end = close;
            gal_csum_(p);
            if (!gal_vdone_(p)) p->bad = 1;
            p->end = end;
            p->i = close + 1;
            p->depth--;
            return;
        }
        struct { char const *name; i32 op, minargs, maxargs; } const fns[] = {
            {"min", GAL_C_MIN, 1, 1000}, {"max", GAL_C_MAX, 1, 1000}, {"clamp", GAL_C_CLAMP, 3, 3},
            {"mod", GAL_C_MOD, 2, 2}, {"rem", GAL_C_REM, 2, 2},
            {"sin", GAL_C_SIN, 1, 1}, {"cos", GAL_C_COS, 1, 1}, {"tan", GAL_C_TAN, 1, 1},
            {"asin", GAL_C_ASIN, 1, 1}, {"acos", GAL_C_ACOS, 1, 1}, {"atan", GAL_C_ATAN, 1, 1},
            {"atan2", GAL_C_ATAN2, 2, 2}, {"pow", GAL_C_POW, 2, 2}, {"sqrt", GAL_C_SQRT, 1, 1},
            {"hypot", GAL_C_HYPOT, 1, 1000}, {"log", GAL_C_LOG, 1, 2}, {"exp", GAL_C_EXP, 1, 1},
            {"abs", GAL_C_ABS, 1, 1}, {"sign", GAL_C_SIGN, 1, 1}, {"round", GAL_C_ROUND, 1, 3},
        };
        i32 f = -1;
        for (i32 q = 0; q < countof(fns); q++) {
            iz nl = 0;
            while (fns[q].name[nl]) nl++;
            gal_str fs = {fns[q].name, nl};
            if (gal_strieq_(name, fs)) { f = q; break; }
        }
        if (f < 0) { p->bad = 1; return; }
        i32 strategy = 0;
        if (fns[f].op == GAL_C_ROUND) {
            gal_ctok const *s = gal_vpeek_(p);
            i32 st = -1;
            if (gal_vident_(s, "nearest")) st = 0;
            else if (gal_vident_(s, "up")) st = 1;
            else if (gal_vident_(s, "down")) st = 2;
            else if (gal_vident_(s, "to-zero")) st = 3;
            if (st >= 0) {
                strategy = st;
                p->i++;
                gal_ctok const *c = gal_vpeek_(p);
                if (!c || c->type != GAL_T_COMMA) { p->bad = 1; return; }
                p->i++;
            }
        }
        i32 n = gal_cargs_(p, close);
        if (n < fns[f].minargs || n > fns[f].maxargs || (fns[f].op == GAL_C_ROUND && n > 2)) {
            p->bad = 1;
            return;
        }
        if (fns[f].op == GAL_C_ROUND && n == 1) {
            // round(A) is round(A, 1) for numbers only; checked by the type pass
            gal_cemit_(p, GAL_C_LEAF, GAL_U_NONE, 0, 1);
            n = 2;
            strategy |= 0x80;   // B was implied
        }
        gal_cemit_(p, fns[f].op, strategy, n, 0);
        p->depth--;
        return;
    }
    p->bad = 1;
}

static void gal_cproduct_(gal_vp *p)
{
    gal_cvalue_(p);
    i32 n = 1;
    for (;;) {
        gal_ctok const *k = gal_vpeek_(p);
        if (p->bad || !k) break;
        if (gal_vdelim_(k, '*')) { p->i++; gal_cvalue_(p); n++; continue; }
        if (gal_vdelim_(k, '/')) { p->i++; gal_cvalue_(p); gal_cemit_(p, GAL_C_INV, 0, 1, 0); n++; continue; }
        break;
    }
    if (n > 1) gal_cemit_(p, GAL_C_MUL, 0, n, 0);
}

static void gal_csum_(gal_vp *p)
{
    gal_cproduct_(p);
    i32 n = 1;
    for (;;) {
        if (p->bad) return;
        // + and - must have whitespace on both sides
        i32 i = p->i;
        if (i >= p->end || p->ts->t[i].type != GAL_T_WS) break;
        gal_ctok const *k = gal_vpeek_(p);
        if (!k) break;
        b32 plus = gal_vdelim_(k, '+'), minus = gal_vdelim_(k, '-');
        if (!plus && !minus) { p->i = i; break; }
        if (p->i + 1 >= p->end || p->ts->t[p->i + 1].type != GAL_T_WS) { p->bad = 1; return; }
        p->i++;
        gal_cproduct_(p);
        if (minus) gal_cemit_(p, GAL_C_NEG, 0, 1, 0);
        n++;
    }
    if (n > 1) gal_cemit_(p, GAL_C_ADD, 0, n, 0);
}

static b32 gal_isfuncname_math_(gal_str s)
{
    static char const *const names[] = {"calc", "min", "max", "clamp", "mod", "rem", "sin", "cos",
        "tan", "asin", "acos", "atan", "atan2", "pow", "sqrt", "hypot", "log", "exp", "abs", "sign", "round"};
    for (i32 i = 0; i < countof(names); i++) {
        iz n = 0;
        while (names[i][n]) n++;
        gal_str z = {names[i], n};
        if (gal_strieq_(s, z)) return 1;
    }
    return 0;
}

// Check the types of an expression; the result's type, bad when invalid.
static gal_ctype gal_ctypecheck_(gal_cop const *op, i32 n)
{
    gal_ctype st[GAL_MAX_CALC], bad;
    gal_zero_(&bad, (iz)sizeof(bad));
    bad.bad = 1;
    i32 sp = 0;
    for (i32 k = 0; k < n; k++) {
        gal_cop const *o = &op[k];
        if (o->op == GAL_C_LEAF) {
            st[sp] = gal_ctype_of_(o->unit == GAL_U_PCT ? GAL_U_NONE : o->unit);
            if (o->unit == GAL_U_PCT) st[sp].pct = 1;
            sp++;
            continue;
        }
        i32 a = o->arity;
        if (a > sp) return bad;
        gal_ctype *args = &st[sp - a], r = args[0];
        switch (o->op) {
        case GAL_C_ADD: case GAL_C_MIN: case GAL_C_MAX: case GAL_C_CLAMP: case GAL_C_HYPOT:
        case GAL_C_MOD: case GAL_C_REM: case GAL_C_ROUND: case GAL_C_ATAN2:
            for (i32 q = 1; q < a; q++) {
                if (o->op == GAL_C_ROUND && (o->unit & 0x80)) {
                    if (!gal_ctype_isnum_(args[0]) || args[0].pct) return bad;
                    continue;
                }
                if (args[q].pct && !r.pct && gal_ctype_isnum_(r)) r.pct = 1;
                // a percentage leaf has the number type until resolved: it
                // takes the type of the length (or angle...) it is added to
                if (args[q].pct && gal_ctype_isnum_(args[q])) { r.pct = 1; continue; }
                if (r.pct && gal_ctype_isnum_(r) && !gal_ctype_isnum_(args[q])) {
                    gal_ctype keep = args[q];
                    keep.pct = 1;
                    r = keep;
                    continue;
                }
                if (!gal_ctype_eq_(r, args[q])) return bad;
                r.pct |= args[q].pct;
            }
            if (o->op == GAL_C_ATAN2) { gal_zero_(&r, (iz)sizeof(r)); r.e[GAL_TY_ANGLE] = 1; }
            break;
        case GAL_C_MUL:
            for (i32 q = 1; q < a; q++) {
                if (r.pct && args[q].pct) return bad;
                for (i32 b = 0; b < GAL_TY_PERCENT; b++) r.e[b] = (i8)(r.e[b] + args[q].e[b]);
                r.pct |= args[q].pct;
            }
            break;
        case GAL_C_INV:
            if (r.pct) return bad;   // dividing by a percentage needs its type
            for (i32 b = 0; b < GAL_TY_PERCENT; b++) r.e[b] = (i8)-r.e[b];
            break;
        case GAL_C_NEG: case GAL_C_ABS:
            break;
        case GAL_C_SIGN:
            gal_zero_(&r, (iz)sizeof(r));
            break;
        case GAL_C_SIN: case GAL_C_COS: case GAL_C_TAN: {
            gal_ctype ang;
            gal_zero_(&ang, (iz)sizeof(ang));
            ang.e[GAL_TY_ANGLE] = 1;
            if (r.pct || !(gal_ctype_isnum_(r) || gal_ctype_eq_(r, ang))) return bad;
            gal_zero_(&r, (iz)sizeof(r));
            break;
        }
        case GAL_C_ASIN: case GAL_C_ACOS: case GAL_C_ATAN:
            if (r.pct || !gal_ctype_isnum_(r)) return bad;
            r.e[GAL_TY_ANGLE] = 1;
            break;
        case GAL_C_POW: case GAL_C_LOG:
            for (i32 q = 0; q < a; q++) if (args[q].pct || !gal_ctype_isnum_(args[q])) return bad;
            break;
        case GAL_C_SQRT: case GAL_C_EXP:
            if (r.pct || !gal_ctype_isnum_(r)) return bad;
            break;
        default:
            return bad;
        }
        sp -= a;
        st[sp++] = r;
    }
    if (sp != 1) return bad;
    return st[0];
}

// The single base type of a type (GAL_TY_N for a number), or -1 if it
// is a product type no property accepts (px*px).
static i32 gal_ctype_base_(gal_ctype t)
{
    i32 base = GAL_TY_N;
    for (i32 b = 0; b < GAL_TY_PERCENT; b++) {
        if (!t.e[b]) continue;
        if (t.e[b] != 1 || base != GAL_TY_N) return -1;
        base = b;
    }
    return base;
}

static void gal_calc_fixtrig_(gal_calc *c);

// Parse a math function at the current token. want is the base type the
// context accepts (GAL_TY_N for numbers); pctas as in gal_vp. Null when
// invalid; the parser is then past nothing.
static gal_calc *gal_calcparse_(gal_vp *p, i32 want, i32 pctas)
{
    i32 save = p->i;
    gal_vp q = *p;
    q.ops = 0; q.nops = 0; q.cops = 0;
    q.pctas = pctas;
    q.bad = 0;
    q.depth = 0;
    gal_cvalue_(&q);
    if (q.bad) { p->i = save; return 0; }
    gal_ctype ty = gal_ctypecheck_(q.ops, q.nops);
    if (ty.bad) { p->i = save; return 0; }
    i32 base = gal_ctype_base_(ty);
    if (ty.pct && base == GAL_TY_N) base = pctas;   // calc(50%)
    if (base != want) { p->i = save; return 0; }
    gal_calc *c = NEW(p->t, 1, gal_calc);
    c->op = q.ops;
    c->n = q.nops;
    c->type = (u8)base;
    c->haspct = ty.pct;
    gal_calc_fixtrig_(c);
    p->i = q.i;
    return c;
}

// Values given to relative units: the font and viewport sizes in px.
typedef struct {
    f64 rel[GAL_REL_VB + 1];   // px per unit, by GAL_REL_
} gal_ureso;

// The canonical value (px, deg, s, Hz, dppx) of v in unit u.
static f64 gal_tocanon_(f64 v, i32 u, gal_ureso const *r)
{
    if (u == GAL_U_NONE || u == GAL_U_PCT || u >= GAL_U_COUNT) return v;
    gal_unitdef const *d = &gal_units_[u];
    if (d->rel) return r ? v * r->rel[d->rel] : v;
    return v * d->factor;
}

// Evaluate an expression. pct leaves resolve against basis (NaN: a
// percentage makes the result NaN). Lengths become px, angles deg.
static f64 gal_calceval_(gal_calc const *c, gal_ureso const *r, f64 basis)
{
    f64 st[GAL_MAX_CALC];
    i32 sp = 0;
    for (i32 k = 0; k < c->n; k++) {
        gal_cop const *o = &c->op[k];
        if (o->op == GAL_C_LEAF) {
            st[sp++] = o->unit == GAL_U_PCT ? o->v * basis / 100 : gal_tocanon_(o->v, o->unit, r);
            continue;
        }
        i32 a = o->arity;
        f64 *x = &st[sp - a], v = x[0];
        switch (o->op) {
        case GAL_C_ADD: for (i32 q = 1; q < a; q++) v += x[q]; break;
        case GAL_C_MUL: for (i32 q = 1; q < a; q++) v *= x[q]; break;
        case GAL_C_NEG: v = -v; break;
        case GAL_C_INV: v = 1 / v; break;
        case GAL_C_MIN: for (i32 q = 1; q < a; q++) if (x[q] < v || gal_isnan_(x[q])) v = x[q]; break;
        case GAL_C_MAX: for (i32 q = 1; q < a; q++) if (x[q] > v || gal_isnan_(x[q])) v = x[q]; break;
        case GAL_C_CLAMP: {
            f64 lo = x[0], mid = x[1], hi = x[2];
            v = mid < hi ? mid : hi;
            if (lo > v) v = lo;
            break;
        }
        case GAL_C_ROUND: {
            f64 b = x[1];
            if (b == 0) { v = gal_nan_(); break; }
            b = gal_fabs_(b);
            f64 lo = gal_floor_(v / b) * b, hi = lo + b;
            switch (o->unit & 3) {
            case 0: v = (v - lo < hi - v) ? lo : hi; break;
            case 1: v = v == lo ? lo : hi; break;
            case 2: v = lo; break;
            case 3: v = gal_trunc_(v / b) * b; break;
            }
            break;
        }
        case GAL_C_MOD: {
            f64 b = x[1];
            v = gal_fmod_(v, b);
            if (v != 0 && ((v < 0) != (b < 0))) v += b;
            break;
        }
        case GAL_C_REM: v = gal_fmod_(v, x[1]); break;
        // unit 1: the argument is a number, in radians; else an angle in deg
        case GAL_C_SIN: v = gal_sin_(o->unit ? v : v * gal_pi_ / 180); break;
        case GAL_C_COS: v = gal_cos_(o->unit ? v : v * gal_pi_ / 180); break;
        case GAL_C_TAN: { f64 rad = o->unit ? v : v * gal_pi_ / 180; v = gal_sin_(rad) / gal_cos_(rad); break; }
        case GAL_C_ASIN: v = gal_asin_(v) * 180 / gal_pi_; break;
        case GAL_C_ACOS: v = gal_acos_(v) * 180 / gal_pi_; break;
        case GAL_C_ATAN: v = gal_atan_(v) * 180 / gal_pi_; break;
        case GAL_C_ATAN2: v = gal_atan2_(x[0], x[1]) * 180 / gal_pi_; break;
        case GAL_C_POW: v = gal_pow_(x[0], x[1]); break;
        case GAL_C_SQRT: v = gal_sqrt_(v); break;
        case GAL_C_HYPOT: { f64 s = 0; for (i32 q = 0; q < a; q++) s += x[q] * x[q]; v = gal_sqrt_(s); break; }
        case GAL_C_LOG: v = gal_log_(x[0]); if (a == 2) v /= gal_log_(x[1]); break;
        case GAL_C_EXP: v = gal_exp_(v); break;
        case GAL_C_ABS: v = gal_fabs_(v); break;
        case GAL_C_SIGN: v = v > 0 ? 1 : v < 0 ? -1 : v; break;
        }
        sp -= a;
        st[sp++] = v;
    }
    return sp ? st[0] : 0;
}

// Trigonometric functions take radians when given numbers, degrees (the
// canonical angle) when given angles: mark which on the operator.
static void gal_calc_fixtrig_(gal_calc *c)
{
    // Walk back from each trig operator to the start of its argument
    // subexpression, using arities (postfix spans).
    gal_cop *op = (gal_cop *)c->op;
    for (i32 k = 0; k < c->n; k++) {
        if (op[k].op != GAL_C_SIN && op[k].op != GAL_C_COS && op[k].op != GAL_C_TAN) continue;
        // find the span of the argument: need counts
        i32 need = 1, j = k - 1;
        while (j >= 0 && need) {
            need += op[j].op == GAL_C_LEAF ? -1 : op[j].arity - 1;
            if (need) j--;
        }
        // the argument is [j, k): if it is a number (no angle units), scale
        b32 angle = 0;
        for (i32 q = j; q < k; q++) {
            if (op[q].op == GAL_C_LEAF && op[q].unit != GAL_U_NONE && op[q].unit < GAL_U_COUNT &&
                gal_units_[op[q].unit].type == GAL_TY_ANGLE) angle = 1;
        }
        if (!angle) op[k].unit = 1;
    }
}

// Linear reduction for computed values: an expression in lengths and
// percentages that is a sum of scaled terms becomes px + pct. Returns 0
// when the expression is not linear in its percentages.
static b32 gal_calclinear_(gal_calc const *c, gal_ureso const *r, f64 *px, f64 *pct)
{
    if (!c->haspct) { *px = gal_calceval_(c, r, 0); *pct = 0; return 1; }
    // Evaluate at two bases and check linearity at a third.
    f64 a = gal_calceval_(c, r, 0), b = gal_calceval_(c, r, 100), m = gal_calceval_(c, r, 37);
    f64 lin = a + (b - a) * 0.37;
    if (gal_isnan_(a) || gal_isnan_(b) || gal_fabs_(m - lin) > 1e-6 * (1 + gal_fabs_(m))) return 0;
    // also at a negative and a large basis (min/max kinks)
    f64 n = gal_calceval_(c, r, -1000), g = gal_calceval_(c, r, 100000);
    if (gal_fabs_(n - (a - (b - a) * 10)) > 1e-6 * (1 + gal_fabs_(n))) return 0;
    if (gal_fabs_(g - (a + (b - a) * 1000)) > 1e-6 * (1 + gal_fabs_(g))) return 0;
    *px = a;
    *pct = b - a;
    return 1;
}

// A copy of an expression with every length leaf in px (for layout).
static gal_calc *gal_calcabs_(gal_t *t, gal_calc const *c, gal_ureso const *r)
{
    gal_calc *n = NEW(t, 1, gal_calc);
    *n = *c;
    gal_cop *op = NEWRAW(t, c->n, gal_cop);
    for (i32 k = 0; k < c->n; k++) {
        op[k] = c->op[k];
        if (op[k].op == GAL_C_LEAF && op[k].unit != GAL_U_PCT && op[k].unit != GAL_U_NONE && op[k].unit < GAL_U_COUNT &&
            gal_units_[op[k].unit].type == GAL_TY_LENGTH) {
            op[k].v = gal_tocanon_(op[k].v, op[k].unit, r);
            op[k].unit = GAL_U_PX;
        }
    }
    n->op = op;
    return n;
}

float gal_len_resolve(gal_len const *l, float basis, float fallback)
{
    if (!l) return fallback;
    switch (l->kind) {
    case GAL_L_LEN: return l->px + (l->haspct ? l->pct * basis / 100 : 0);
    case GAL_L_FIT_CONTENT: if (l->hasarg) return l->px + l->pct * basis / 100; return fallback;
    case GAL_L_CALC: return l->calc ? (f32)gal_calceval_(l->calc, 0, basis) : fallback;
    }
    return fallback;
}

// ----------------------------------------------------------------------
// Colors (CSS Color 4 and 5)
// ----------------------------------------------------------------------

static struct { char const *name; u32 rgb; } const gal_named_[] = {
    {"aliceblue", 0xf0f8ff}, {"antiquewhite", 0xfaebd7}, {"aqua", 0x00ffff},
    {"aquamarine", 0x7fffd4}, {"azure", 0xf0ffff}, {"beige", 0xf5f5dc}, {"bisque", 0xffe4c4},
    {"black", 0x000000}, {"blanchedalmond", 0xffebcd}, {"blue", 0x0000ff},
    {"blueviolet", 0x8a2be2}, {"brown", 0xa52a2a}, {"burlywood", 0xdeb887},
    {"cadetblue", 0x5f9ea0}, {"chartreuse", 0x7fff00}, {"chocolate", 0xd2691e},
    {"coral", 0xff7f50}, {"cornflowerblue", 0x6495ed}, {"cornsilk", 0xfff8dc},
    {"crimson", 0xdc143c}, {"cyan", 0x00ffff}, {"darkblue", 0x00008b}, {"darkcyan", 0x008b8b},
    {"darkgoldenrod", 0xb8860b}, {"darkgray", 0xa9a9a9}, {"darkgreen", 0x006400},
    {"darkgrey", 0xa9a9a9}, {"darkkhaki", 0xbdb76b}, {"darkmagenta", 0x8b008b},
    {"darkolivegreen", 0x556b2f}, {"darkorange", 0xff8c00}, {"darkorchid", 0x9932cc},
    {"darkred", 0x8b0000}, {"darksalmon", 0xe9967a}, {"darkseagreen", 0x8fbc8f},
    {"darkslateblue", 0x483d8b}, {"darkslategray", 0x2f4f4f}, {"darkslategrey", 0x2f4f4f},
    {"darkturquoise", 0x00ced1}, {"darkviolet", 0x9400d3}, {"deeppink", 0xff1493},
    {"deepskyblue", 0x00bfff}, {"dimgray", 0x696969}, {"dimgrey", 0x696969},
    {"dodgerblue", 0x1e90ff}, {"firebrick", 0xb22222}, {"floralwhite", 0xfffaf0},
    {"forestgreen", 0x228b22}, {"fuchsia", 0xff00ff}, {"gainsboro", 0xdcdcdc},
    {"ghostwhite", 0xf8f8ff}, {"gold", 0xffd700}, {"goldenrod", 0xdaa520}, {"gray", 0x808080},
    {"green", 0x008000}, {"greenyellow", 0xadff2f}, {"grey", 0x808080}, {"honeydew", 0xf0fff0},
    {"hotpink", 0xff69b4}, {"indianred", 0xcd5c5c}, {"indigo", 0x4b0082}, {"ivory", 0xfffff0},
    {"khaki", 0xf0e68c}, {"lavender", 0xe6e6fa}, {"lavenderblush", 0xfff0f5},
    {"lawngreen", 0x7cfc00}, {"lemonchiffon", 0xfffacd}, {"lightblue", 0xadd8e6},
    {"lightcoral", 0xf08080}, {"lightcyan", 0xe0ffff}, {"lightgoldenrodyellow", 0xfafad2},
    {"lightgray", 0xd3d3d3}, {"lightgreen", 0x90ee90}, {"lightgrey", 0xd3d3d3},
    {"lightpink", 0xffb6c1}, {"lightsalmon", 0xffa07a}, {"lightseagreen", 0x20b2aa},
    {"lightskyblue", 0x87cefa}, {"lightslategray", 0x778899}, {"lightslategrey", 0x778899},
    {"lightsteelblue", 0xb0c4de}, {"lightyellow", 0xffffe0}, {"lime", 0x00ff00},
    {"limegreen", 0x32cd32}, {"linen", 0xfaf0e6}, {"magenta", 0xff00ff}, {"maroon", 0x800000},
    {"mediumaquamarine", 0x66cdaa}, {"mediumblue", 0x0000cd}, {"mediumorchid", 0xba55d3},
    {"mediumpurple", 0x9370db}, {"mediumseagreen", 0x3cb371}, {"mediumslateblue", 0x7b68ee},
    {"mediumspringgreen", 0x00fa9a}, {"mediumturquoise", 0x48d1cc},
    {"mediumvioletred", 0xc71585}, {"midnightblue", 0x191970}, {"mintcream", 0xf5fffa},
    {"mistyrose", 0xffe4e1}, {"moccasin", 0xffe4b5}, {"navajowhite", 0xffdead},
    {"navy", 0x000080}, {"oldlace", 0xfdf5e6}, {"olive", 0x808000}, {"olivedrab", 0x6b8e23},
    {"orange", 0xffa500}, {"orangered", 0xff4500}, {"orchid", 0xda70d6},
    {"palegoldenrod", 0xeee8aa}, {"palegreen", 0x98fb98}, {"paleturquoise", 0xafeeee},
    {"palevioletred", 0xdb7093}, {"papayawhip", 0xffefd5}, {"peachpuff", 0xffdab9},
    {"peru", 0xcd853f}, {"pink", 0xffc0cb}, {"plum", 0xdda0dd}, {"powderblue", 0xb0e0e6},
    {"purple", 0x800080}, {"rebeccapurple", 0x663399}, {"red", 0xff0000},
    {"rosybrown", 0xbc8f8f}, {"royalblue", 0x4169e1}, {"saddlebrown", 0x8b4513},
    {"salmon", 0xfa8072}, {"sandybrown", 0xf4a460}, {"seagreen", 0x2e8b57},
    {"seashell", 0xfff5ee}, {"sienna", 0xa0522d}, {"silver", 0xc0c0c0}, {"skyblue", 0x87ceeb},
    {"slateblue", 0x6a5acd}, {"slategray", 0x708090}, {"slategrey", 0x708090},
    {"snow", 0xfffafa}, {"springgreen", 0x00ff7f}, {"steelblue", 0x4682b4}, {"tan", 0xd2b48c},
    {"teal", 0x008080}, {"thistle", 0xd8bfd8}, {"tomato", 0xff6347}, {"turquoise", 0x40e0d0},
    {"violet", 0xee82ee}, {"wheat", 0xf5deb3}, {"white", 0xffffff}, {"whitesmoke", 0xf5f5f5},
    {"yellow", 0xffff00}, {"yellowgreen", 0x9acd32},
};

// Color spaces of specified colors.
enum {
    GAL_CS_SRGB, GAL_CS_SRGB_LINEAR, GAL_CS_DISPLAY_P3, GAL_CS_A98, GAL_CS_PROPHOTO,
    GAL_CS_REC2020, GAL_CS_XYZ_D50, GAL_CS_XYZ_D65, GAL_CS_LAB, GAL_CS_LCH,
    GAL_CS_OKLAB, GAL_CS_OKLCH, GAL_CS_CMYK, GAL_CS_CUSTOM,
};
static char const *const gal_csnames_[] = {
    "srgb", "srgb-linear", "display-p3", "a98-rgb", "prophoto-rgb", "rec2020",
    "xyz-d50", "xyz-d65", "lab", "lch", "oklab", "oklch", "device-cmyk", "",
};

// A specified color: components in its own space (sRGB in 0..1), as
// written, for computing and for serialization.
enum { GAL_SC_COLOR, GAL_SC_CURRENT, GAL_SC_LIGHTDARK, GAL_SC_SYSTEM };
typedef struct gal_scolor gal_scolor;
struct gal_scolor {
    u8  kind;     // GAL_SC_
    u8  space;    // GAL_CS_
    u8  legacy;   // serializes as rgb()/rgba() (named, hex, rgb(), hsl(), hwb())
    u8  none;     // bit k: component k is none (bit 3: alpha)
    f32 c[4];     // components (c[3]: cmyk's black), sRGB in 0..1
    f32 alpha;
    gal_str custom;              // color(--name ...)
    gal_scolor const *pair;      // light-dark(): two colors
};

static void gal_mat3_(f64 const m[9], f64 const in[3], f64 out[3])
{
    f64 a = in[0], b = in[1], c = in[2];
    out[0] = m[0]*a + m[1]*b + m[2]*c;
    out[1] = m[3]*a + m[4]*b + m[5]*c;
    out[2] = m[6]*a + m[7]*b + m[8]*c;
}

static f64 const gal_xyz65_to_srgb_[9] = {
    3.2409699419045226, -1.537383177570094, -0.4986107602930034,
    -0.9692436362808796, 1.8759675015077202, 0.04155505740717559,
    0.05563007969699366, -0.20397695888897652, 1.0569715142428786,
};
static f64 const gal_d50_to_d65_[9] = {
    0.9554734527042182, -0.023098536874261423, 0.0632593086610217,
    -0.028369706963208136, 1.0099954580058226, 0.021041398966943008,
    0.012314001688319899, -0.020507696433477912, 1.3303659366080753,
};
static f64 const gal_p3_to_xyz_[9] = {
    0.4865709486482162, 0.26566769316909306, 0.1982172852343625,
    0.2289745640697488, 0.6917385218365064, 0.079286914093745,
    0.0, 0.04511338185890264, 1.043944368900976,
};
static f64 const gal_a98_to_xyz_[9] = {
    0.5766690429101305, 0.1855582379065463, 0.1882286462349947,
    0.29734497525053605, 0.6273635662554661, 0.07529145849399788,
    0.02703136138641234, 0.07068885253582723, 0.9913375368376388,
};
static f64 const gal_rec2020_to_xyz_[9] = {
    0.6369580483012914, 0.14461690358620832, 0.1688809751641721,
    0.2627002120112671, 0.6779980715188708, 0.05930171646986196,
    0.0, 0.028072693049087428, 1.060985057710791,
};
static f64 const gal_prophoto_to_xyz50_[9] = {
    0.7977604896723027, 0.13518583717574031, 0.0313493495815248,
    0.2880711282292934, 0.7118432178101014, 0.00008565396060525902,
    0.0, 0.0, 0.8251046025104601,
};

static f64 gal_srgb_tolin_(f64 c)
{
    f64 a = gal_fabs_(c);
    f64 r = a <= 0.04045 ? a / 12.92 : gal_pow_((a + 0.055) / 1.055, 2.4);
    return c < 0 ? -r : r;
}
static f64 gal_srgb_fromlin_(f64 c)
{
    f64 a = gal_fabs_(c);
    f64 r = a > 0.0031308 ? 1.055 * gal_pow_(a, 1 / 2.4) - 0.055 : 12.92 * a;
    return c < 0 ? -r : r;
}

static void gal_hsl2rgb_(f64 h, f64 s, f64 l, f64 out[3])
{
    h = gal_fmod_(h, 360);
    if (h < 0) h += 360;
    for (i32 k = 0; k < 3; k++) {
        f64 n = (f64)(k == 0 ? 0 : k == 1 ? 8 : 4);
        f64 kk = gal_fmod_(n + h / 30, 12);
        f64 a = s * (l < 1 - l ? l : 1 - l);
        f64 m = kk - 3 < 9 - kk ? kk - 3 : 9 - kk;
        if (m > 1) m = 1;
        if (m < -1) m = -1;
        out[k] = l - a * m;
    }
}

static void gal_hwb2rgb_(f64 h, f64 w, f64 b, f64 out[3])
{
    if (w + b >= 1) {
        f64 g = w / (w + b);
        out[0] = out[1] = out[2] = g;
        return;
    }
    gal_hsl2rgb_(h, 1, 0.5, out);
    for (i32 k = 0; k < 3; k++) out[k] = out[k] * (1 - w - b) + w;
}

// A specified color to sRGB (gamma encoded), for computed values.
static gal_color gal_tosrgb_(gal_scolor const *c)
{
    gal_color r;
    f64 v[3], x[3], o[3];
    for (i32 k = 0; k < 3; k++) v[k] = (c->none >> k & 1) ? 0 : c->c[k];
    r.a = (c->none & 8) ? 0 : c->alpha;
    switch (c->space) {
    case GAL_CS_SRGB: o[0] = v[0]; o[1] = v[1]; o[2] = v[2]; break;
    case GAL_CS_SRGB_LINEAR: for (i32 k = 0; k < 3; k++) o[k] = gal_srgb_fromlin_(v[k]); break;
    case GAL_CS_DISPLAY_P3: case GAL_CS_A98: case GAL_CS_REC2020: case GAL_CS_PROPHOTO: {
        f64 lin[3];
        for (i32 k = 0; k < 3; k++) {
            f64 a = gal_fabs_(v[k]), s = v[k] < 0 ? -1 : 1, l;
            switch (c->space) {
            case GAL_CS_DISPLAY_P3: l = gal_srgb_tolin_(a); break;
            case GAL_CS_A98: l = gal_pow_(a, 563.0 / 256); break;
            case GAL_CS_PROPHOTO: l = a <= 16.0 / 512 ? a / 16 : gal_pow_(a, 1.8); break;
            default: {
                f64 al = 1.09929682680944, be = 0.018053968510807;
                l = a < be * 4.5 ? a / 4.5 : gal_pow_((a + al - 1) / al, 1 / 0.45);
            }
            }
            lin[k] = s * l;
        }
        if (c->space == GAL_CS_PROPHOTO) {
            f64 x50[3];
            gal_mat3_(gal_prophoto_to_xyz50_, lin, x50);
            gal_mat3_(gal_d50_to_d65_, x50, x);
        } else {
            gal_mat3_(c->space == GAL_CS_DISPLAY_P3 ? gal_p3_to_xyz_ : c->space == GAL_CS_A98 ?
                      gal_a98_to_xyz_ : gal_rec2020_to_xyz_, lin, x);
        }
        gal_mat3_(gal_xyz65_to_srgb_, x, o);
        for (i32 k = 0; k < 3; k++) o[k] = gal_srgb_fromlin_(o[k]);
        break;
    }
    case GAL_CS_XYZ_D50: case GAL_CS_XYZ_D65:
        if (c->space == GAL_CS_XYZ_D50) gal_mat3_(gal_d50_to_d65_, v, x);
        else { x[0] = v[0]; x[1] = v[1]; x[2] = v[2]; }
        gal_mat3_(gal_xyz65_to_srgb_, x, o);
        for (i32 k = 0; k < 3; k++) o[k] = gal_srgb_fromlin_(o[k]);
        break;
    case GAL_CS_LAB: case GAL_CS_LCH: {
        f64 L = v[0], a = v[1], b = v[2];
        if (c->space == GAL_CS_LCH) {
            f64 h = v[2] * gal_pi_ / 180;
            a = v[1] * gal_cos_(h);
            b = v[1] * gal_sin_(h);
        }
        f64 kappa = 24389.0 / 27, eps = 216.0 / 24389;
        f64 f1 = (L + 16) / 116, f0 = a / 500 + f1, f2 = f1 - b / 200;
        f64 xr = f0*f0*f0 > eps ? f0*f0*f0 : (116 * f0 - 16) / kappa;
        f64 yr = L > kappa * eps ? f1*f1*f1 : L / kappa;
        f64 zr = f2*f2*f2 > eps ? f2*f2*f2 : (116 * f2 - 16) / kappa;
        f64 x50[3] = {xr * 0.9642956764295677, yr, zr * 0.8251046025104602};
        gal_mat3_(gal_d50_to_d65_, x50, x);
        gal_mat3_(gal_xyz65_to_srgb_, x, o);
        for (i32 k = 0; k < 3; k++) o[k] = gal_srgb_fromlin_(o[k]);
        break;
    }
    case GAL_CS_OKLAB: case GAL_CS_OKLCH: {
        f64 L = v[0], a = v[1], b = v[2];
        if (c->space == GAL_CS_OKLCH) {
            f64 h = v[2] * gal_pi_ / 180;
            a = v[1] * gal_cos_(h);
            b = v[1] * gal_sin_(h);
        }
        f64 l_ = L + 0.3963377774 * a + 0.2158037573 * b;
        f64 m_ = L - 0.1055613458 * a - 0.0638541728 * b;
        f64 s_ = L - 0.0894841775 * a - 1.2914855480 * b;
        f64 l = l_*l_*l_, m = m_*m_*m_, s = s_*s_*s_;
        o[0] = gal_srgb_fromlin_(4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s);
        o[1] = gal_srgb_fromlin_(-1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s);
        o[2] = gal_srgb_fromlin_(-0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s);
        break;
    }
    case GAL_CS_CMYK: {
        f64 k = c->c[3];
        for (i32 q = 0; q < 3; q++) o[q] = (1 - v[q]) * (1 - k);
        break;
    }
    default: o[0] = o[1] = o[2] = 0; break;
    }
    r.r = (f32)o[0]; r.g = (f32)o[1]; r.b = (f32)o[2];
    return r;
}

// System colors (CSS Color 4), with light-scheme values.
static struct { char const *name; u32 rgb; } const gal_syscolors_[] = {
    {"canvas", 0xffffff}, {"canvastext", 0x000000}, {"linktext", 0x0000ee},
    {"visitedtext", 0x551a8b}, {"activetext", 0xff0000}, {"buttonface", 0xefefef},
    {"buttontext", 0x000000}, {"buttonborder", 0x767676}, {"field", 0xffffff},
    {"fieldtext", 0x000000}, {"highlight", 0xb5d5ff}, {"highlighttext", 0x000000},
    {"selecteditem", 0x0060df}, {"selecteditemtext", 0xffffff}, {"mark", 0xffff00},
    {"marktext", 0x000000}, {"graytext", 0x808080}, {"accentcolor", 0x0060df},
    {"accentcolortext", 0xffffff},
};

// Parse a hue: a number (degrees) or an angle; none allowed.
static b32 gal_vhue_(gal_vp *p, f64 *out, b32 *none)
{
    gal_ctok const *k = gal_vpeek_(p);
    *none = 0;
    if (!k) return 0;
    if (gal_vident_(k, "none")) { *none = 1; *out = 0; p->i++; return 1; }
    if (k->type == GAL_T_NUMBER) { *out = k->num; p->i++; return 1; }
    if (k->type == GAL_T_DIMENSION) {
        i32 u = gal_unitfind_(k->s);
        if (u < 0 || gal_units_[u].type != GAL_TY_ANGLE) return 0;
        *out = k->num * gal_units_[u].factor;
        p->i++;
        return 1;
    }
    if (k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)) {
        gal_calc *c = gal_calcparse_(p, GAL_TY_ANGLE, -1);
        if (!c) {
            c = gal_calcparse_(p, GAL_TY_N, -1);
            if (!c) return 0;
        }
        *out = gal_calceval_(c, 0, 0);
        return 1;
    }
    return 0;
}

// A number or percentage component: pct100 is what 100% means. kind of
// what was given in *what: 1 number, 2 percentage, 3 none.
static b32 gal_vcomp_(gal_vp *p, f64 pct100, b32 allownum, b32 allowpct, f64 *out, i32 *what)
{
    gal_ctok const *k = gal_vpeek_(p);
    if (!k) return 0;
    if (gal_vident_(k, "none")) { *out = 0; *what = 3; p->i++; return 1; }
    if (k->type == GAL_T_NUMBER && allownum) { *out = k->num; *what = 1; p->i++; return 1; }
    if (k->type == GAL_T_PERCENTAGE && allowpct) { *out = k->num * pct100 / 100; *what = 2; p->i++; return 1; }
    if (k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)) {
        gal_calc *c = allownum ? gal_calcparse_(p, GAL_TY_N, -1) : 0;
        if (c) { *out = gal_calceval_(c, 0, 0); *what = 1; return 1; }
        if (allowpct) {
            c = gal_calcparse_(p, GAL_TY_N, GAL_TY_N);   // % as fraction
            if (c) { *out = gal_calceval_(c, 0, 0) * pct100; *what = 2; return 1; }
        }
    }
    return 0;
}

// The alpha after "/": number or percentage, clamped to 0..1.
static b32 gal_valpha_(gal_vp *p, gal_scolor *c)
{
    f64 a;
    i32 w;
    if (!gal_vcomp_(p, 1, 1, 1, &a, &w)) return 0;
    if (w == 3) { c->none |= 8; a = 0; }
    c->alpha = (f32)(a < 0 ? 0 : a > 1 ? 1 : a);
    return 1;
}

static b32 gal_vcolor_(gal_vp *p, gal_scolor *c, b32 dark);

// The arguments of a color function at its token. Returns 1 if valid.
static b32 gal_vcolorfn_(gal_vp *p, gal_scolor *c, b32 dark)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_str name = k->s;
    i32 close = k->match;
    if (close > p->end) return 0;
    i32 end = p->end;
    p->i++;
    p->end = close;
    b32 ok = 0;
    c->kind = GAL_SC_COLOR;
    c->alpha = 1;
    f64 v[4] = {0, 0, 0, 0};
    i32 w[4] = {0, 0, 0, 0};
    b32 rgb = gal_strieq_(name, S("rgb")) || gal_strieq_(name, S("rgba"));
    b32 hsl = gal_strieq_(name, S("hsl")) || gal_strieq_(name, S("hsla"));
    if (rgb || hsl) {
        // legacy syntax with commas, or modern with spaces and /
        i32 save = p->i;
        b32 legacy = 0;
        for (i32 j = p->i; j < close; j = gal_cnext_(p->ts, j, close)) {
            if (p->ts->t[j].type == GAL_T_COMMA) { legacy = 1; break; }
        }
        c->legacy = 1;
        c->space = GAL_CS_SRGB;
        if (rgb) {
            if (legacy) {
                // all numbers or all percentages; no none
                for (i32 q = 0; q < 3; q++) {
                    if (q && (!gal_vpeek_(p) || gal_vpeek_(p)->type != GAL_T_COMMA)) goto out;
                    if (q) p->i++;
                    if (!gal_vcomp_(p, 255, 1, 1, &v[q], &w[q]) || w[q] == 3) goto out;
                    if (q && w[q] != w[0]) goto out;
                }
                if (gal_vpeek_(p)) {
                    if (gal_vpeek_(p)->type != GAL_T_COMMA) goto out;
                    p->i++;
                    f64 a;
                    i32 aw;
                    if (!gal_vcomp_(p, 1, 1, 1, &a, &aw) || aw == 3) goto out;
                    c->alpha = (f32)(a < 0 ? 0 : a > 1 ? 1 : a);
                }
            } else {
                for (i32 q = 0; q < 3; q++) {
                    if (!gal_vcomp_(p, 255, 1, 1, &v[q], &w[q])) goto out;
                    if (w[q] == 3) c->none |= (u8)(1 << q);
                }
                if (gal_vpeek_(p)) {
                    if (!gal_vdelim_(gal_vpeek_(p), '/')) goto out;
                    p->i++;
                    if (!gal_valpha_(p, c)) goto out;
                }
            }
            if (!gal_vdone_(p)) goto out;
            for (i32 q = 0; q < 3; q++) {
                f64 x = v[q] / 255;
                c->c[q] = (f32)(x < 0 ? 0 : x > 1 ? 1 : x);
            }
            // none in legacy-serialized colors serializes as 0
            c->none &= 8;
            ok = 1;
        } else {
            f64 h;
            b32 hn;
            if (legacy) {
                if (!gal_vhue_(p, &h, &hn) || hn) goto out;
                for (i32 q = 1; q < 3; q++) {
                    if (!gal_vpeek_(p) || gal_vpeek_(p)->type != GAL_T_COMMA) goto out;
                    p->i++;
                    if (!gal_vcomp_(p, 100, 0, 1, &v[q], &w[q]) || w[q] == 3) goto out;
                }
                if (gal_vpeek_(p)) {
                    if (gal_vpeek_(p)->type != GAL_T_COMMA) goto out;
                    p->i++;
                    f64 a;
                    i32 aw;
                    if (!gal_vcomp_(p, 1, 1, 1, &a, &aw) || aw == 3) goto out;
                    c->alpha = (f32)(a < 0 ? 0 : a > 1 ? 1 : a);
                }
            } else {
                if (!gal_vhue_(p, &h, &hn)) goto out;
                for (i32 q = 1; q < 3; q++) {
                    if (!gal_vcomp_(p, 100, 1, 1, &v[q], &w[q])) goto out;
                }
                if (gal_vpeek_(p)) {
                    if (!gal_vdelim_(gal_vpeek_(p), '/')) goto out;
                    p->i++;
                    if (!gal_valpha_(p, c)) goto out;
                }
            }
            if (!gal_vdone_(p)) goto out;
            f64 s = v[1] / 100, l = v[2] / 100, o[3];
            if (s < 0) s = 0;
            gal_hsl2rgb_(h, s, l, o);
            for (i32 q = 0; q < 3; q++) c->c[q] = (f32)(o[q] < 0 ? 0 : o[q] > 1 ? 1 : o[q]);
            c->none &= 8;
            ok = 1;
        }
        (void)save;
    } else if (gal_strieq_(name, S("hwb"))) {
        f64 h;
        b32 hn;
        c->legacy = 1;
        c->space = GAL_CS_SRGB;
        if (!gal_vhue_(p, &h, &hn)) goto out;
        for (i32 q = 1; q < 3; q++) if (!gal_vcomp_(p, 100, 1, 1, &v[q], &w[q])) goto out;
        if (gal_vpeek_(p)) {
            if (!gal_vdelim_(gal_vpeek_(p), '/')) goto out;
            p->i++;
            if (!gal_valpha_(p, c)) goto out;
        }
        if (!gal_vdone_(p)) goto out;
        f64 o[3];
        gal_hwb2rgb_(h, v[1] / 100, v[2] / 100, o);
        for (i32 q = 0; q < 3; q++) c->c[q] = (f32)(o[q] < 0 ? 0 : o[q] > 1 ? 1 : o[q]);
        c->none &= 8;
        ok = 1;
    } else if (gal_strieq_(name, S("lab")) || gal_strieq_(name, S("oklab")) ||
               gal_strieq_(name, S("lch")) || gal_strieq_(name, S("oklch"))) {
        b32 ok_ = name.len == 5;
        b32 lch = (name.data[name.len - 1] | 32) == 'h';
        c->space = (u8)(lch ? (ok_ ? GAL_CS_OKLCH : GAL_CS_LCH) : (ok_ ? GAL_CS_OKLAB : GAL_CS_LAB));
        f64 lmax = ok_ ? 1 : 100;
        f64 abmax = ok_ ? 0.4 : 125, cmax = ok_ ? 0.4 : 150;
        if (!gal_vcomp_(p, lmax, 1, 1, &v[0], &w[0])) goto out;
        if (!gal_vcomp_(p, lch ? cmax : abmax, 1, 1, &v[1], &w[1])) goto out;
        if (lch) {
            b32 hn;
            if (!gal_vhue_(p, &v[2], &hn)) goto out;
            w[2] = hn ? 3 : 1;
        } else if (!gal_vcomp_(p, abmax, 1, 1, &v[2], &w[2])) goto out;
        if (gal_vpeek_(p)) {
            if (!gal_vdelim_(gal_vpeek_(p), '/')) goto out;
            p->i++;
            if (!gal_valpha_(p, c)) goto out;
        }
        if (!gal_vdone_(p)) goto out;
        (void)lmax;
        if (lch) {
            v[2] = gal_fmod_(v[2], 360);
            if (v[2] < 0) v[2] += 360;
        }
        for (i32 q = 0; q < 3; q++) {
            c->c[q] = (f32)v[q];
            if (w[q] == 3) c->none |= (u8)(1 << q);
        }
        ok = 1;
    } else if (gal_strieq_(name, S("color"))) {
        gal_ctok const *s = gal_vpeek_(p);
        if (!s || s->type != GAL_T_IDENT) goto out;
        i32 sp = -1;
        for (i32 q = 0; q < GAL_CS_CMYK; q++) {
            iz nl = 0;
            while (gal_csnames_[q][nl]) nl++;
            gal_str z = {gal_csnames_[q], nl};
            if (gal_strieq_(s->s, z)) sp = q;
        }
        if (sp == GAL_CS_LAB || sp == GAL_CS_LCH || sp == GAL_CS_OKLAB || sp == GAL_CS_OKLCH) sp = -1;
        if (gal_strieq_(s->s, S("xyz"))) sp = GAL_CS_XYZ_D65;
        b32 custom = s->s.len > 2 && s->s.data[0] == '-' && s->s.data[1] == '-';
        if (sp < 0 && !custom) goto out;
        p->i++;
        i32 nc = 0;
        if (custom) {
            c->space = GAL_CS_CUSTOM;
            c->custom = s->s;
            while (gal_vpeek_(p) && !gal_vdelim_(gal_vpeek_(p), '/') && nc < 4) {
                if (!gal_vcomp_(p, 1, 1, 1, &v[nc], &w[nc])) goto out;
                nc++;
            }
            if (gal_vpeek_(p) && !gal_vdelim_(gal_vpeek_(p), '/')) goto out;
        } else {
            c->space = (u8)sp;
            for (nc = 0; nc < 3; nc++) if (!gal_vcomp_(p, 1, 1, 1, &v[nc], &w[nc])) goto out;
        }
        if (gal_vpeek_(p)) {
            if (!gal_vdelim_(gal_vpeek_(p), '/')) goto out;
            p->i++;
            if (!gal_valpha_(p, c)) goto out;
        }
        if (!gal_vdone_(p)) goto out;
        for (i32 q = 0; q < nc; q++) {
            c->c[q] = (f32)v[q];
            if (w[q] == 3) c->none |= (u8)(1 << q);
        }
        if (custom) c->none = (u8)(c->none | (nc << 4));   // component count, for serializing
        ok = 1;
    } else if (gal_strieq_(name, S("device-cmyk"))) {
        c->space = GAL_CS_CMYK;
        b32 commas = 0;
        for (i32 j = p->i; j < close; j = gal_cnext_(p->ts, j, close)) commas |= p->ts->t[j].type == GAL_T_COMMA;
        for (i32 q = 0; q < 4; q++) {
            if (commas && q) {
                if (!gal_vpeek_(p) || gal_vpeek_(p)->type != GAL_T_COMMA) goto out;
                p->i++;
            }
            // the legacy comma form takes numbers only
            if (!gal_vcomp_(p, 1, 1, !commas, &v[q], &w[q]) || w[q] == 3) goto out;
            if (v[q] < 0) v[q] = 0;
            if (v[q] > 1) v[q] = 1;
        }
        if (gal_vpeek_(p)) {
            if (!gal_vdelim_(gal_vpeek_(p), '/')) goto out;
            p->i++;
            if (!gal_valpha_(p, c)) goto out;
        }
        if (!gal_vdone_(p)) goto out;
        for (i32 q = 0; q < 4; q++) c->c[q] = (f32)v[q];
        ok = 1;
    } else if (gal_strieq_(name, S("light-dark"))) {
        gal_scolor *pair = NEW(p->t, 2, gal_scolor);
        if (!gal_vcolor_(p, &pair[0], dark)) goto out;
        gal_ctok const *cm = gal_vpeek_(p);
        if (!cm || cm->type != GAL_T_COMMA) goto out;
        p->i++;
        if (!gal_vcolor_(p, &pair[1], dark)) goto out;
        if (!gal_vdone_(p)) goto out;
        c->kind = GAL_SC_LIGHTDARK;
        c->pair = pair;
        ok = 1;
    }
out:
    p->end = end;
    p->i = close + 1;
    return ok;
}

// Parse a color at the current token. dark selects light-dark()'s second
// color when the caller wants it resolved (it is kept as a pair).
static b32 gal_vcolor_(gal_vp *p, gal_scolor *c, b32 dark)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(c, (iz)sizeof(*c));
    (void)dark;
    if (!k) return 0;
    c->alpha = 1;
    if (k->type == GAL_T_HASH) {
        gal_str h = k->s;
        u32 d[8];
        if (h.len != 3 && h.len != 4 && h.len != 6 && h.len != 8) return 0;
        for (iz q = 0; q < h.len; q++) {
            if (!gal_ishex_((u8)h.data[q])) return 0;
            d[q] = (u32)gal_hexval_((u8)h.data[q]);
        }
        u32 r, g, b, a = 255;
        if (h.len <= 4) {
            r = d[0] * 17; g = d[1] * 17; b = d[2] * 17;
            if (h.len == 4) a = d[3] * 17;
        } else {
            r = d[0] * 16 + d[1]; g = d[2] * 16 + d[3]; b = d[4] * 16 + d[5];
            if (h.len == 8) a = d[6] * 16 + d[7];
        }
        c->legacy = 1;
        c->c[0] = (f32)r / 255; c->c[1] = (f32)g / 255; c->c[2] = (f32)b / 255;
        c->alpha = (f32)a / 255;
        p->i++;
        return 1;
    }
    if (k->type == GAL_T_IDENT) {
        gal_str s = k->s;
        if (gal_strieq_(s, S("currentcolor"))) { c->kind = GAL_SC_CURRENT; p->i++; return 1; }
        if (gal_strieq_(s, S("transparent"))) { c->legacy = 1; c->alpha = 0; p->i++; return 1; }
        // binary search over the sorted names, case-insensitively
        i32 lo = 0, hi = (i32)countof(gal_named_) - 1;
        while (lo <= hi) {
            i32 mid = (lo + hi) / 2;
            char const *nm = gal_named_[mid].name;
            i32 cmp = 0;
            iz q = 0;
            for (; !cmp && q < s.len && nm[q]; q++) cmp = (i32)gal_lower_((u8)s.data[q]) - (i32)(u8)nm[q];
            if (!cmp) cmp = q < s.len ? 1 : nm[q] ? -1 : 0;
            if (!cmp) {
                u32 v = gal_named_[mid].rgb;
                c->legacy = 1;
                c->c[0] = (f32)(v >> 16) / 255; c->c[1] = (f32)(v >> 8 & 255) / 255; c->c[2] = (f32)(v & 255) / 255;
                p->i++;
                return 1;
            }
            if (cmp < 0) hi = mid - 1; else lo = mid + 1;
        }
        for (i32 q = 0; q < countof(gal_syscolors_); q++) {
            iz nl = 0;
            while (gal_syscolors_[q].name[nl]) nl++;
            gal_str z = {gal_syscolors_[q].name, nl};
            if (gal_strieq_(s, z)) {
                u32 v = gal_syscolors_[q].rgb;
                c->kind = GAL_SC_SYSTEM;
                c->legacy = 1;
                c->c[0] = (f32)(v >> 16) / 255; c->c[1] = (f32)(v >> 8 & 255) / 255; c->c[2] = (f32)(v & 255) / 255;
                p->i++;
                return 1;
            }
        }
        return 0;
    }
    if (k->type == GAL_T_FUNCTION) return gal_vcolorfn_(p, c, dark);
    return 0;
}

// Resolve a specified color for an element: currentcolor is the given
// current color, light-dark() picks by scheme.
static gal_color gal_colorresolve_(gal_scolor const *c, gal_color current, b32 dark)
{
    if (c->kind == GAL_SC_CURRENT) return current;
    if (c->kind == GAL_SC_LIGHTDARK) return gal_colorresolve_(&c->pair[dark ? 1 : 0], current, dark);
    return gal_tosrgb_(c);
}

// Serialize a specified color as CSS Color 4 says (in its own space).
static void gal_colorserial_(gal_t *t, gal_buf *b, gal_scolor const *c)
{
    if (c->kind == GAL_SC_CURRENT) { gal_bputs_(t, b, S("currentcolor")); return; }
    if (c->legacy) {
        b32 a = c->alpha < 1;
        gal_bputs_(t, b, a ? S("rgba(") : S("rgb("));
        for (i32 q = 0; q < 3; q++) {
            if (q) gal_bputs_(t, b, S(", "));
            gal_bputnum_(t, b, c->c[q] * 255.0, 3);
        }
        if (a) { gal_bputs_(t, b, S(", ")); gal_bputnum_(t, b, c->alpha, 4); }
        gal_bputc_(t, b, ')');
        return;
    }
    i32 nc = 3;
    if (c->space == GAL_CS_LAB || c->space == GAL_CS_LCH || c->space == GAL_CS_OKLAB || c->space == GAL_CS_OKLCH) {
        char const *nm = gal_csnames_[c->space];
        iz nl = 0;
        while (nm[nl]) nl++;
        gal_bput_(t, b, nm, nl);
        gal_bputc_(t, b, '(');
    } else {
        gal_bputs_(t, b, S("color("));
        if (c->space == GAL_CS_CUSTOM) { gal_bputs_(t, b, c->custom); nc = c->none >> 4; }
        else {
            char const *nm = gal_csnames_[c->space];
            iz nl = 0;
            while (nm[nl]) nl++;
            gal_bput_(t, b, nm, nl);
        }
        if (c->space == GAL_CS_CMYK) nc = 4;
        if (nc) gal_bputc_(t, b, ' ');
    }
    for (i32 q = 0; q < nc; q++) {
        if (q) gal_bputc_(t, b, ' ');
        if (q < 3 && (c->none >> q & 1)) gal_bputs_(t, b, S("none"));
        else gal_bputnum_(t, b, c->c[q], 6);
    }
    if (c->none & 8) gal_bputs_(t, b, S(" / none"));
    else if (c->alpha < 1) { gal_bputs_(t, b, S(" / ")); gal_bputnum_(t, b, c->alpha, 6); }
    gal_bputc_(t, b, ')');
}

typedef struct {
    gal_t *t;
    gal_str css;
    b32 ok, dark;
    gal_color out;
    gal_buf ser;
} gal_colorjob;

static void gal_colorjob_(void *arg)
{
    gal_colorjob *j = (gal_colorjob *)arg;
    gal_ctoks *ts = gal_ctokenize_(j->t, j->css, 0);
    gal_vp p;
    gal_zero_(&p, (iz)sizeof(p));
    p.t = j->t;
    p.cx = j->t->cx;
    p.ts = ts;
    p.end = ts->n - 1;
    gal_scolor c;
    if (!gal_vcolor_(&p, &c, j->dark) || !gal_vdone_(&p)) return;
    j->ok = 1;
    gal_color black = {0, 0, 0, 1};
    j->out = gal_colorresolve_(&c, black, j->dark);
    gal_scolor s = c;
    if (c.kind == GAL_SC_LIGHTDARK) {
        s = c.pair[j->dark ? 1 : 0];
        s.legacy = 0;   // a resolved light-dark() serializes in color()
    }
    gal_colorserial_(j->t, &j->ser, &s);
}

int32_t gal_parse_color(gal_ctx *cx, gal_str css, gal_color *out, char *serial,
                        ptrdiff_t cap, ptrdiff_t *nserial)
{
    if (!cx) return 0;
    // a scratch arena on the context's arena, reset after
    gal_mark m = gal_save(cx->arena);
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = cx->arena;
    gal_colorjob j;
    gal_zero_(&j, (iz)sizeof(j));
    j.t = &t;
    j.css = css;
    j.dark = nserial && *nserial == -1;   // tests: -1 in *nserial asks for the dark color
    b32 ran = gal_run_(&t, &cx->host, gal_colorjob_, &j);
    if (ran && j.ok) {
        if (out) *out = j.out;
        if (serial) {
            iz n = j.ser.len < cap ? j.ser.len : cap;
            gal_cpy_(serial, j.ser.data, n);
        }
        if (nserial) *nserial = j.ser.len;
    }
    gal_reset(cx->arena, m);
    return ran && j.ok;
}
// ----------------------------------------------------------------------
// Extensions: registries in the context
// ----------------------------------------------------------------------

typedef struct { gal_str name; gal_pcfn fn; void *ctx; } gal_extpc;
typedef struct { gal_str name; gal_layoutfn fn; void *ctx; } gal_extdisplay;
typedef struct { gal_str name; f32 px, em, vw, vh; } gal_extunit;
typedef struct { gal_str name; gal_atrulefn fn; void *ctx; } gal_extatrule;

struct gal_ctxx {
    gal_extpc *pc; i32 npc, cpc;
    gal_buf    uacss;           // extension UA rules
    gal_extdisplay *disp; i32 ndisp, cdisp;
    gal_extunit *units; i32 nunits, cunits;
    gal_extatrule *atrule; i32 natrule, catrule;
    struct gal_ruleset_ *ua;    // the compiled UA rules (style section)
};

static b32 gal_compileua_(gal_ctx *cx);

static struct gal_ctxx *gal_ctxx_(gal_ctx *cx)
{
    if (!cx->x) {
        cx->x = (struct gal_ctxx *)gal_alloc(cx->arena, (iz)sizeof(struct gal_ctxx),
                                             (iz)gal_alignof_(struct gal_ctxx));
    }
    return cx->x;
}

typedef struct { gal_ctx *cx; gal_str name; gal_pcfn fn; void *ctx; i32 r; gal_t *t; } gal_extjob;

static void gal_extpcjob_(void *arg)
{
    gal_extjob *j = (gal_extjob *)arg;
    struct gal_ctxx *X = j->cx->x;
    gal_extpc *e = PUSH(j->t, X->pc, X->npc, X->cpc);
    e->name = gal_strdup_(j->t, j->name);
    e->fn = j->fn;
    e->ctx = j->ctx;
    j->r = X->npc - 1;
}

int32_t gal_ext_pseudoclass(gal_ctx *cx, gal_str name, gal_pcfn match, void *ctx)
{
    if (!cx || cx->sealed || !match || name.len <= 0 || !gal_ctxx_(cx)) return -1;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = cx->arena;
    gal_extjob j = {cx, name, match, ctx, -1, &t};
    if (!gal_run_(&t, &cx->host, gal_extpcjob_, &j)) return -1;
    return j.r;
}

static i32 gal_ext_pcfind_(gal_ctx *cx, gal_str name)
{
    if (!cx->x) return -1;
    for (i32 i = 0; i < cx->x->npc; i++) if (gal_strieq_(cx->x->pc[i].name, name)) return i;
    return -1;
}

static void gal_extuajob_(void *arg)
{
    gal_extjob *j = (gal_extjob *)arg;
    gal_bputs_(j->t, &j->cx->x->uacss, j->name);
    gal_bputc_(j->t, &j->cx->x->uacss, '\n');
    j->r = 0;
}

int32_t gal_ext_uastyle(gal_ctx *cx, gal_str css)
{
    if (!cx || cx->sealed || css.len < 0 || !gal_ctxx_(cx)) return -1;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = cx->arena;
    gal_extjob j = {cx, css, 0, 0, -1, &t};
    if (!gal_run_(&t, &cx->host, gal_extuajob_, &j)) return -1;
    if (!gal_compileua_(cx)) return -1;
    return j.r;
}

static i32 gal_ext_displayfind_(gal_ctx *cx, gal_str name)
{
    if (!cx->x) return -1;
    for (i32 i = 0; i < cx->x->ndisp; i++) if (gal_strieq_(cx->x->disp[i].name, name)) return i;
    return -1;
}

typedef struct { gal_ctx *cx; gal_str name; f32 px, em, vw, vh; i32 r; gal_t *t; } gal_extunitjob;

static void gal_extunitjob_(void *arg)
{
    gal_extunitjob *j = (gal_extunitjob *)arg;
    struct gal_ctxx *X = j->cx->x;
    gal_extunit *u = PUSH(j->t, X->units, X->nunits, X->cunits);
    u->name = gal_strdup_(j->t, j->name);
    u->px = j->px; u->em = j->em; u->vw = j->vw; u->vh = j->vh;
    j->r = X->nunits - 1;
}

int32_t gal_ext_unit(gal_ctx *cx, gal_str name, float px, float em, float vw, float vh)
{
    if (!cx || cx->sealed || name.len <= 0 || !gal_ctxx_(cx)) return -1;
    if (gal_unitfind_(name) >= 0) return -1;
    if (cx->x->nunits >= 127) return -1;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = cx->arena;
    gal_extunitjob j = {cx, name, px, em, vw, vh, -1, &t};
    if (!gal_run_(&t, &cx->host, gal_extunitjob_, &j)) return -1;
    return j.r;
}

// A unit by name: built-in, or registered (GAL_U_CUSTOM + index); -1.
static i32 gal_unitfind2_(gal_ctx *cx, gal_str s)
{
    i32 u = gal_unitfind_(s);
    if (u >= 0 || !cx || !cx->x) return u;
    for (i32 i = 0; i < cx->x->nunits; i++) if (gal_strieq_(cx->x->units[i].name, s)) return GAL_U_CUSTOM + i;
    return -1;
}

typedef struct { gal_ctx *cx; gal_str name; gal_atrulefn fn; void *ctx; i32 r; gal_t *t; } gal_extatjob;

static void gal_extatjob_(void *arg)
{
    gal_extatjob *j = (gal_extatjob *)arg;
    struct gal_ctxx *X = j->cx->x;
    gal_extatrule *a = PUSH(j->t, X->atrule, X->natrule, X->catrule);
    a->name = gal_strdup_(j->t, j->name);
    a->fn = j->fn;
    a->ctx = j->ctx;
    j->r = X->natrule - 1;
}

int32_t gal_ext_atrule(gal_ctx *cx, gal_str name, gal_atrulefn fn, void *ctx)
{
    if (!cx || cx->sealed || name.len <= 0 || !fn || !gal_ctxx_(cx)) return -1;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = cx->arena;
    gal_extatjob j = {cx, name, fn, ctx, -1, &t};
    if (!gal_run_(&t, &cx->host, gal_extatjob_, &j)) return -1;
    return j.r;
}
// ----------------------------------------------------------------------
// Selectors Level 4
// ----------------------------------------------------------------------

// A complex selector is compiled to an array of simple selectors read
// right to left: the rightmost compound first, then a combinator entry,
// then the compound to its left, and so on. "div > p.x" is
// [p, .x, >, div]. Matching walks it from the start.
enum {
    GAL_SS_TYPE,        // name/lname: element name (as written, lowered)
    GAL_SS_UNIVERSAL,
    GAL_SS_ID, GAL_SS_CLASS,
    GAL_SS_ATTR,        // op: GAL_SA_; value; flags: GAL_SF_
    GAL_SS_PSEUDO,      // op: GAL_PC_
    GAL_SS_PSEUDOELEM,  // op: GAL_PSEUDO_
    GAL_SS_COMB,        // op: GAL_SC_ (the combinator to the left)
    GAL_SS_NEVER,       // never matches (unknown names, unsupported states)
};
enum { GAL_SC_DESC, GAL_SC_CHILD, GAL_SC_NEXT, GAL_SC_SUBSEQ };
enum { GAL_SA_EXISTS, GAL_SA_EQ, GAL_SA_INCLUDES, GAL_SA_DASH, GAL_SA_PREFIX,
       GAL_SA_SUFFIX, GAL_SA_SUBSTR };
enum { GAL_SF_ICASE = 1, GAL_SF_SCASE = 2, GAL_SF_ANYNS = 4, GAL_SF_NONS = 8 };

#define GAL_PSEUDOCLASSES(X) \
    X(ROOT, "root") X(EMPTY, "empty") X(FIRST_CHILD, "first-child") \
    X(LAST_CHILD, "last-child") X(ONLY_CHILD, "only-child") X(FIRST_OF_TYPE, "first-of-type") \
    X(LAST_OF_TYPE, "last-of-type") X(ONLY_OF_TYPE, "only-of-type") \
    X(NTH_CHILD, "nth-child") X(NTH_LAST_CHILD, "nth-last-child") \
    X(NTH_OF_TYPE, "nth-of-type") X(NTH_LAST_OF_TYPE, "nth-last-of-type") \
    X(NOT, "not") X(IS, "is") X(WHERE, "where") X(HAS, "has") \
    X(ANY_LINK, "any-link") X(LINK, "link") X(VISITED, "visited") \
    X(CHECKED, "checked") X(DISABLED, "disabled") X(ENABLED, "enabled") \
    X(REQUIRED, "required") X(OPTIONAL, "optional") X(READ_ONLY, "read-only") \
    X(READ_WRITE, "read-write") X(PLACEHOLDER_SHOWN, "placeholder-shown") \
    X(DEFAULT, "default") X(INDETERMINATE, "indeterminate") X(LANG, "lang") \
    X(DIR, "dir") X(SCOPE, "scope") X(DEFINED, "defined") X(HOVER, "hover") \
    X(ACTIVE, "active") X(FOCUS, "focus") X(FOCUS_VISIBLE, "focus-visible") \
    X(FOCUS_WITHIN, "focus-within") X(TARGET, "target") X(OPEN, "open") \
    X(POPOVER_OPEN, "popover-open") X(MODAL, "modal") X(FULLSCREEN, "fullscreen") \
    X(AUTOFILL, "autofill") X(INVALID, "invalid") X(VALID, "valid") \
    X(IN_RANGE, "in-range") X(OUT_OF_RANGE, "out-of-range") X(USER_INVALID, "user-invalid") \
    X(USER_VALID, "user-valid") X(PLAYING, "playing") X(PAUSED, "paused") \
    X(CUSTOM, "-galley-custom")
enum {
#define X(id, s) GAL_PC_##id,
    GAL_PSEUDOCLASSES(X)
#undef X
};
static gal_str const gal_pcnames_[] = {
#define X(id, s) {s, (iz)sizeof(s)-1},
    GAL_PSEUDOCLASSES(X)
#undef X
};

typedef struct {
    u8  kind, op, flags, ns;   // ns: GAL_NS_ + 1 for type selectors with a namespace, 0 any
    gal_atom name, lname;
    gal_str value;
    i32 a, b;                  // An+B
    i32 sub;                   // nested selector list (index in gal_sels.lists), -1 none
} gal_simple;

typedef struct {
    i32 first, n;              // simple selectors [first, first+n) in gal_sels.s
    u32 spec;                  // specificity a<<20 | b<<10 | c (each saturating at 1023)
    u8  pseudo;                // GAL_PSEUDO_ of a trailing pseudo-element
    u8  relative;              // :has() argument: starts with an implied anchor
    u8  pad[2];
    u32 bloom[4];              // hashes of names ancestors must have (0 unused)
} gal_complex;

typedef struct { i32 first, n; } gal_sellist;   // complex selectors [first, first+n)

// Selectors of a style sheet (or of the context's UA sheet).
typedef struct {
    gal_simple  *s;   i32 ns, cs;
    gal_complex *c;   i32 nc, cc;
    gal_sellist *lists; i32 nl, cl;
} gal_sels;

// Per-element facts used by matching, computed once per document.
typedef struct {
    gal_atom  id;
    gal_atom const *cls; i32 ncls;
    i32 parent;          // parent element (index), -1 for none
    i32 idx, nsib;       // 1-based index among element siblings, and their count
    i32 tidx, ntsib;     // the same among siblings with the same name
    u64 bloom[4];        // ancestors' ids, classes and names
} gal_einfo;

// ---- parsing ----

typedef struct {
    gal_t *t;
    gal_ctx *cx;
    gal_doc *d;          // null: compiling for the context (UA sheet)
    gal_ctoks const *ts;
    gal_sels *S;
    i32 depth;
    b32 bad;
    b32 forgiving;
} gal_spar;

// An atom for a name, without making one in a document (a selector
// naming something no element has can never match: 0). For the
// context's own sheets, names are made.
static gal_atom gal_selatom_(gal_spar *p, gal_str s)
{
    if (!p->d) return gal_atoms_find_(&p->cx->atoms, s, gal_hash_(s)) ?
        gal_atoms_find_(&p->cx->atoms, s, gal_hash_(s)) :
        gal_atoms_add_(p->t, &p->cx->atoms, s, gal_hash_(s));
    return gal_atom_find2_(p->cx, p->d->x, s);
}

static gal_atom gal_selatomlower_(gal_spar *p, gal_str s)
{
    char tmp[128];
    if (s.len > (iz)sizeof(tmp)) {
        char *q = NEWRAW(p->t, s.len, char);
        for (iz i = 0; i < s.len; i++) q[i] = (char)gal_lower_((u8)s.data[i]);
        gal_str l = {q, s.len};
        return gal_selatom_(p, l);
    }
    for (iz i = 0; i < s.len; i++) tmp[i] = (char)gal_lower_((u8)s.data[i]);
    gal_str l = {tmp, s.len};
    if (!p->d) {
        // the context keeps the name: copy it
        return gal_selatom_(p, gal_strdup_(p->t, l));
    }
    return gal_selatom_(p, l);
}

static gal_simple *gal_spush_(gal_spar *p, i32 kind)
{
    if (p->S->ns >= (1 << 24)) { p->bad = 1; gal_oom_(p->t); }
    gal_simple *s = PUSH(p->t, p->S->s, p->S->ns, p->S->cs);
    s->kind = (u8)kind;
    s->sub = -1;
    return s;
}

static i32 gal_sellist_(gal_spar *p, i32 beg, i32 end, b32 relative, b32 forgiving);

// HTML attributes whose values match case-insensitively in selectors.
static b32 gal_attr_icase_(gal_str name)
{
    static char const *const names[] = {
        "accept", "accept-charset", "align", "alink", "axis", "bgcolor", "charset", "checked",
        "clear", "codetype", "color", "compact", "declare", "defer", "dir", "direction",
        "disabled", "enctype", "face", "frame", "hreflang", "http-equiv", "lang", "language",
        "link", "media", "method", "multiple", "nohref", "noresize", "noshade", "nowrap",
        "readonly", "rel", "rev", "rules", "scope", "scrolling", "selected", "shape",
        "target", "text", "type", "valign", "valuetype", "vlink",
    };
    for (i32 i = 0; i < countof(names); i++) {
        iz n = 0;
        while (names[i][n]) n++;
        gal_str z = {names[i], n};
        if (gal_streq_(name, z)) return 1;
    }
    return 0;
}

// A compound selector at p's position [*pi, end). Simple selectors are
// pushed in order; returns 0 if there were none. Its specificity adds to
// *spec. A pseudo-element sets *pseudo.
static b32 gal_scompound_(gal_spar *p, i32 *pi, i32 end, u32 *spec, u8 *pseudo)
{
    gal_ctoks const *ts = p->ts;
    i32 i = *pi, count = 0;
    gal_ctok const *T = ts->t;
    // type or universal, with an optional namespace prefix
    {
        i32 j = i;
        i32 ns = -1;   // -1: none given (any); 0: any (*|); 1+: GAL_NS_+1; -2: no namespace (|E)
        if (j < end && T[j].type == GAL_T_COLUMN) { p->bad = 1; return 0; }
        if (j + 1 < end && T[j+1].type == GAL_T_DELIM && T[j+1].s.data[0] == '|' &&
            (T[j].type == GAL_T_IDENT || gal_vdelim_(&T[j], '*')) &&
            j + 2 < end && (T[j+2].type == GAL_T_IDENT || gal_vdelim_(&T[j+2], '*'))) {
            if (gal_vdelim_(&T[j], '*')) ns = 0;
            else if (gal_strieq_(T[j].s, S("svg"))) ns = 1 + GAL_NS_SVG;
            else if (gal_strieq_(T[j].s, S("html"))) ns = 1 + GAL_NS_HTML;
            else if (gal_strieq_(T[j].s, S("math"))) ns = 1 + GAL_NS_MATHML;
            else { p->bad = 1; return 0; }   // undeclared prefix
            j += 2;
        } else if (gal_vdelim_(&T[j], '|') && j + 1 < end && (T[j+1].type == GAL_T_IDENT || gal_vdelim_(&T[j+1], '*'))) {
            ns = -2;
            j += 1;
        }
        if (j < end && T[j].type == GAL_T_IDENT) {
            gal_simple *s = gal_spush_(p, GAL_SS_TYPE);
            s->name = gal_selatom_(p, T[j].s);
            s->lname = gal_selatomlower_(p, T[j].s);
            s->ns = (u8)(ns > 0 ? ns : ns == -2 ? 255 : 0);
            if (!s->name && !s->lname) s->kind = GAL_SS_NEVER;
            *spec += 1;
            i = j + 1;
            count++;
        } else if (j < end && gal_vdelim_(&T[j], '*')) {
            if (ns > 0 || ns == -2) {
                gal_simple *s = gal_spush_(p, GAL_SS_UNIVERSAL);
                s->ns = (u8)(ns > 0 ? ns : 255);
                count++;
            } else count++;   // * alone adds nothing to match
            i = j + 1;
        } else if (ns != -1) { p->bad = 1; return 0; }
    }
    for (;;) {
        if (i >= end) break;
        gal_ctok const *k = &T[i];
        if (k->type == GAL_T_HASH) {
            if (!(k->flags & GAL_TF_ID)) { p->bad = 1; return 0; }
            gal_simple *s = gal_spush_(p, GAL_SS_ID);
            s->name = gal_selatom_(p, k->s);
            if (!s->name) s->kind = GAL_SS_NEVER;
            *spec += 1u << 20;
            i++;
        } else if (gal_vdelim_(k, '.')) {
            if (i + 1 >= end || T[i+1].type != GAL_T_IDENT) { p->bad = 1; return 0; }
            gal_simple *s = gal_spush_(p, GAL_SS_CLASS);
            s->name = gal_selatom_(p, T[i+1].s);
            if (!s->name) s->kind = GAL_SS_NEVER;
            *spec += 1u << 10;
            i += 2;
        } else if (k->type == GAL_T_LBRACKET) {
            i32 close = k->match;
            if (close > end || T[close].type != GAL_T_RBRACKET) { p->bad = 1; return 0; }
            gal_vp v;
            gal_zero_(&v, (iz)sizeof(v));
            v.t = p->t; v.ts = ts; v.i = i + 1; v.end = close;
            gal_ctok const *n = gal_vpeek_(&v);
            u8 flags = 0;
            // [ns|attr]
            if (n && (gal_vdelim_(n, '*') || n->type == GAL_T_IDENT) && v.i + 2 < close &&
                gal_vdelim_(&T[v.i+1], '|') && T[v.i+2].type == GAL_T_IDENT) {
                if (gal_vdelim_(n, '*')) flags |= GAL_SF_ANYNS;
                v.i += 2;
                n = &T[v.i];
            } else if (n && gal_vdelim_(n, '|') && v.i + 1 < close && T[v.i+1].type == GAL_T_IDENT) {
                flags |= GAL_SF_NONS;
                v.i += 1;
                n = &T[v.i];
            }
            if (!n || n->type != GAL_T_IDENT) { p->bad = 1; return 0; }
            gal_simple *s = gal_spush_(p, GAL_SS_ATTR);
            s->name = gal_selatom_(p, n->s);
            s->lname = gal_selatomlower_(p, n->s);
            b32 icasedefault = gal_attr_icase_(n->s);
            v.i++;
            n = gal_vpeek_(&v);
            s->op = GAL_SA_EXISTS;
            if (n) {
                i32 op = -1;
                if (gal_vdelim_(n, '=')) op = GAL_SA_EQ;
                else if (n->type == GAL_T_INCLUDES) op = GAL_SA_INCLUDES;
                else if (n->type == GAL_T_DASHMATCH) op = GAL_SA_DASH;
                else if (n->type == GAL_T_PREFIX) op = GAL_SA_PREFIX;
                else if (n->type == GAL_T_SUFFIX) op = GAL_SA_SUFFIX;
                else if (n->type == GAL_T_SUBSTRING) op = GAL_SA_SUBSTR;
                if (op < 0) { p->bad = 1; return 0; }
                v.i++;
                n = gal_vpeek_(&v);
                if (!n || (n->type != GAL_T_IDENT && n->type != GAL_T_STRING)) { p->bad = 1; return 0; }
                s->op = (u8)op;
                s->value = n->s;
                v.i++;
                n = gal_vpeek_(&v);
                if (gal_vident_(n, "i")) { flags |= GAL_SF_ICASE; v.i++; }
                else if (gal_vident_(n, "s")) { flags |= GAL_SF_SCASE; v.i++; }
                else if (icasedefault) flags |= GAL_SF_ICASE;
                if (!gal_vdone_(&v)) { p->bad = 1; return 0; }
            }
            s->flags = flags;
            if (!s->name && !s->lname) s->kind = GAL_SS_NEVER;
            *spec += 1u << 10;
            i = close + 1;
        } else if (k->type == GAL_T_COLON) {
            b32 elem = i + 1 < end && T[i+1].type == GAL_T_COLON;
            i32 j = i + (elem ? 2 : 1);
            if (j >= end) { p->bad = 1; return 0; }
            gal_ctok const *n = &T[j];
            gal_str name = n->s;
            if (n->type != GAL_T_IDENT && n->type != GAL_T_FUNCTION) { p->bad = 1; return 0; }
            // pseudo-elements, and the legacy single-colon four
            i32 pe = -1;
            if (n->type == GAL_T_IDENT) {
                if (gal_strieq_(name, S("before"))) pe = GAL_PSEUDO_BEFORE;
                else if (gal_strieq_(name, S("after"))) pe = GAL_PSEUDO_AFTER;
                else if (gal_strieq_(name, S("first-line")) || gal_strieq_(name, S("first-letter"))) pe = GAL_PSEUDO_COUNT;
                else if (elem && gal_strieq_(name, S("marker"))) pe = GAL_PSEUDO_MARKER;
                else if (elem && gal_strieq_(name, S("placeholder"))) pe = GAL_PSEUDO_PLACEHOLDER;
                else if (elem && (gal_strieq_(name, S("selection")) || gal_strieq_(name, S("backdrop")) ||
                                  gal_strieq_(name, S("file-selector-button")) || gal_strieq_(name, S("cue")) ||
                                  (name.len > 1 && name.data[0] == '-'))) pe = GAL_PSEUDO_COUNT;
                if (elem && pe < 0) { p->bad = 1; return 0; }
            } else if (elem) {
                pe = GAL_PSEUDO_COUNT;   // ::part(), ::slotted(), ::highlight(): never match
            }
            if (pe >= 0) {
                if (*pseudo) { p->bad = 1; return 0; }
                // GAL_PSEUDO_COUNT marks pseudo-elements galley does not
                // generate: the rule is kept (valid) but never applies.
                *pseudo = (u8)pe;
                *spec += 1;
                i = n->type == GAL_T_FUNCTION ? n->match + 1 : j + 1;
                count++;
                continue;
            }
            if (*pseudo) {
                // only user-action pseudo-classes may follow a pseudo-element
                if (!(gal_strieq_(name, S("hover")) || gal_strieq_(name, S("focus")) || gal_strieq_(name, S("active")))) {
                    p->bad = 1;
                    return 0;
                }
                gal_spush_(p, GAL_SS_NEVER);
                i = j + 1;
                continue;
            }
            i32 pc = -1;
            for (i32 q = 0; q < countof(gal_pcnames_); q++) {
                if (gal_strieq_(name, gal_pcnames_[q])) { pc = q; break; }
            }
            if (pc < 0 && (gal_strieq_(name, S("matches")) || gal_strieq_(name, S("-webkit-any")))) pc = GAL_PC_IS;
            if (pc < 0) {
                // an extension's pseudo-class?
                i32 x = gal_ext_pcfind_(p->cx, name);
                if (x < 0) { p->bad = 1; return 0; }
                gal_simple *s = gal_spush_(p, GAL_SS_PSEUDO);
                s->op = GAL_PC_CUSTOM;
                s->a = x;
                if (n->type == GAL_T_FUNCTION) {
                    // the argument, as source text
                    i32 close = n->match > end ? end : n->match;
                    i32 a0 = T[j].pos + T[j].len, a1 = T[close].pos;
                    s->value.data = ts->src.data + a0;
                    s->value.len = a1 > a0 ? a1 - a0 : 0;
                    i = close + 1;
                } else i = j + 1;
                *spec += 1u << 10;
                continue;
            }
            b32 fn = n->type == GAL_T_FUNCTION;
            b32 wantfn = pc == GAL_PC_NTH_CHILD || pc == GAL_PC_NTH_LAST_CHILD || pc == GAL_PC_NTH_OF_TYPE ||
                         pc == GAL_PC_NTH_LAST_OF_TYPE || pc == GAL_PC_NOT || pc == GAL_PC_IS ||
                         pc == GAL_PC_WHERE || pc == GAL_PC_HAS || pc == GAL_PC_LANG || pc == GAL_PC_DIR;
            if (fn != wantfn) { p->bad = 1; return 0; }
            gal_simple *s = gal_spush_(p, GAL_SS_PSEUDO);
            s->op = (u8)pc;
            i32 sidx = (i32)(s - p->S->s);
            if (!fn) {
                *spec += 1u << 10;
                i = j + 1;
                continue;
            }
            i32 close = n->match, ab = j + 1;
            if (close > end) close = end;
            if (pc == GAL_PC_NOT || pc == GAL_PC_IS || pc == GAL_PC_WHERE || pc == GAL_PC_HAS) {
                if (++p->depth > GAL_MAX_SELECTOR_DEPTH) { p->bad = 1; return 0; }
                if (pc == GAL_PC_HAS && p->S->s[sidx].kind == GAL_SS_PSEUDO) {
                    // :has() cannot nest :has()
                }
                i32 l = gal_sellist_(p, ab, close, pc == GAL_PC_HAS, pc == GAL_PC_IS || pc == GAL_PC_WHERE);
                p->depth--;
                if (l < 0) { p->bad = 1; return 0; }
                p->S->s[sidx].sub = l;
                if (pc != GAL_PC_WHERE) {
                    u32 mx = 0;
                    gal_sellist L = p->S->lists[l];
                    for (i32 q = 0; q < L.n; q++) if (p->S->c[L.first + q].spec > mx) mx = p->S->c[L.first + q].spec;
                    *spec += mx;
                }
            } else if (pc == GAL_PC_LANG || pc == GAL_PC_DIR) {
                gal_vp v;
                gal_zero_(&v, (iz)sizeof(v));
                v.t = p->t; v.ts = ts; v.i = ab; v.end = close;
                gal_ctok const *a = gal_vpeek_(&v);
                if (!a || (a->type != GAL_T_IDENT && a->type != GAL_T_STRING)) { p->bad = 1; return 0; }
                p->S->s[sidx].value = a->s;
                v.i++;
                if (pc == GAL_PC_DIR) {
                    if (gal_strieq_(a->s, S("ltr"))) p->S->s[sidx].a = 0;
                    else if (gal_strieq_(a->s, S("rtl"))) p->S->s[sidx].a = 1;
                    else { p->bad = 1; return 0; }
                }
                if (!gal_vdone_(&v)) { p->bad = 1; return 0; }
                *spec += 1u << 10;
            } else {
                // An+B [of S]
                i32 of = close;
                if (pc == GAL_PC_NTH_CHILD || pc == GAL_PC_NTH_LAST_CHILD) {
                    for (i32 q = ab; q < close; q++) {
                        if (T[q].type == GAL_T_IDENT && gal_strieq_(T[q].s, S("of"))) { of = q; break; }
                    }
                }
                i32 a, b;
                if (!gal_css_anb(ts, ab, of, &a, &b)) { p->bad = 1; return 0; }
                p->S->s[sidx].a = a;
                p->S->s[sidx].b = b;
                *spec += 1u << 10;
                if (of < close) {
                    if (++p->depth > GAL_MAX_SELECTOR_DEPTH) { p->bad = 1; return 0; }
                    i32 l = gal_sellist_(p, of + 1, close, 0, 0);
                    p->depth--;
                    if (l < 0) { p->bad = 1; return 0; }
                    p->S->s[sidx].sub = l;
                    u32 mx = 0;
                    gal_sellist L = p->S->lists[l];
                    for (i32 q = 0; q < L.n; q++) if (p->S->c[L.first + q].spec > mx) mx = p->S->c[L.first + q].spec;
                    *spec += mx;
                }
            }
            i = close + 1;
        } else {
            break;
        }
        count++;
    }
    *pi = i;
    return count > 0;
}

static u32 gal_bloomhash_(gal_atom a, u32 salt) { return ((u32)a * 2654435761u) ^ salt; }

// A complex selector from tokens [beg, end). Compounds are parsed left to
// right, then the array is reversed by compound into matching order.
static b32 gal_scomplex_(gal_spar *p, i32 beg, i32 end, b32 relative, gal_complex *out)
{
    gal_ctok const *T = p->ts->t;
    i32 i = beg;
    while (i < end && T[i].type == GAL_T_WS) i++;
    while (end > i && T[end-1].type == GAL_T_WS) end--;
    if (i >= end) return 0;
    i32 first = p->S->ns;
    u32 spec = 0;
    u8 pseudo = 0;
    // compound boundaries: start index of each compound and the
    // combinator after it
    i32 starts[GAL_MAX_SELECTOR + 1], combs[GAL_MAX_SELECTOR + 1], nb = 0;
    i32 lead = -1;   // relative selectors: leading combinator
    if (relative) {
        gal_ctok const *k = &T[i];
        if (gal_vdelim_(k, '>')) lead = GAL_SC_CHILD;
        else if (gal_vdelim_(k, '+')) lead = GAL_SC_NEXT;
        else if (gal_vdelim_(k, '~')) lead = GAL_SC_SUBSEQ;
        if (lead >= 0) { i++; while (i < end && T[i].type == GAL_T_WS) i++; }
        else lead = GAL_SC_DESC;
    }
    for (;;) {
        if (nb >= GAL_MAX_SELECTOR) return 0;
        starts[nb] = p->S->ns;
        if (pseudo) return 0;   // nothing may follow a pseudo-element's compound
        if (!gal_scompound_(p, &i, end, &spec, &pseudo) || p->bad) return 0;
        // combinator
        b32 ws = 0;
        while (i < end && T[i].type == GAL_T_WS) { i++; ws = 1; }
        if (i >= end) { combs[nb++] = -1; break; }
        i32 c = -1;
        if (gal_vdelim_(&T[i], '>')) c = GAL_SC_CHILD;
        else if (gal_vdelim_(&T[i], '+')) c = GAL_SC_NEXT;
        else if (gal_vdelim_(&T[i], '~')) c = GAL_SC_SUBSEQ;
        if (c >= 0) { i++; while (i < end && T[i].type == GAL_T_WS) i++; }
        else if (ws) c = GAL_SC_DESC;
        else return 0;
        combs[nb++] = c;
    }
    // Reorder: compounds right to left, each followed by the combinator
    // that joins it to the one on its left.
    i32 total = p->S->ns - first;
    gal_simple *tmp = NEWRAW(p->t, total + nb + 1, gal_simple);
    i32 n = 0;
    for (i32 k = nb - 1; k >= 0; k--) {
        i32 s0 = starts[k], s1 = k + 1 < nb ? starts[k + 1] : p->S->ns;
        for (i32 q = s0; q < s1; q++) tmp[n++] = p->S->s[q];
        if (k > 0) {
            gal_simple c;
            gal_zero_(&c, (iz)sizeof(c));
            c.kind = GAL_SS_COMB;
            c.op = (u8)combs[k - 1];
            c.sub = -1;
            tmp[n++] = c;
        }
    }
    if (relative) {
        // the anchor: a combinator to an implicit compound that is the
        // :has() subject itself (matched by position, see gal_hasmatch_)
        gal_simple c;
        gal_zero_(&c, (iz)sizeof(c));
        c.kind = GAL_SS_COMB;
        c.op = (u8)lead;
        c.sub = -1;
        tmp[n++] = c;
    }
    p->S->ns = first;
    GROW(p->t, p->S->s, p->S->cs, first + n);
    for (i32 q = 0; q < n; q++) p->S->s[first + q] = tmp[q];
    p->S->ns = first + n;
    out->first = first;
    out->n = n;
    out->spec = spec;
    out->pseudo = pseudo;
    out->relative = (u8)relative;
    // ancestor bloom hashes: ids, classes and names in compounds left of
    // descendant or child combinators (not past sibling combinators)
    i32 nh = 0;
    b32 anc = 0;
    gal_zero_(out->bloom, (iz)sizeof(out->bloom));
    if (!relative) {
        for (i32 q = 0; q < n && nh < 4; q++) {
            gal_simple *s = &p->S->s[first + q];
            if (s->kind == GAL_SS_COMB) {
                if (s->op == GAL_SC_DESC || s->op == GAL_SC_CHILD) anc = 1;
                else break;
                continue;
            }
            if (!anc) continue;
            if (s->kind == GAL_SS_ID && s->name) out->bloom[nh++] = gal_bloomhash_(s->name, 0x1d);
            else if (s->kind == GAL_SS_CLASS && s->name) out->bloom[nh++] = gal_bloomhash_(s->name, 0xc1);
            else if (s->kind == GAL_SS_TYPE && s->lname && s->ns == 0 && s->name == s->lname) out->bloom[nh++] = gal_bloomhash_(s->lname, 0x7a);
        }
    }
    return 1;
}

// A selector list from [beg, end); its index in S->lists, or -1 if
// invalid. Forgiving lists (:is, :where) drop invalid entries.
static i32 gal_sellist_(gal_spar *p, i32 beg, i32 end, b32 relative, b32 forgiving)
{
    gal_ctok const *T = p->ts->t;
    // complex selectors are added at the end of S->c, after any nested
    // ones made while parsing them: collect first, append after
    gal_complex buf[16], *cs = buf;
    i32 n = 0, cap = 16;
    i32 i = beg;
    for (;;) {
        i32 j = i;
        while (j < end && T[j].type != GAL_T_COMMA) j = gal_cnext_(p->ts, j, end);
        gal_complex c;
        gal_zero_(&c, (iz)sizeof(c));
        b32 bad0 = p->bad;
        p->bad = 0;
        i32 mark = p->S->ns;
        b32 ok = gal_scomplex_(p, i, j, relative, &c) && !p->bad;
        p->bad = bad0;
        if (ok) {
            if (n == cap) {
                gal_complex *nc = NEWRAW(p->t, cap * 2, gal_complex);
                gal_cpy_(nc, cs, (iz)n * (iz)sizeof(*cs));
                cs = nc;
                cap *= 2;
            }
            cs[n++] = c;
        } else {
            p->S->ns = mark;
            if (!forgiving) return -1;
        }
        if (j >= end) break;
        i = j + 1;
    }
    if (!n && !forgiving) return -1;
    i32 first = p->S->nc;
    for (i32 q = 0; q < n; q++) *PUSH(p->t, p->S->c, p->S->nc, p->S->cc) = cs[q];
    gal_sellist *L = PUSH(p->t, p->S->lists, p->S->nl, p->S->cl);
    L->first = first;
    L->n = n;
    return (i32)(L - p->S->lists);
}

// ---- matching ----

typedef struct {
    gal_doc *d;
    gal_sels const *S;
    gal_einfo const *E;
    i32 scope;            // :scope element, -1 for the root
    i32 hasdepth;
} gal_mctx;

enum { GAL_M_YES, GAL_M_LOCAL, GAL_M_ALLSIB, GAL_M_ALL };

static b32 gal_listmatch_(gal_mctx *m, i32 list, i32 e);
static b32 gal_hasmatch_(gal_mctx *m, i32 list, i32 e);

static gal_node const *gal_enode_(gal_doc *d, i32 e) { return &d->nodes[d->elems[e]]; }

// Attribute value test.
static b32 gal_attrtest_(gal_simple const *s, gal_str v)
{
    gal_str w = s->value;
    b32 ic = (s->flags & GAL_SF_ICASE) != 0;
#define EQ_(a, b) (ic ? gal_lower_((u8)(a)) == gal_lower_((u8)(b)) : (a) == (b))
    switch (s->op) {
    case GAL_SA_EXISTS: return 1;
    case GAL_SA_EQ:
        if (v.len != w.len) return 0;
        for (iz i = 0; i < v.len; i++) if (!EQ_(v.data[i], w.data[i])) return 0;
        return 1;
    case GAL_SA_INCLUDES: {
        if (!w.len) return 0;
        for (iz i = 0; i < w.len; i++) if (gal_isspace_((u8)w.data[i])) return 0;
        iz i = 0;
        while (i < v.len) {
            while (i < v.len && gal_isspace_((u8)v.data[i])) i++;
            iz j = i;
            while (j < v.len && !gal_isspace_((u8)v.data[j])) j++;
            if (j - i == w.len) {
                b32 ok = 1;
                for (iz q = 0; q < w.len && ok; q++) ok = EQ_(v.data[i + q], w.data[q]);
                if (ok) return 1;
            }
            i = j;
        }
        return 0;
    }
    case GAL_SA_DASH:
        if (v.len < w.len) return 0;
        for (iz i = 0; i < w.len; i++) if (!EQ_(v.data[i], w.data[i])) return 0;
        return v.len == w.len || v.data[w.len] == '-';
    case GAL_SA_PREFIX:
        if (!w.len || v.len < w.len) return 0;
        for (iz i = 0; i < w.len; i++) if (!EQ_(v.data[i], w.data[i])) return 0;
        return 1;
    case GAL_SA_SUFFIX:
        if (!w.len || v.len < w.len) return 0;
        for (iz i = 0; i < w.len; i++) if (!EQ_(v.data[v.len - w.len + i], w.data[i])) return 0;
        return 1;
    case GAL_SA_SUBSTR:
        if (!w.len || v.len < w.len) return 0;
        for (iz i = 0; i + w.len <= v.len; i++) {
            b32 ok = 1;
            for (iz q = 0; q < w.len && ok; q++) ok = EQ_(v.data[i + q], w.data[q]);
            if (ok) return 1;
        }
        return 0;
    }
#undef EQ_
    return 0;
}

static b32 gal_nth_(i32 a, i32 b, i32 idx)
{
    if (!a) return idx == b;
    i64 n = (i64)idx - b;
    if (n % a) return 0;
    return n / a >= 0;
}

static b32 gal_hasattr_(gal_doc *d, gal_node const *n, gal_atom a)
{
    for (i32 i = 0; i < n->nattr; i++) {
        if (d->attrs[n->attr + i].name == a && d->attrs[n->attr + i].ns == GAL_NS_NONE) return 1;
    }
    return 0;
}

// The content language of an element: the nearest lang attribute.
static gal_str gal_langof_(gal_doc *d, gal_einfo const *E, i32 e)
{
    gal_str none = {"", 0};
    for (i32 q = e; q >= 0; q = E[q].parent) {
        gal_node const *n = gal_enode_(d, q);
        for (i32 i = 0; i < n->nattr; i++) {
            gal_attr const *a = &d->attrs[n->attr + i];
            if ((a->name == GAL_A_lang && a->ns == GAL_NS_NONE) || (a->name == GAL_A_lang && a->ns == GAL_NS_XML)) return a->value;
        }
    }
    return none;
}

static b32 gal_isformcontrol_(gal_atom name)
{
    return name == GAL_A_input || name == GAL_A_button || name == GAL_A_select ||
           name == GAL_A_textarea || name == GAL_A_optgroup || name == GAL_A_option ||
           name == GAL_A_fieldset;
}

static b32 gal_pcmatch_(gal_mctx *m, gal_simple const *s, i32 e)
{
    gal_doc *d = m->d;
    gal_einfo const *E = m->E;
    gal_node const *n = gal_enode_(d, e);
    b32 html = n->ns == GAL_NS_HTML;
    switch (s->op) {
    case GAL_PC_ROOT: return E[e].parent < 0 && d->nodes[d->elems[e]].parent == 0;
    case GAL_PC_SCOPE: return m->scope < 0 ? (E[e].parent < 0) : e == m->scope;
    case GAL_PC_EMPTY: {
        for (i32 c = n->first; c; c = d->nodes[c].next) {
            i32 ty = d->nodes[c].type;
            if (ty == GAL_ELEMENT) return 0;
            if (ty == GAL_TEXT && d->nodes[c].text.len) return 0;
        }
        return 1;
    }
    case GAL_PC_FIRST_CHILD: return E[e].idx == 1;
    case GAL_PC_LAST_CHILD: return E[e].idx == E[e].nsib;
    case GAL_PC_ONLY_CHILD: return E[e].nsib == 1;
    case GAL_PC_FIRST_OF_TYPE: return E[e].tidx == 1;
    case GAL_PC_LAST_OF_TYPE: return E[e].tidx == E[e].ntsib;
    case GAL_PC_ONLY_OF_TYPE: return E[e].ntsib == 1;
    case GAL_PC_NTH_CHILD: case GAL_PC_NTH_LAST_CHILD: {
        b32 last = s->op == GAL_PC_NTH_LAST_CHILD;
        if (s->sub < 0) return gal_nth_(s->a, s->b, last ? E[e].nsib - E[e].idx + 1 : E[e].idx);
        if (!gal_listmatch_(m, s->sub, e)) return 0;
        // count matching siblings before (or after) e
        i32 idx = 1;
        i32 node = d->elems[e];
        for (i32 c = last ? d->nodes[node].next : d->nodes[node].prev; c;
             c = last ? d->nodes[c].next : d->nodes[c].prev) {
            if (d->nodes[c].type == GAL_ELEMENT && gal_listmatch_(m, s->sub, d->nodes[c].elem)) idx++;
        }
        return gal_nth_(s->a, s->b, idx);
    }
    case GAL_PC_NTH_OF_TYPE: return gal_nth_(s->a, s->b, E[e].tidx);
    case GAL_PC_NTH_LAST_OF_TYPE: return gal_nth_(s->a, s->b, E[e].ntsib - E[e].tidx + 1);
    case GAL_PC_NOT: return !gal_listmatch_(m, s->sub, e);
    case GAL_PC_IS: case GAL_PC_WHERE: return gal_listmatch_(m, s->sub, e);
    case GAL_PC_HAS: return gal_hasmatch_(m, s->sub, e);
    case GAL_PC_ANY_LINK: case GAL_PC_LINK:
        return html && (n->name == GAL_A_a || n->name == GAL_A_area) && gal_hasattr_(d, n, GAL_A_href);
    case GAL_PC_CHECKED:
        if (!html) return 0;
        if (n->name == GAL_A_input) {
            gal_str ty = gal_attr_get(d, d->elems[e], GAL_A_type);
            return (gal_strieq_(ty, S("checkbox")) || gal_strieq_(ty, S("radio"))) && gal_hasattr_(d, n, GAL_A_checked);
        }
        return n->name == GAL_A_option && gal_hasattr_(d, n, GAL_A_selected);
    case GAL_PC_DISABLED: case GAL_PC_ENABLED: {
        if (!html || !gal_isformcontrol_(n->name)) return 0;
        b32 dis = gal_hasattr_(d, n, GAL_A_disabled);
        if (!dis) {
            // inside a disabled fieldset (not in its first legend)
            for (i32 q = E[e].parent; q >= 0 && !dis; q = E[q].parent) {
                gal_node const *f = gal_enode_(d, q);
                if (f->name == GAL_A_fieldset && f->ns == GAL_NS_HTML && gal_hasattr_(d, f, GAL_A_disabled)) dis = 1;
            }
        }
        return s->op == GAL_PC_DISABLED ? dis : !dis;
    }
    case GAL_PC_REQUIRED: case GAL_PC_OPTIONAL: {
        if (!html || !(n->name == GAL_A_input || n->name == GAL_A_select || n->name == GAL_A_textarea)) return 0;
        b32 req = gal_hasattr_(d, n, GAL_A_required);
        return s->op == GAL_PC_REQUIRED ? req : !req;
    }
    case GAL_PC_READ_ONLY: case GAL_PC_READ_WRITE: {
        b32 rw = 0;
        if (html && (n->name == GAL_A_input || n->name == GAL_A_textarea))
            rw = !gal_hasattr_(d, n, GAL_A_readonly) && !gal_hasattr_(d, n, GAL_A_disabled);
        if (gal_hasattr_(d, n, GAL_A_contenteditable)) rw = 1;
        return s->op == GAL_PC_READ_WRITE ? rw : !rw;
    }
    case GAL_PC_PLACEHOLDER_SHOWN:
        return html && (n->name == GAL_A_input || n->name == GAL_A_textarea) &&
               gal_hasattr_(d, n, GAL_A_placeholder) && !gal_attr_get(d, d->elems[e], GAL_A_value).len;
    case GAL_PC_DEFAULT:
        return html && ((n->name == GAL_A_option && gal_hasattr_(d, n, GAL_A_selected)) ||
                        (n->name == GAL_A_input && gal_hasattr_(d, n, GAL_A_checked)));
    case GAL_PC_OPEN:
        return html && (n->name == GAL_A_details || n->name == GAL_A_dialog) && gal_hasattr_(d, n, GAL_A_open);
    case GAL_PC_DEFINED: return 1;
    case GAL_PC_LANG: {
        gal_str l = gal_langof_(d, E, e), w = s->value;
        if (w.len == 1 && w.data[0] == '*') return l.len > 0;
        if (l.len < w.len) return 0;
        for (iz i = 0; i < w.len; i++) if (gal_lower_((u8)l.data[i]) != gal_lower_((u8)w.data[i])) return 0;
        return l.len == w.len || l.data[w.len] == '-';
    }
    case GAL_PC_DIR: {
        // the dir attribute, inherited; ltr by default
        for (i32 q = e; q >= 0; q = E[q].parent) {
            gal_str v = gal_attr_get(d, d->elems[q], GAL_A_dir);
            if (gal_strieq_(v, S("rtl"))) return s->a == 1;
            if (gal_strieq_(v, S("ltr"))) return s->a == 0;
        }
        return s->a == 0;
    }
    case GAL_PC_CUSTOM: {
        gal_extpc const *x = &d->cx->x->pc[s->a];
        return x->fn(x->ctx, d, d->elems[e], s->value) != 0;
    }
    }
    // user-action and other dynamic states: false (no interaction here)
    return 0;
}

// Does the compound at S->s[k ..] match element e? *next is set to the
// index of the combinator entry after it (or the end).
static b32 gal_compoundmatch_(gal_mctx *m, gal_simple const *s, i32 n, i32 k, i32 e, i32 *next)
{
    gal_doc *d = m->d;
    gal_node const *nd = gal_enode_(d, e);
    gal_einfo const *ei = &m->E[e];
    for (; k < n; k++) {
        gal_simple const *x = &s[k];
        switch (x->kind) {
        case GAL_SS_COMB: *next = k; return 1;
        case GAL_SS_NEVER: return 0;
        case GAL_SS_TYPE:
            if (nd->ns == GAL_NS_HTML ? nd->name != x->lname : nd->name != x->name) return 0;
            if (x->ns && x->ns != 255 && x->ns != nd->ns + 1) return 0;
            if (x->ns == 255) return 0;   // |E: elements with no namespace (none in HTML)
            break;
        case GAL_SS_UNIVERSAL:
            if (x->ns == 255) return 0;
            if (x->ns && x->ns != nd->ns + 1) return 0;
            break;
        case GAL_SS_ID:
            if (ei->id != x->name || !x->name) return 0;
            break;
        case GAL_SS_CLASS: {
            b32 f = 0;
            for (i32 q = 0; q < ei->ncls && !f; q++) f = ei->cls[q] == x->name;
            if (!f) return 0;
            break;
        }
        case GAL_SS_ATTR: {
            b32 f = 0;
            for (i32 q = 0; q < nd->nattr && !f; q++) {
                gal_attr const *a = &d->attrs[nd->attr + q];
                gal_atom want = nd->ns == GAL_NS_HTML ? x->lname : x->name;
                if (a->name != want) continue;
                if ((x->flags & GAL_SF_NONS) && a->ns != GAL_NS_NONE) continue;
                if (!(x->flags & GAL_SF_ANYNS) && a->ns != GAL_NS_NONE) continue;
                f = gal_attrtest_(x, a->value);
            }
            if (!f) return 0;
            break;
        }
        case GAL_SS_PSEUDO:
            if (!gal_pcmatch_(m, x, e)) return 0;
            break;
        case GAL_SS_PSEUDOELEM:
            break;
        }
    }
    *next = n;
    return 1;
}

static i32 gal_prevelem_(gal_doc *d, i32 e)
{
    for (i32 c = d->nodes[d->elems[e]].prev; c; c = d->nodes[c].prev) {
        if (d->nodes[c].type == GAL_ELEMENT) return d->nodes[c].elem;
    }
    return -1;
}

// Match the selector entries [k, n) against e, right to left. Returns
// GAL_M_YES, or how widely it failed, so that the combinator loops above
// stop early (the result is the same, the cost linear).
static i32 gal_matchfrom_(gal_mctx *m, gal_simple const *s, i32 n, i32 k, i32 e)
{
    i32 nx;
    if (!gal_compoundmatch_(m, s, n, k, e, &nx)) return GAL_M_LOCAL;
    if (nx >= n) return GAL_M_YES;
    i32 comb = s[nx].op;
    k = nx + 1;
    if (k >= n) return GAL_M_YES;   // relative selector anchor handled by caller
    switch (comb) {
    case GAL_SC_DESC:
        for (i32 a = m->E[e].parent; a >= 0; a = m->E[a].parent) {
            i32 r = gal_matchfrom_(m, s, n, k, a);
            if (r == GAL_M_YES || r == GAL_M_ALL) return r;
        }
        return GAL_M_ALL;
    case GAL_SC_CHILD: {
        i32 a = m->E[e].parent;
        if (a < 0) return GAL_M_ALL;
        i32 r = gal_matchfrom_(m, s, n, k, a);
        return r == GAL_M_ALLSIB ? GAL_M_LOCAL : r;
    }
    case GAL_SC_NEXT: {
        i32 a = gal_prevelem_(m->d, e);
        if (a < 0) return GAL_M_ALLSIB;
        return gal_matchfrom_(m, s, n, k, a);
    }
    case GAL_SC_SUBSEQ:
        for (i32 a = gal_prevelem_(m->d, e); a >= 0; a = gal_prevelem_(m->d, a)) {
            i32 r = gal_matchfrom_(m, s, n, k, a);
            if (r == GAL_M_YES || r == GAL_M_ALLSIB || r == GAL_M_ALL) return r;
        }
        return GAL_M_ALLSIB;
    }
    return GAL_M_LOCAL;
}

static b32 gal_complexmatch_(gal_mctx *m, gal_complex const *c, i32 e)
{
    return gal_matchfrom_(m, m->S->s + c->first, c->first + c->n - c->first, 0, e) == GAL_M_YES;
}

static b32 gal_listmatch_(gal_mctx *m, i32 list, i32 e)
{
    gal_sellist L = m->S->lists[list];
    for (i32 q = 0; q < L.n; q++) {
        gal_complex const *c = &m->S->c[L.first + q];
        if (c->pseudo) continue;   // pseudo-elements never match inside :is()
        if (gal_complexmatch_(m, c, e)) return 1;
    }
    return 0;
}

// :has(): does some element related to e by the relative selector match?
// The relative selector's entries end with the anchor combinator; the
// candidates are e's descendants, children, next sibling, or following
// siblings (and their descendants for compound chains), tested by
// matching right to left with e's position checked at the anchor.
typedef struct { gal_mctx *m; i32 anchor; } gal_hasctx;

static i32 gal_relmatch_(gal_mctx *m, gal_simple const *s, i32 n, i32 k, i32 e, i32 anchor)
{
    i32 nx;
    if (!gal_compoundmatch_(m, s, n, k, e, &nx)) return GAL_M_LOCAL;
    i32 comb = s[nx].op;
    k = nx + 1;
    b32 atanchor = k >= n;   // the next compound is the anchor itself
    switch (comb) {
    case GAL_SC_DESC:
        for (i32 a = m->E[e].parent; a >= 0; a = m->E[a].parent) {
            if (atanchor) { if (a == anchor) return GAL_M_YES; continue; }
            i32 r = gal_relmatch_(m, s, n, k, a, anchor);
            if (r == GAL_M_YES || r == GAL_M_ALL) return r;
            if (a == anchor) break;
        }
        return GAL_M_ALL;
    case GAL_SC_CHILD: {
        i32 a = m->E[e].parent;
        if (a < 0) return GAL_M_ALL;
        if (atanchor) return a == anchor ? GAL_M_YES : GAL_M_LOCAL;
        i32 r = gal_relmatch_(m, s, n, k, a, anchor);
        return r == GAL_M_ALLSIB ? GAL_M_LOCAL : r;
    }
    case GAL_SC_NEXT: {
        i32 a = gal_prevelem_(m->d, e);
        if (a < 0) return GAL_M_ALLSIB;
        if (atanchor) return a == anchor ? GAL_M_YES : GAL_M_LOCAL;
        return gal_relmatch_(m, s, n, k, a, anchor);
    }
    case GAL_SC_SUBSEQ:
        for (i32 a = gal_prevelem_(m->d, e); a >= 0; a = gal_prevelem_(m->d, a)) {
            if (atanchor) { if (a == anchor) return GAL_M_YES; continue; }
            i32 r = gal_relmatch_(m, s, n, k, a, anchor);
            if (r == GAL_M_YES || r == GAL_M_ALLSIB || r == GAL_M_ALL) return r;
        }
        return GAL_M_ALLSIB;
    }
    return GAL_M_LOCAL;
}

static b32 gal_hasmatch_(gal_mctx *m, i32 list, i32 e)
{
    gal_doc *d = m->d;
    gal_sellist L = m->S->lists[list];
    if (m->hasdepth > 0) return 0;   // :has() inside :has() is invalid; be safe
    m->hasdepth++;
    b32 found = 0;
    for (i32 q = 0; q < L.n && !found; q++) {
        gal_complex const *c = &m->S->c[L.first + q];
        gal_simple const *s = m->S->s + c->first;
        i32 n = c->n;
        // does the selector cross sibling combinators? then candidates are
        // following siblings and their subtrees; else e's subtree
        b32 sib = 0, desc = 0;
        for (i32 k = 0; k < n; k++) {
            if (s[k].kind != GAL_SS_COMB) continue;
            if (s[k].op == GAL_SC_NEXT || s[k].op == GAL_SC_SUBSEQ) sib = 1; else desc = 1;
        }
        i32 root = d->elems[e];
        // walk the candidates: e's subtree, or e's following siblings and
        // (when there are descendant combinators too) their subtrees
        i32 start = sib ? d->nodes[root].next : d->nodes[root].first;
        for (i32 c0 = start; c0 && !found; c0 = d->nodes[c0].next) {
            i32 x = c0;
            for (;;) {
                if (d->nodes[x].type == GAL_ELEMENT) {
                    if (gal_relmatch_(m, s, n, 0, d->nodes[x].elem, e) == GAL_M_YES) { found = 1; break; }
                }
                b32 down = d->nodes[x].first && (!sib || desc);
                if (down) { x = d->nodes[x].first; continue; }
                while (x != c0 && !d->nodes[x].next) x = d->nodes[x].parent;
                if (x == c0) break;
                x = d->nodes[x].next;
            }
        }
    }
    m->hasdepth--;
    return found;
}

// Element facts for matching: ids, classes, sibling indices, ancestor
// blooms. One pass in tree order (elems are in tree order, so a parent's
// entry is done before its children's).
static void gal_einfo_(gal_t *t, gal_doc *d, gal_einfo *E)
{
    gal_node *N = d->nodes;
    for (i32 e = 0; e < d->nelems; e++) {
        gal_einfo *ei = &E[e];
        gal_node *n = &N[d->elems[e]];
        i32 p = n->parent;
        ei->parent = (p && N[p].type == GAL_ELEMENT) ? N[p].elem : -1;
        if (ei->parent >= 0) {
            gal_einfo *pe = &E[ei->parent];
            gal_node *pn = &N[d->elems[ei->parent]];
            for (i32 w = 0; w < 4; w++) ei->bloom[w] = pe->bloom[w];
            u32 hs[8];
            i32 nh = 0;
            hs[nh++] = gal_bloomhash_(pn->name, 0x7a);
            if (pe->id) hs[nh++] = gal_bloomhash_(pe->id, 0x1d);
            for (i32 q = 0; q < pe->ncls && nh < 8; q++) hs[nh++] = gal_bloomhash_(pe->cls[q], 0xc1);
            for (i32 q = 0; q < nh; q++) {
                u32 h = hs[q];
                ei->bloom[(h >> 6) & 3] |= 1ull << (h & 63);
                ei->bloom[(h >> 14) & 3] |= 1ull << ((h >> 8) & 63);
            }
            // classes past 6 are not in the filter: the filter only rejects,
            // so a missing name would make it reject wrongly. Mark it full.
            if (pe->ncls > 6) for (i32 w = 0; w < 4; w++) ei->bloom[w] = ~0ull;
        }
        // id and classes
        for (i32 q = 0; q < n->nattr; q++) {
            gal_attr *a = &d->attrs[n->attr + q];
            if (a->ns != GAL_NS_NONE) continue;
            if (a->name == GAL_A_id && a->value.len) ei->id = gal_intern_(t, d, a->value);
            if (a->name == GAL_A_class) {
                gal_str v = a->value;
                i32 cnt = 0;
                for (iz i = 0; i < v.len;) {
                    while (i < v.len && gal_isspace_((u8)v.data[i])) i++;
                    if (i >= v.len) break;
                    while (i < v.len && !gal_isspace_((u8)v.data[i])) i++;
                    cnt++;
                }
                gal_atom *cls = NEW(t, cnt ? cnt : 1, gal_atom);
                cnt = 0;
                for (iz i = 0; i < v.len;) {
                    while (i < v.len && gal_isspace_((u8)v.data[i])) i++;
                    if (i >= v.len) break;
                    iz j = i;
                    while (j < v.len && !gal_isspace_((u8)v.data[j])) j++;
                    gal_str w = {v.data + i, j - i};
                    cls[cnt++] = gal_intern_(t, d, w);
                    i = j;
                }
                ei->cls = cls;
                ei->ncls = cnt;
            }
        }
    }
    // sibling indices: per parent, count element children and per-name
    // counts with a stamp array indexed by atom
    i32 natoms = d->x->atoms.base + d->x->atoms.n;
    i32 *cnt = NEW(t, natoms + 1, i32), *stamp = NEW(t, natoms + 1, i32);
    for (i32 pnode = 0; pnode < d->nnodes; pnode++) {
        gal_node *pn = &N[pnode];
        if (pn->type != GAL_ELEMENT && pn->type != GAL_DOCUMENT) continue;
        if (!pn->first) continue;
        i32 k = 0;
        for (i32 c = pn->first; c; c = N[c].next) {
            if (N[c].type != GAL_ELEMENT) continue;
            gal_atom a = N[c].name;
            if (stamp[a] != pnode + 1) { stamp[a] = pnode + 1; cnt[a] = 0; }
            E[N[c].elem].idx = ++k;
            E[N[c].elem].tidx = ++cnt[a];
        }
        for (i32 c = pn->first; c; c = N[c].next) {
            if (N[c].type != GAL_ELEMENT) continue;
            E[N[c].elem].nsib = k;
            E[N[c].elem].ntsib = cnt[N[c].name];
        }
    }
}

// Quick rejection by the ancestor bloom filter.
static b32 gal_bloomok_(gal_complex const *c, gal_einfo const *ei)
{
    for (i32 q = 0; q < 4 && c->bloom[q]; q++) {
        u32 h = c->bloom[q];
        if (!(ei->bloom[(h >> 6) & 3] >> (h & 63) & 1)) return 0;
        if (!(ei->bloom[(h >> 14) & 3] >> ((h >> 8) & 63) & 1)) return 0;
    }
    return 1;
}
// ----------------------------------------------------------------------
// Properties: the table, specified values and their parsers
// ----------------------------------------------------------------------

// Keyword sets, as string tables.
#define GAL_KWSTR_(set, name, s) {s, (iz)sizeof(s)-1},
#define GAL_KWSETS(X) \
    X(DISPLAY) X(POSITION) X(FLOAT) X(CLEAR) X(BOXSIZING) X(OVERFLOW) X(VISIBILITY) \
    X(BORDERSTYLE) X(FONTSTYLE) X(TEXTALIGN) X(TEXTALIGNLAST) X(TEXTTRANSFORM) \
    X(WSCOLLAPSE) X(TEXTWRAP) X(WORDBREAK) X(OVERFLOWWRAP) X(HYPHENS) X(DIRECTION) \
    X(UNICODEBIDI) X(WRITINGMODE) X(VALIGN) X(LISTPOS) X(FLEXDIR) X(FLEXWRAP) X(ALIGN) \
    X(GRIDFLOW) X(TABLELAYOUT) X(BORDERCOLLAPSE) X(CAPTIONSIDE) X(EMPTYCELLS) \
    X(OBJECTFIT) X(TEXTOVERFLOW) X(POINTEREVENTS)
#define X(set) static gal_str const gal_kw_##set##_[] = { GAL_KWS_##set(GAL_KWSTR_) };
GAL_KWSETS(X)
#undef X
enum {
#define X(set) GAL_KS_##set,
    GAL_KWSETS(X)
#undef X
    GAL_KS_COUNT
};
static struct { gal_str const *s; i32 n; } const gal_kwsets_[] = {
#define X(set) {gal_kw_##set##_, (i32)countof(gal_kw_##set##_)},
    GAL_KWSETS(X)
#undef X
};

// Value types of properties: how they parse and compute.
enum {
    GAL_PT_KW,          // a keyword of set arg
    GAL_PT_DISPLAY,
    GAL_PT_LP,          // length-percentage (gal_len), flags arg
    GAL_PT_BWIDTH,      // border width: thin | medium | thick | length
    GAL_PT_COLOR,
    GAL_PT_NUM,         // non-negative number (flex-grow)
    GAL_PT_INT,         // integer (order)
    GAL_PT_ZINDEX,
    GAL_PT_OPACITY,
    GAL_PT_ASPECT,
    GAL_PT_FFAMILY, GAL_PT_FSIZE, GAL_PT_FWEIGHT, GAL_PT_FSTYLE, GAL_PT_FSTRETCH,
    GAL_PT_LHEIGHT,
    GAL_PT_VALIGN,
    GAL_PT_SPACING,     // letter-/word-spacing: normal | length
    GAL_PT_TABSIZE,
    GAL_PT_LISTTYPE,
    GAL_PT_IMAGE,       // none | url()
    GAL_PT_CONTENT,
    GAL_PT_COUNTERS,    // arg: default value (0 reset/set, 1 increment)
    GAL_PT_QUOTES,
    GAL_PT_ALIGN,       // arg: which alignment property (GAL_AL_)
    GAL_PT_TRACKS,      // arg: 1 for grid-auto-*
    GAL_PT_AREAS,
    GAL_PT_GRIDFLOW,
    GAL_PT_GRIDLINE,
    GAL_PT_BSPACING,
    GAL_PT_RADIUS,
};

// Flags of GAL_PT_LP.
enum {
    GAL_F_AUTO = 1, GAL_F_NONE = 2, GAL_F_NORMAL = 4, GAL_F_SIZEKW = 8,
    GAL_F_CONTENT = 16, GAL_F_NONNEG = 32, GAL_F_NOPCT = 64,
};
#define GAL_F_SIZE (GAL_F_AUTO | GAL_F_SIZEKW | GAL_F_NONNEG)
#define GAL_F_MAXSIZE (GAL_F_NONE | GAL_F_SIZEKW | GAL_F_NONNEG)

// Alignment properties.
enum { GAL_AL_JCONTENT, GAL_AL_ACONTENT, GAL_AL_AITEMS, GAL_AL_ASELF, GAL_AL_JITEMS, GAL_AL_JSELF };

#define GAL_OFF_(f) ((u16)offsetof(gal_cstyle, f))
#define GAL_SPAN_(a, b) GAL_OFF_(a), (u16)(offsetof(gal_cstyle, b) + sizeof(((gal_cstyle *)0)->b) - offsetof(gal_cstyle, a))

// The longhand properties: id, name, inherited, type, arg, and the span
// of gal_cstyle fields holding the computed value (for initial/inherit).
#define GAL_PROPS(X) \
    X(DISPLAY, "display", 0, DISPLAY, 0, display, display) \
    X(POSITION, "position", 0, KW, GAL_KS_POSITION, position, position) \
    X(FLOAT, "float", 0, KW, GAL_KS_FLOAT, float_, float_) \
    X(CLEAR, "clear", 0, KW, GAL_KS_CLEAR, clear, clear) \
    X(BOX_SIZING, "box-sizing", 0, KW, GAL_KS_BOXSIZING, box_sizing, box_sizing) \
    X(OVERFLOW_X, "overflow-x", 0, KW, GAL_KS_OVERFLOW, overflow_x, overflow_x) \
    X(OVERFLOW_Y, "overflow-y", 0, KW, GAL_KS_OVERFLOW, overflow_y, overflow_y) \
    X(VISIBILITY, "visibility", 1, KW, GAL_KS_VISIBILITY, visibility, visibility) \
    X(COLOR, "color", 1, COLOR, 0, color, color) \
    X(BORDER_TOP_STYLE, "border-top-style", 0, KW, GAL_KS_BORDERSTYLE, border_style[0], border_style[0]) \
    X(BORDER_RIGHT_STYLE, "border-right-style", 0, KW, GAL_KS_BORDERSTYLE, border_style[1], border_style[1]) \
    X(BORDER_BOTTOM_STYLE, "border-bottom-style", 0, KW, GAL_KS_BORDERSTYLE, border_style[2], border_style[2]) \
    X(BORDER_LEFT_STYLE, "border-left-style", 0, KW, GAL_KS_BORDERSTYLE, border_style[3], border_style[3]) \
    X(BORDER_TOP_WIDTH, "border-top-width", 0, BWIDTH, 0, border_width[0], border_width[0]) \
    X(BORDER_RIGHT_WIDTH, "border-right-width", 0, BWIDTH, 0, border_width[1], border_width[1]) \
    X(BORDER_BOTTOM_WIDTH, "border-bottom-width", 0, BWIDTH, 0, border_width[2], border_width[2]) \
    X(BORDER_LEFT_WIDTH, "border-left-width", 0, BWIDTH, 0, border_width[3], border_width[3]) \
    X(BORDER_TOP_COLOR, "border-top-color", 0, COLOR, 0, border_color[0], border_color[0]) \
    X(BORDER_RIGHT_COLOR, "border-right-color", 0, COLOR, 0, border_color[1], border_color[1]) \
    X(BORDER_BOTTOM_COLOR, "border-bottom-color", 0, COLOR, 0, border_color[2], border_color[2]) \
    X(BORDER_LEFT_COLOR, "border-left-color", 0, COLOR, 0, border_color[3], border_color[3]) \
    X(WIDTH, "width", 0, LP, GAL_F_SIZE, width, width) \
    X(HEIGHT, "height", 0, LP, GAL_F_SIZE, height, height) \
    X(MIN_WIDTH, "min-width", 0, LP, GAL_F_SIZE, min_width, min_width) \
    X(MIN_HEIGHT, "min-height", 0, LP, GAL_F_SIZE, min_height, min_height) \
    X(MAX_WIDTH, "max-width", 0, LP, GAL_F_MAXSIZE, max_width, max_width) \
    X(MAX_HEIGHT, "max-height", 0, LP, GAL_F_MAXSIZE, max_height, max_height) \
    X(MARGIN_TOP, "margin-top", 0, LP, GAL_F_AUTO, margin[0], margin[0]) \
    X(MARGIN_RIGHT, "margin-right", 0, LP, GAL_F_AUTO, margin[1], margin[1]) \
    X(MARGIN_BOTTOM, "margin-bottom", 0, LP, GAL_F_AUTO, margin[2], margin[2]) \
    X(MARGIN_LEFT, "margin-left", 0, LP, GAL_F_AUTO, margin[3], margin[3]) \
    X(PADDING_TOP, "padding-top", 0, LP, GAL_F_NONNEG, padding[0], padding[0]) \
    X(PADDING_RIGHT, "padding-right", 0, LP, GAL_F_NONNEG, padding[1], padding[1]) \
    X(PADDING_BOTTOM, "padding-bottom", 0, LP, GAL_F_NONNEG, padding[2], padding[2]) \
    X(PADDING_LEFT, "padding-left", 0, LP, GAL_F_NONNEG, padding[3], padding[3]) \
    X(TOP, "top", 0, LP, GAL_F_AUTO, inset[0], inset[0]) \
    X(RIGHT, "right", 0, LP, GAL_F_AUTO, inset[1], inset[1]) \
    X(BOTTOM, "bottom", 0, LP, GAL_F_AUTO, inset[2], inset[2]) \
    X(LEFT, "left", 0, LP, GAL_F_AUTO, inset[3], inset[3]) \
    X(ASPECT_RATIO, "aspect-ratio", 0, ASPECT, 0, aspect_ratio, aspect_auto) \
    X(Z_INDEX, "z-index", 0, ZINDEX, 0, z_index, z_auto) \
    X(OPACITY, "opacity", 0, OPACITY, 0, opacity, opacity) \
    X(BACKGROUND_COLOR, "background-color", 0, COLOR, 0, background_color, background_color) \
    X(BORDER_TOP_LEFT_RADIUS, "border-top-left-radius", 0, RADIUS, 0, border_radius[0], border_radius[0]) \
    X(BORDER_TOP_RIGHT_RADIUS, "border-top-right-radius", 0, RADIUS, 0, border_radius[1], border_radius[1]) \
    X(BORDER_BOTTOM_RIGHT_RADIUS, "border-bottom-right-radius", 0, RADIUS, 0, border_radius[2], border_radius[2]) \
    X(BORDER_BOTTOM_LEFT_RADIUS, "border-bottom-left-radius", 0, RADIUS, 0, border_radius[3], border_radius[3]) \
    X(OBJECT_FIT, "object-fit", 0, KW, GAL_KS_OBJECTFIT, object_fit, object_fit) \
    X(POINTER_EVENTS, "pointer-events", 1, KW, GAL_KS_POINTEREVENTS, pointer_events, pointer_events) \
    X(TEXT_OVERFLOW, "text-overflow", 0, KW, GAL_KS_TEXTOVERFLOW, text_overflow, text_overflow) \
    X(FONT_FAMILY, "font-family", 1, FFAMILY, 0, font_family, nfont_family) \
    X(FONT_SIZE, "font-size", 1, FSIZE, 0, font_size, font_size) \
    X(FONT_WEIGHT, "font-weight", 1, FWEIGHT, 0, font_weight, font_weight) \
    X(FONT_STYLE, "font-style", 1, FSTYLE, 0, font_style, font_style) \
    X(FONT_STRETCH, "font-stretch", 1, FSTRETCH, 0, font_stretch, font_stretch) \
    X(LINE_HEIGHT, "line-height", 1, LHEIGHT, 0, line_height, line_height_isnum) \
    X(TEXT_ALIGN, "text-align", 1, KW, GAL_KS_TEXTALIGN, text_align, text_align) \
    X(TEXT_ALIGN_LAST, "text-align-last", 1, KW, GAL_KS_TEXTALIGNLAST, text_align_last, text_align_last) \
    X(TEXT_TRANSFORM, "text-transform", 1, KW, GAL_KS_TEXTTRANSFORM, text_transform, text_transform) \
    X(WHITE_SPACE_COLLAPSE, "white-space-collapse", 1, KW, GAL_KS_WSCOLLAPSE, ws_collapse, ws_collapse) \
    X(TEXT_WRAP_MODE, "text-wrap-mode", 1, KW, GAL_KS_TEXTWRAP, text_wrap, text_wrap) \
    X(WORD_BREAK, "word-break", 1, KW, GAL_KS_WORDBREAK, word_break, word_break) \
    X(OVERFLOW_WRAP, "overflow-wrap", 1, KW, GAL_KS_OVERFLOWWRAP, overflow_wrap, overflow_wrap) \
    X(HYPHENS, "hyphens", 1, KW, GAL_KS_HYPHENS, hyphens, hyphens) \
    X(DIRECTION, "direction", 1, KW, GAL_KS_DIRECTION, direction, direction) \
    X(UNICODE_BIDI, "unicode-bidi", 0, KW, GAL_KS_UNICODEBIDI, unicode_bidi, unicode_bidi) \
    X(WRITING_MODE, "writing-mode", 1, KW, GAL_KS_WRITINGMODE, writing_mode, writing_mode) \
    X(VERTICAL_ALIGN, "vertical-align", 0, VALIGN, 0, vertical_align, vertical_align_len) \
    X(TEXT_INDENT, "text-indent", 1, LP, 0, text_indent, text_indent) \
    X(LETTER_SPACING, "letter-spacing", 1, SPACING, 0, letter_spacing, letter_spacing) \
    X(WORD_SPACING, "word-spacing", 1, SPACING, 0, word_spacing, word_spacing) \
    X(TAB_SIZE, "tab-size", 1, TABSIZE, 0, tab_size, tab_size_isnum) \
    X(LIST_STYLE_TYPE, "list-style-type", 1, LISTTYPE, 0, list_style_type, list_style_type) \
    X(LIST_STYLE_POSITION, "list-style-position", 1, KW, GAL_KS_LISTPOS, list_style_position, list_style_position) \
    X(LIST_STYLE_IMAGE, "list-style-image", 1, IMAGE, 0, list_style_image, list_style_image) \
    X(CONTENT, "content", 0, CONTENT, 0, content_kind, ncontent) \
    X(COUNTER_RESET, "counter-reset", 0, COUNTERS, 0, counter_reset, ncounter_reset) \
    X(COUNTER_INCREMENT, "counter-increment", 0, COUNTERS, 1, counter_increment, ncounter_increment) \
    X(COUNTER_SET, "counter-set", 0, COUNTERS, 0, counter_set, ncounter_set) \
    X(QUOTES, "quotes", 1, QUOTES, 0, quotes, nquotes) \
    X(FLEX_DIRECTION, "flex-direction", 0, KW, GAL_KS_FLEXDIR, flex_direction, flex_direction) \
    X(FLEX_WRAP, "flex-wrap", 0, KW, GAL_KS_FLEXWRAP, flex_wrap, flex_wrap) \
    X(JUSTIFY_CONTENT, "justify-content", 0, ALIGN, GAL_AL_JCONTENT, justify_content, justify_content) \
    X(ALIGN_CONTENT, "align-content", 0, ALIGN, GAL_AL_ACONTENT, align_content, align_content) \
    X(ALIGN_ITEMS, "align-items", 0, ALIGN, GAL_AL_AITEMS, align_items, align_items) \
    X(ALIGN_SELF, "align-self", 0, ALIGN, GAL_AL_ASELF, align_self, align_self) \
    X(JUSTIFY_ITEMS, "justify-items", 0, ALIGN, GAL_AL_JITEMS, justify_items, justify_items) \
    X(JUSTIFY_SELF, "justify-self", 0, ALIGN, GAL_AL_JSELF, justify_self, justify_self) \
    X(FLEX_GROW, "flex-grow", 0, NUM, 0, flex_grow, flex_grow) \
    X(FLEX_SHRINK, "flex-shrink", 0, NUM, 0, flex_shrink, flex_shrink) \
    X(FLEX_BASIS, "flex-basis", 0, LP, GAL_F_SIZE | GAL_F_CONTENT, flex_basis, flex_basis) \
    X(ORDER, "order", 0, INT, 0, order, order) \
    X(ROW_GAP, "row-gap", 0, LP, GAL_F_NORMAL | GAL_F_NONNEG, row_gap, row_gap) \
    X(COLUMN_GAP, "column-gap", 0, LP, GAL_F_NORMAL | GAL_F_NONNEG, column_gap, column_gap) \
    X(GRID_TEMPLATE_ROWS, "grid-template-rows", 0, TRACKS, 0, grid_template_rows, grid_template_rows) \
    X(GRID_TEMPLATE_COLUMNS, "grid-template-columns", 0, TRACKS, 0, grid_template_columns, grid_template_columns) \
    X(GRID_AUTO_ROWS, "grid-auto-rows", 0, TRACKS, 1, grid_auto_rows, grid_auto_rows) \
    X(GRID_AUTO_COLUMNS, "grid-auto-columns", 0, TRACKS, 1, grid_auto_columns, grid_auto_columns) \
    X(GRID_TEMPLATE_AREAS, "grid-template-areas", 0, AREAS, 0, grid_areas, grid_area_cols) \
    X(GRID_AUTO_FLOW, "grid-auto-flow", 0, GRIDFLOW, 0, grid_auto_flow, grid_auto_flow) \
    X(GRID_ROW_START, "grid-row-start", 0, GRIDLINE, 0, grid_row_start, grid_row_start) \
    X(GRID_ROW_END, "grid-row-end", 0, GRIDLINE, 0, grid_row_end, grid_row_end) \
    X(GRID_COLUMN_START, "grid-column-start", 0, GRIDLINE, 0, grid_column_start, grid_column_start) \
    X(GRID_COLUMN_END, "grid-column-end", 0, GRIDLINE, 0, grid_column_end, grid_column_end) \
    X(TABLE_LAYOUT, "table-layout", 0, KW, GAL_KS_TABLELAYOUT, table_layout, table_layout) \
    X(BORDER_COLLAPSE, "border-collapse", 1, KW, GAL_KS_BORDERCOLLAPSE, border_collapse, border_collapse) \
    X(CAPTION_SIDE, "caption-side", 1, KW, GAL_KS_CAPTIONSIDE, caption_side, caption_side) \
    X(EMPTY_CELLS, "empty-cells", 1, KW, GAL_KS_EMPTYCELLS, empty_cells, empty_cells) \
    X(BORDER_SPACING, "border-spacing", 1, BSPACING, 0, border_spacing, border_spacing)

enum {
#define X(id, name, inh, ty, arg, f0, f1) GAL_P_##id,
    GAL_PROPS(X)
#undef X
    GAL_P_COUNT,
    GAL_P_CUSTOM = 0xfffe,   // a custom property (--name)
};

typedef struct {
    gal_str name;
    u8  inherited, type;
    u16 arg;
    u16 off, size;
} gal_propdef;

static gal_propdef const gal_props_[] = {
#define X(id, nm, inh, ty, arg, f0, f1) {{nm, (iz)sizeof(nm)-1}, inh, GAL_PT_##ty, (u16)(arg), GAL_SPAN_(f0, f1)},
    GAL_PROPS(X)
#undef X
};

// Shorthands, and aliases (legacy and logical names, mapped to the
// physical longhand for horizontal-tb, ltr).
#define GAL_SHORTHANDS(X) \
    X(MARGIN, "margin") X(PADDING, "padding") X(INSET, "inset") X(BORDER, "border") \
    X(BORDER_TOP, "border-top") X(BORDER_RIGHT, "border-right") X(BORDER_BOTTOM, "border-bottom") \
    X(BORDER_LEFT, "border-left") X(BORDER_WIDTH, "border-width") X(BORDER_STYLE, "border-style") \
    X(BORDER_COLOR, "border-color") X(BORDER_RADIUS, "border-radius") X(OVERFLOW, "overflow") \
    X(FLEX, "flex") X(FLEX_FLOW, "flex-flow") X(GAP, "gap") X(GRID_GAP, "grid-gap") \
    X(GRID_ROW, "grid-row") X(GRID_COLUMN, "grid-column") X(GRID_AREA, "grid-area") \
    X(GRID_TEMPLATE, "grid-template") X(GRID, "grid") X(PLACE_ITEMS, "place-items") \
    X(PLACE_CONTENT, "place-content") X(PLACE_SELF, "place-self") X(FONT, "font") \
    X(LIST_STYLE, "list-style") X(WHITE_SPACE, "white-space") X(TEXT_WRAP, "text-wrap") \
    X(BACKGROUND, "background") X(MARGIN_BLOCK, "margin-block") X(MARGIN_INLINE, "margin-inline") \
    X(PADDING_BLOCK, "padding-block") X(PADDING_INLINE, "padding-inline") \
    X(INSET_BLOCK, "inset-block") X(INSET_INLINE, "inset-inline") \
    X(BORDER_BLOCK, "border-block") X(BORDER_INLINE, "border-inline") \
    X(GRID_ROW_GAP, "grid-row-gap") X(GRID_COLUMN_GAP, "grid-column-gap")
enum {
#define X(id, s) GAL_SH_##id,
    GAL_SHORTHANDS(X)
#undef X
    GAL_SH_COUNT
};
static gal_str const gal_shnames_[] = {
#define X(id, s) {s, (iz)sizeof(s)-1},
    GAL_SHORTHANDS(X)
#undef X
};

static struct { char const *alias; i32 prop; } const gal_aliases_[] = {
    {"word-wrap", GAL_P_OVERFLOW_WRAP},
    {"margin-block-start", GAL_P_MARGIN_TOP}, {"margin-block-end", GAL_P_MARGIN_BOTTOM},
    {"margin-inline-start", GAL_P_MARGIN_LEFT}, {"margin-inline-end", GAL_P_MARGIN_RIGHT},
    {"padding-block-start", GAL_P_PADDING_TOP}, {"padding-block-end", GAL_P_PADDING_BOTTOM},
    {"padding-inline-start", GAL_P_PADDING_LEFT}, {"padding-inline-end", GAL_P_PADDING_RIGHT},
    {"inset-block-start", GAL_P_TOP}, {"inset-block-end", GAL_P_BOTTOM},
    {"inset-inline-start", GAL_P_LEFT}, {"inset-inline-end", GAL_P_RIGHT},
    {"block-size", GAL_P_HEIGHT}, {"inline-size", GAL_P_WIDTH},
    {"min-block-size", GAL_P_MIN_HEIGHT}, {"min-inline-size", GAL_P_MIN_WIDTH},
    {"max-block-size", GAL_P_MAX_HEIGHT}, {"max-inline-size", GAL_P_MAX_WIDTH},
    {"border-block-start-width", GAL_P_BORDER_TOP_WIDTH}, {"border-block-end-width", GAL_P_BORDER_BOTTOM_WIDTH},
    {"border-inline-start-width", GAL_P_BORDER_LEFT_WIDTH}, {"border-inline-end-width", GAL_P_BORDER_RIGHT_WIDTH},
    {"border-block-start-style", GAL_P_BORDER_TOP_STYLE}, {"border-block-end-style", GAL_P_BORDER_BOTTOM_STYLE},
    {"border-inline-start-style", GAL_P_BORDER_LEFT_STYLE}, {"border-inline-end-style", GAL_P_BORDER_RIGHT_STYLE},
    {"border-block-start-color", GAL_P_BORDER_TOP_COLOR}, {"border-block-end-color", GAL_P_BORDER_BOTTOM_COLOR},
    {"border-inline-start-color", GAL_P_BORDER_LEFT_COLOR}, {"border-inline-end-color", GAL_P_BORDER_RIGHT_COLOR},
    {"-webkit-box-sizing", GAL_P_BOX_SIZING}, {"-webkit-flex-direction", GAL_P_FLEX_DIRECTION},
    {"-webkit-flex-wrap", GAL_P_FLEX_WRAP}, {"-webkit-flex-grow", GAL_P_FLEX_GROW},
    {"-webkit-flex-shrink", GAL_P_FLEX_SHRINK}, {"-webkit-flex-basis", GAL_P_FLEX_BASIS},
    {"-webkit-justify-content", GAL_P_JUSTIFY_CONTENT}, {"-webkit-align-items", GAL_P_ALIGN_ITEMS},
    {"-webkit-align-self", GAL_P_ALIGN_SELF}, {"-webkit-align-content", GAL_P_ALIGN_CONTENT},
    {"-webkit-order", GAL_P_ORDER}, {"grid-row-gap", GAL_P_ROW_GAP}, {"grid-column-gap", GAL_P_COLUMN_GAP},
};

// The longhand with the name, or -1. Linear in the table, ASCII
// case-insensitive; names are short and the table is small, and sheets
// are parsed once.
static i32 gal_propfind_(gal_str name)
{
    for (i32 i = 0; i < GAL_P_COUNT; i++) if (gal_strieq_(gal_props_[i].name, name)) return i;
    for (i32 i = 0; i < countof(gal_aliases_); i++) {
        iz n = 0;
        while (gal_aliases_[i].alias[n]) n++;
        gal_str a = {gal_aliases_[i].alias, n};
        if (gal_strieq_(a, name)) return gal_aliases_[i].prop;
    }
    return -1;
}
static i32 gal_shfind_(gal_str name)
{
    for (i32 i = 0; i < GAL_SH_COUNT; i++) if (gal_strieq_(gal_shnames_[i], name)) return i;
    return -1;
}

// ---- specified values ----

enum { GAL_V_KW, GAL_V_LEN, GAL_V_CALC, GAL_V_NUM, GAL_V_COLOR, GAL_V_DATA };
typedef struct {
    u8  kind;    // GAL_V_
    u8  unit;    // GAL_V_LEN: GAL_U_
    u16 kw;      // GAL_V_KW: the keyword (enum of the set, or GAL_L_ kind)
    f32 num;     // GAL_V_LEN, GAL_V_NUM
    void const *p;   // GAL_V_CALC: gal_calc; GAL_V_COLOR: gal_scolor; GAL_V_DATA: by type
} gal_sval;

// CSS-wide keywords.
enum { GAL_W_NONE, GAL_W_INITIAL, GAL_W_INHERIT, GAL_W_UNSET, GAL_W_REVERT, GAL_W_REVERT_LAYER };

// Unparsed tokens (values with var(), and custom properties).
typedef struct { gal_ctoks const *ts; i32 beg, end; gal_str name; } gal_raw;

// A declaration, as specified: one longhand (shorthands are expanded at
// parse time), or a value pending var() substitution.
typedef struct {
    u16 prop;      // GAL_P_, or GAL_P_CUSTOM
    u8  imp;
    u8  wide;      // GAL_W_
    u8  pending;   // v.p is a gal_raw; sh is the shorthand it came from (+1), or 0
    u8  pad;
    u16 sh;
    gal_sval v;
} gal_decl;

// ---- parsing helpers ----

static b32 gal_vkwset_(gal_vp *p, i32 set, i32 *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    if (!k || k->type != GAL_T_IDENT) return 0;
    gal_str const *s = gal_kwsets_[set].s;
    for (i32 i = 0; i < gal_kwsets_[set].n; i++) {
        if (gal_strieq_(s[i], k->s)) { *out = i; p->i++; return 1; }
    }
    return 0;
}

static b32 gal_isfn_(gal_ctok const *k, gal_str name) { return k && k->type == GAL_T_FUNCTION && gal_strieq_(k->s, name); }

// A length or percentage (or a keyword the flags allow).
static b32 gal_plp_(gal_vp *p, u32 flags, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (!k) return 0;
    if (k->type == GAL_T_IDENT) {
        i32 kw = -1;
        if ((flags & GAL_F_AUTO) && gal_strieq_(k->s, S("auto"))) kw = GAL_L_AUTO;
        else if ((flags & GAL_F_NONE) && gal_strieq_(k->s, S("none"))) kw = GAL_L_NONE;
        else if ((flags & GAL_F_NORMAL) && gal_strieq_(k->s, S("normal"))) kw = GAL_L_NORMAL;
        else if ((flags & GAL_F_CONTENT) && gal_strieq_(k->s, S("content"))) kw = GAL_L_CONTENT;
        else if (flags & GAL_F_SIZEKW) {
            if (gal_strieq_(k->s, S("min-content")) || gal_strieq_(k->s, S("-webkit-min-content"))) kw = GAL_L_MIN_CONTENT;
            else if (gal_strieq_(k->s, S("max-content")) || gal_strieq_(k->s, S("-webkit-max-content"))) kw = GAL_L_MAX_CONTENT;
            else if (gal_strieq_(k->s, S("fit-content")) || gal_strieq_(k->s, S("-webkit-fit-content"))) kw = GAL_L_FIT_CONTENT;
            else if (gal_strieq_(k->s, S("stretch")) || gal_strieq_(k->s, S("-webkit-fill-available"))) kw = GAL_L_STRETCH;
        }
        if (kw < 0) return 0;
        out->kind = GAL_V_KW;
        out->kw = (u16)kw;
        p->i++;
        return 1;
    }
    if (k->type == GAL_T_NUMBER) {
        if (k->num != 0) return 0;   // unitless zero only
        out->kind = GAL_V_LEN;
        out->unit = GAL_U_PX;
        p->i++;
        return 1;
    }
    if (k->type == GAL_T_PERCENTAGE) {
        if (flags & GAL_F_NOPCT) return 0;
        if ((flags & GAL_F_NONNEG) && k->num < 0) return 0;
        out->kind = GAL_V_LEN;
        out->unit = GAL_U_PCT;
        out->num = (f32)k->num;
        p->i++;
        return 1;
    }
    if (k->type == GAL_T_DIMENSION) {
        i32 u = gal_unitfind2_(p->cx, k->s);
        if (u < 0 || (u < GAL_U_COUNT && gal_units_[u].type != GAL_TY_LENGTH)) return 0;
        if ((flags & GAL_F_NONNEG) && k->num < 0) return 0;
        out->kind = GAL_V_LEN;
        out->unit = (u8)u;
        out->num = (f32)k->num;
        p->i++;
        return 1;
    }
    if (k->type == GAL_T_FUNCTION) {
        if ((flags & GAL_F_SIZEKW) && gal_strieq_(k->s, S("fit-content"))) {
            i32 close = k->match, end = p->end;
            p->i++;
            p->end = close;
            gal_sval *arg = NEW(p->t, 1, gal_sval);
            b32 ok = gal_plp_(p, GAL_F_NONNEG, arg) && gal_vdone_(p);
            p->end = end;
            if (!ok) return 0;
            p->i = close + 1;
            out->kind = GAL_V_KW;
            out->kw = GAL_L_FIT_CONTENT;
            out->p = arg;
            return 1;
        }
        if (!gal_isfuncname_math_(k->s)) return 0;
        gal_calc *c = gal_calcparse_(p, GAL_TY_LENGTH, (flags & GAL_F_NOPCT) ? -1 : GAL_TY_LENGTH);
        if (!c) return 0;
        out->kind = GAL_V_CALC;
        out->p = c;
        if (flags & GAL_F_NONNEG) out->unit = 1;   // clamp at computed time
        return 1;
    }
    return 0;
}

// A number (or calc() of one).
static b32 gal_pnum_(gal_vp *p, b32 nonneg, b32 integer, f64 *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    if (!k) return 0;
    if (k->type == GAL_T_NUMBER) {
        if (integer && !(k->flags & GAL_TF_INTEGER)) return 0;
        if (nonneg && k->num < 0) return 0;
        *out = k->num;
        p->i++;
        return 1;
    }
    if (k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)) {
        gal_calc *c = gal_calcparse_(p, GAL_TY_N, -1);
        if (!c) return 0;
        f64 v = gal_calceval_(c, 0, 0);
        if (integer) v = gal_floor_(v + 0.5);
        if (nonneg && v < 0) v = 0;
        *out = v;
        return 1;
    }
    return 0;
}

static b32 gal_pcolor_(gal_vp *p, gal_sval *out)
{
    gal_scolor *c = NEW(p->t, 1, gal_scolor);
    if (!gal_vcolor_(p, c, 0)) return 0;
    out->kind = GAL_V_COLOR;
    out->p = c;
    return 1;
}

static b32 gal_pbwidth_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(k, "thin")) { out->kind = GAL_V_LEN; out->unit = GAL_U_PX; out->num = 1; p->i++; return 1; }
    if (gal_vident_(k, "medium")) { out->kind = GAL_V_LEN; out->unit = GAL_U_PX; out->num = 3; p->i++; return 1; }
    if (gal_vident_(k, "thick")) { out->kind = GAL_V_LEN; out->unit = GAL_U_PX; out->num = 5; p->i++; return 1; }
    return gal_plp_(p, GAL_F_NONNEG | GAL_F_NOPCT, out);
}

// Copy the text of tokens [a, b) of the source (for strings kept as text).
static gal_str gal_tokstext_(gal_ctoks const *ts, i32 a, i32 b)
{
    gal_str r = {"", 0};
    if (a >= b) return r;
    r.data = ts->src.data + ts->t[a].pos;
    r.len = ts->t[b - 1].pos + ts->t[b - 1].len - ts->t[a].pos;
    return r;
}

// font-family: a comma list of strings or space-joined identifiers.
static b32 gal_pfamily_(gal_vp *p, gal_sval *out)
{
    gal_str *fam = 0;
    i32 n = 0, cap = 0;
    for (;;) {
        gal_ctok const *k = gal_vpeek_(p);
        if (!k) return 0;
        if (k->type == GAL_T_STRING) {
            *PUSH(p->t, fam, n, cap) = k->s;
            p->i++;
        } else if (k->type == GAL_T_IDENT) {
            gal_buf b = {0, 0, 0};
            i32 words = 0;
            while ((k = gal_vpeek_(p)) && k->type == GAL_T_IDENT) {
                if (words) gal_bputc_(p->t, &b, ' ');
                gal_bputs_(p->t, &b, k->s);
                words++;
                p->i++;
            }
            gal_str s = {b.data, b.len};
            if (words == 1 && (gal_strieq_(s, S("inherit")) || gal_strieq_(s, S("initial")) ||
                               gal_strieq_(s, S("unset")) || gal_strieq_(s, S("default")))) return 0;
            *PUSH(p->t, fam, n, cap) = s;
        } else return 0;
        gal_ctok const *c = gal_vpeek_(p);
        if (!c) break;
        if (c->type != GAL_T_COMMA) return 0;
        p->i++;
    }
    gal_str *list = NEW(p->t, n + 1, gal_str);
    for (i32 i = 0; i < n; i++) list[i] = fam[i];
    out->kind = GAL_V_DATA;
    out->num = (f32)n;
    out->p = list;
    return 1;
}

// font-size keywords: their factor of medium (0: larger/smaller).
static b32 gal_pfsize_(gal_vp *p, gal_sval *out)
{
    static struct { char const *k; f32 f; } const kws[] = {
        {"xx-small", 0.6f}, {"x-small", 0.75f}, {"small", 8.0f / 9}, {"medium", 1},
        {"large", 1.2f}, {"x-large", 1.5f}, {"xx-large", 2}, {"xxx-large", 3},
        {"larger", -1.2f}, {"smaller", -1 / 1.2f},
    };
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (k && k->type == GAL_T_IDENT) {
        for (i32 i = 0; i < countof(kws); i++) {
            if (gal_vident_(k, kws[i].k)) {
                out->kind = GAL_V_NUM;   // a factor: of medium (>0) or the parent (<0)
                out->num = kws[i].f;
                p->i++;
                return 1;
            }
        }
        return 0;
    }
    return gal_plp_(p, GAL_F_NONNEG, out);
}

static b32 gal_pfweight_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    out->kind = GAL_V_NUM;
    if (gal_vident_(k, "normal")) { out->num = 400; p->i++; return 1; }
    if (gal_vident_(k, "bold")) { out->num = 700; p->i++; return 1; }
    if (gal_vident_(k, "bolder")) { out->num = -1; p->i++; return 1; }
    if (gal_vident_(k, "lighter")) { out->num = -2; p->i++; return 1; }
    f64 v;
    if (!gal_pnum_(p, 0, 0, &v) || v < 1 || v > 1000) return 0;
    out->num = (f32)v;
    return 1;
}

static b32 gal_pfstretch_(gal_vp *p, gal_sval *out)
{
    static struct { char const *k; f32 v; } const kws[] = {
        {"normal", 100}, {"ultra-condensed", 50}, {"extra-condensed", 62.5f}, {"condensed", 75},
        {"semi-condensed", 87.5f}, {"semi-expanded", 112.5f}, {"expanded", 125},
        {"extra-expanded", 150}, {"ultra-expanded", 200},
    };
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    out->kind = GAL_V_NUM;
    for (i32 i = 0; i < countof(kws); i++) {
        if (gal_vident_(k, kws[i].k)) { out->num = kws[i].v; p->i++; return 1; }
    }
    if (k && k->type == GAL_T_PERCENTAGE && k->num >= 0) { out->num = (f32)k->num; p->i++; return 1; }
    return 0;
}

static b32 gal_pfstyle_(gal_vp *p, gal_sval *out)
{
    i32 kw;
    gal_zero_(out, (iz)sizeof(*out));
    if (!gal_vkwset_(p, GAL_KS_FONTSTYLE, &kw)) return 0;
    out->kind = GAL_V_KW;
    out->kw = (u16)kw;
    if (kw == GAL_FONTSTYLE_OBLIQUE) {
        gal_ctok const *k = gal_vpeek_(p);
        if (k && k->type == GAL_T_DIMENSION) {
            i32 u = gal_unitfind_(k->s);
            if (u >= 0 && gal_units_[u].type == GAL_TY_ANGLE) p->i++;   // the angle is not kept
        }
    }
    return 1;
}

static b32 gal_plheight_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(k, "normal")) { out->kind = GAL_V_KW; out->kw = GAL_L_NORMAL; p->i++; return 1; }
    if (k && k->type == GAL_T_NUMBER) {
        if (k->num < 0) return 0;
        out->kind = GAL_V_NUM;
        out->num = (f32)k->num;
        p->i++;
        return 1;
    }
    if (k && k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)) {
        i32 save = p->i;
        gal_calc *c = gal_calcparse_(p, GAL_TY_N, -1);
        if (c) {
            f64 v = gal_calceval_(c, 0, 0);
            out->kind = GAL_V_NUM;
            out->num = (f32)(v < 0 ? 0 : v);
            return 1;
        }
        p->i = save;
    }
    return gal_plp_(p, GAL_F_NONNEG, out);
}

static b32 gal_pvalign_(gal_vp *p, gal_sval *out)
{
    i32 kw;
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vkwset_(p, GAL_KS_VALIGN, &kw)) {
        if (kw == GAL_VALIGN_LENGTH) return 0;
        out->kind = GAL_V_KW;
        out->kw = (u16)kw;
        return 1;
    }
    return gal_plp_(p, 0, out);
}

static b32 gal_pspacing_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(k, "normal")) { out->kind = GAL_V_KW; out->kw = GAL_L_NORMAL; p->i++; return 1; }
    return gal_plp_(p, 0, out);
}

static b32 gal_ptabsize_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (k && k->type == GAL_T_NUMBER) {
        if (k->num < 0) return 0;
        out->kind = GAL_V_NUM;
        out->num = (f32)k->num;
        p->i++;
        return 1;
    }
    return gal_plp_(p, GAL_F_NONNEG | GAL_F_NOPCT, out);
}

// list-style-type: none, a counter style name, or a string.
static b32 gal_plisttype_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (!k) return 0;
    if (k->type == GAL_T_IDENT) {
        gal_str *s = NEW(p->t, 1, gal_str);
        *s = k->s;
        out->kind = GAL_V_DATA;
        out->p = s;
        p->i++;
        return 1;
    }
    if (k->type == GAL_T_STRING) {
        gal_str *s = NEW(p->t, 1, gal_str);
        *s = k->s;
        out->kind = GAL_V_DATA;
        out->num = 1;   // a string
        out->p = s;
        p->i++;
        return 1;
    }
    return 0;
}

static b32 gal_pimage_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(k, "none")) { out->kind = GAL_V_KW; p->i++; return 1; }
    if (k && k->type == GAL_T_URL) {
        gal_str *s = NEW(p->t, 1, gal_str);
        *s = k->s;
        out->kind = GAL_V_DATA;
        out->p = s;
        p->i++;
        return 1;
    }
    if (k && gal_isfn_(k, S("url"))) {
        i32 close = k->match, end = p->end;
        p->i++;
        p->end = close;
        gal_ctok const *a = gal_vpeek_(p);
        b32 ok = a && a->type == GAL_T_STRING;
        gal_str *s = NEW(p->t, 1, gal_str);
        if (ok) { *s = a->s; p->i++; ok = gal_vdone_(p); }
        p->end = end;
        if (!ok) return 0;
        p->i = close + 1;
        out->kind = GAL_V_DATA;
        out->p = s;
        return 1;
    }
    return 0;
}

// The argument tokens of a function at k (between its parens), as a
// sub-parser over them.
static gal_vp gal_vsub_(gal_vp *p, gal_ctok const *k)
{
    gal_vp q = *p;
    q.i = (i32)(k - p->ts->t) + 1;
    q.end = k->match < p->end ? k->match : p->end;
    return q;
}

// content: normal | none | [items]+ [/ alt]
static b32 gal_pcontent_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(k, "normal")) { out->kind = GAL_V_KW; out->kw = GAL_CONTENT_NORMAL; p->i++; return 1; }
    if (gal_vident_(k, "none")) { out->kind = GAL_V_KW; out->kw = GAL_CONTENT_NONE; p->i++; return 1; }
    gal_content *items = 0;
    i32 n = 0, cap = 0;
    while ((k = gal_vpeek_(p))) {
        if (gal_vdelim_(k, '/')) {   // alternative text: parsed and dropped
            p->i++;
            while ((k = gal_vpeek_(p)) && (k->type == GAL_T_STRING || k->type == GAL_T_FUNCTION)) p->i = gal_cnext_(p->ts, p->i, p->end);
            break;
        }
        gal_content c;
        gal_zero_(&c, (iz)sizeof(c));
        if (k->type == GAL_T_STRING) { c.kind = GAL_CONTENT_STRING; c.s = k->s; p->i++; }
        else if (k->type == GAL_T_URL) { c.kind = GAL_CONTENT_URL; c.s = k->s; p->i++; }
        else if (gal_vident_(k, "open-quote")) { c.kind = GAL_CONTENT_OPEN_QUOTE; p->i++; }
        else if (gal_vident_(k, "close-quote")) { c.kind = GAL_CONTENT_CLOSE_QUOTE; p->i++; }
        else if (gal_vident_(k, "no-open-quote")) { c.kind = GAL_CONTENT_NO_OPEN_QUOTE; p->i++; }
        else if (gal_vident_(k, "no-close-quote")) { c.kind = GAL_CONTENT_NO_CLOSE_QUOTE; p->i++; }
        else if (k->type == GAL_T_FUNCTION) {
            gal_vp q = gal_vsub_(p, k);
            gal_ctok const *a = gal_vpeek_(&q);
            if (gal_isfn_(k, S("attr"))) {
                if (!a || a->type != GAL_T_IDENT) return 0;
                c.kind = GAL_CONTENT_ATTR;
                c.s = a->s;
                q.i++;
                if (!gal_vdone_(&q)) return 0;
            } else if (gal_isfn_(k, S("counter")) || gal_isfn_(k, S("counters"))) {
                b32 many = k->s.len == 8;
                if (!a || a->type != GAL_T_IDENT) return 0;
                c.kind = many ? GAL_CONTENT_COUNTERS : GAL_CONTENT_COUNTER;
                c.s = a->s;
                q.i++;
                if (many) {
                    gal_ctok const *cm = gal_vpeek_(&q);
                    if (!cm || cm->type != GAL_T_COMMA) return 0;
                    q.i++;
                    gal_ctok const *sep = gal_vpeek_(&q);
                    if (!sep || sep->type != GAL_T_STRING) return 0;
                    c.sep = sep->s;
                    q.i++;
                }
                c.style = S("decimal");
                gal_ctok const *cm = gal_vpeek_(&q);
                if (cm) {
                    if (cm->type != GAL_T_COMMA) return 0;
                    q.i++;
                    gal_ctok const *st = gal_vpeek_(&q);
                    if (!st || st->type != GAL_T_IDENT) return 0;
                    c.style = st->s;
                    q.i++;
                }
                if (!gal_vdone_(&q)) return 0;
            } else if (gal_isfn_(k, S("url"))) {
                if (!a || a->type != GAL_T_STRING) return 0;
                c.kind = GAL_CONTENT_URL;
                c.s = a->s;
            } else return 0;
            p->i = k->match + 1;
        } else return 0;
        *PUSH(p->t, items, n, cap) = c;
    }
    if (!n) return 0;
    out->kind = GAL_V_DATA;
    out->num = (f32)n;
    out->p = items;
    return 1;
}

// counter-reset / counter-increment / counter-set.
static b32 gal_pcounters_(gal_vp *p, i32 dflt, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(k, "none")) { out->kind = GAL_V_KW; p->i++; return 1; }
    gal_counter *v = 0;
    i32 n = 0, cap = 0;
    while ((k = gal_vpeek_(p))) {
        gal_counter c;
        gal_zero_(&c, (iz)sizeof(c));
        if (k->type == GAL_T_IDENT) {
            if (gal_vident_(k, "none") || gal_vident_(k, "initial") || gal_vident_(k, "inherit") || gal_vident_(k, "unset")) return 0;
            c.name = k->s;
            p->i++;
        } else if (gal_isfn_(k, S("reversed")) && dflt == 0) {
            gal_vp q = gal_vsub_(p, k);
            gal_ctok const *a = gal_vpeek_(&q);
            if (!a || a->type != GAL_T_IDENT) return 0;
            c.name = a->s;
            c.reversed = 1;
            q.i++;
            if (!gal_vdone_(&q)) return 0;
            p->i = k->match + 1;
        } else return 0;
        c.value = dflt;
        f64 v2;
        gal_ctok const *nk = gal_vpeek_(p);
        if (nk && (nk->type == GAL_T_NUMBER || nk->type == GAL_T_FUNCTION) && gal_pnum_(p, 0, 1, &v2)) {
            c.value = gal_clampi_(v2);
        }
        *PUSH(p->t, v, n, cap) = c;
    }
    if (!n) return 0;
    out->kind = GAL_V_DATA;
    out->num = (f32)n;
    out->p = v;
    return 1;
}

static b32 gal_pquotes_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(k, "none")) { out->kind = GAL_V_KW; out->kw = 0; p->i++; return 1; }
    if (gal_vident_(k, "auto")) { out->kind = GAL_V_KW; out->kw = 1; p->i++; return 1; }
    gal_str *q = 0;
    i32 n = 0, cap = 0;
    while ((k = gal_vpeek_(p))) {
        if (k->type != GAL_T_STRING) return 0;
        *PUSH(p->t, q, n, cap) = k->s;
        p->i++;
    }
    if (!n || (n & 1)) return 0;
    out->kind = GAL_V_DATA;
    out->num = (f32)n;
    out->p = q;
    return 1;
}

// Alignment: [safe|unsafe]? keyword, baselines, legacy.
static b32 gal_palign_(gal_vp *p, i32 which, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    out->kind = GAL_V_KW;
    if (!k || k->type != GAL_T_IDENT) return 0;
    i32 flags = 0;
    if (gal_vident_(k, "safe")) { flags = GAL_ALIGN_SAFE; p->i++; }
    else if (gal_vident_(k, "unsafe")) { flags = GAL_ALIGN_UNSAFE; p->i++; }
    k = gal_vpeek_(p);
    if (!flags) {
        if (gal_vident_(k, "first") || gal_vident_(k, "last")) {
            b32 last = gal_vident_(k, "last");
            p->i++;
            if (!gal_vident_(gal_vpeek_(p), "baseline")) return 0;
            p->i++;
            if (which == GAL_AL_JCONTENT) return 0;
            out->kw = last ? GAL_ALIGN_LAST_BASELINE : GAL_ALIGN_BASELINE;
            return 1;
        }
        if (gal_vident_(k, "legacy")) {
            if (which != GAL_AL_JITEMS) return 0;
            p->i++;
            i32 v = GAL_ALIGN_LEGACY;
            gal_ctok const *d = gal_vpeek_(p);
            if (gal_vident_(d, "left")) { v = GAL_ALIGN_LEFT | GAL_ALIGN_LEGACYF; p->i++; }
            else if (gal_vident_(d, "right")) { v = GAL_ALIGN_RIGHT | GAL_ALIGN_LEGACYF; p->i++; }
            else if (gal_vident_(d, "center")) { v = GAL_ALIGN_CENTER | GAL_ALIGN_LEGACYF; p->i++; }
            out->kw = (u16)v;
            return 1;
        }
    }
    i32 kw;
    if (!gal_vkwset_(p, GAL_KS_ALIGN, &kw)) return 0;
    if (kw == GAL_ALIGN_LAST_BASELINE || kw == GAL_ALIGN_LEGACY) return 0;
    b32 content = which == GAL_AL_JCONTENT || which == GAL_AL_ACONTENT;
    b32 justify = which == GAL_AL_JCONTENT || which == GAL_AL_JITEMS || which == GAL_AL_JSELF;
    switch (kw) {
    case GAL_ALIGN_AUTO: if (which != GAL_AL_ASELF && which != GAL_AL_JSELF) return 0; break;
    case GAL_ALIGN_SPACE_BETWEEN: case GAL_ALIGN_SPACE_AROUND: case GAL_ALIGN_SPACE_EVENLY:
        if (!content) return 0;
        break;
    case GAL_ALIGN_SELF_START: case GAL_ALIGN_SELF_END: case GAL_ALIGN_ANCHOR_CENTER:
        if (content) return 0;
        break;
    case GAL_ALIGN_LEFT: case GAL_ALIGN_RIGHT:
        if (!justify) return 0;
        break;
    case GAL_ALIGN_BASELINE:
        if (which == GAL_AL_JCONTENT) return 0;
        break;
    }
    if (flags && !(kw == GAL_ALIGN_START || kw == GAL_ALIGN_END || kw == GAL_ALIGN_CENTER ||
                   kw == GAL_ALIGN_FLEX_START || kw == GAL_ALIGN_FLEX_END || kw == GAL_ALIGN_SELF_START ||
                   kw == GAL_ALIGN_SELF_END || kw == GAL_ALIGN_LEFT || kw == GAL_ALIGN_RIGHT)) return 0;
    if (which == GAL_AL_JITEMS && (kw == GAL_ALIGN_LEFT || kw == GAL_ALIGN_RIGHT || kw == GAL_ALIGN_CENTER)) {
        if (gal_vident_(gal_vpeek_(p), "legacy")) { p->i++; kw |= GAL_ALIGN_LEGACYF; }
    }
    out->kw = (u16)(kw | flags);
    return 1;
}

// ---- grid ----

// A parsed track list (specified): sizes as specified values, line
// names as source strings. Computed into gal_tracks.
typedef struct { gal_sval min, max; u8 fit; } gal_strack;
typedef struct {
    gal_strack *t; i32 n;
    gal_str *names; i32 *nameline; i32 nnames;   // name k belongs to line nameline[k]
    i32 rep, nrep, autorep;
    i32 subgrid, none;
    // repeat(n, ...) with an integer count is expanded at parse time
} gal_stracks;

static b32 gal_ptracksize_(gal_vp *p, b32 fixedonly, gal_strack *t)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(t, (iz)sizeof(*t));
    if (!k) return 0;
    if (k->type == GAL_T_DIMENSION && gal_strieq_(k->s, S("fr"))) {
        if (k->num < 0 || fixedonly) return 0;
        t->max.kind = GAL_V_KW;
        t->max.kw = GAL_L_FR;
        t->max.num = (f32)k->num;
        t->min.kind = GAL_V_KW;
        t->min.kw = GAL_L_AUTO;
        p->i++;
        return 1;
    }
    if (gal_isfn_(k, S("minmax"))) {
        gal_vp q = gal_vsub_(p, k);
        gal_strack a, b;
        if (!gal_ptracksize_(&q, 0, &a)) return 0;
        gal_ctok const *c = gal_vpeek_(&q);
        if (!c || c->type != GAL_T_COMMA) return 0;
        q.i++;
        if (!gal_ptracksize_(&q, 0, &b) || !gal_vdone_(&q)) return 0;
        if (a.max.kind == GAL_V_KW && a.max.kw == GAL_L_FR) return 0;   // min cannot be flexible
        t->min = a.max;   // a plain size parses into both min and max
        t->max = b.max;
        p->i = k->match + 1;
        return 1;
    }
    if (gal_isfn_(k, S("fit-content"))) {
        gal_vp q = gal_vsub_(p, k);
        gal_sval v;
        if (!gal_plp_(&q, GAL_F_NONNEG, &v) || !gal_vdone_(&q)) return 0;
        t->min.kind = GAL_V_KW;
        t->min.kw = GAL_L_AUTO;
        t->max = v;
        t->fit = 1;
        p->i = k->match + 1;
        return 1;
    }
    gal_sval v;
    if (!gal_plp_(p, GAL_F_NONNEG | GAL_F_AUTO | GAL_F_SIZEKW, &v)) return 0;
    if (v.kind == GAL_V_KW && (v.kw == GAL_L_FIT_CONTENT || v.kw == GAL_L_STRETCH)) return 0;
    t->min = v;
    t->max = v;
    return 1;
}

// Line names [a b] before line `line`.
static b32 gal_plinenames_(gal_vp *p, gal_stracks *T, i32 line, gal_str **names, i32 **lines, i32 *cap)
{
    gal_ctok const *k = gal_vpeek_(p);
    if (!k || k->type != GAL_T_LBRACKET) return 1;
    gal_vp q = gal_vsub_(p, k);
    gal_ctok const *n;
    while ((n = gal_vpeek_(&q))) {
        if (n->type != GAL_T_IDENT || gal_vident_(n, "span") || gal_vident_(n, "auto")) return 0;
        i32 cap2 = *cap;
        *PUSH(p->t, *names, T->nnames, *cap) = n->s;
        i32 nn = T->nnames;
        T->nnames = nn - 1;
        *PUSH(p->t, *lines, T->nnames, cap2) = line;
        T->nnames = nn;
        q.i++;
    }
    p->i = k->match + 1;
    return 1;
}

static b32 gal_ptracks_(gal_vp *p, b32 autotracks, gal_sval *out)
{
    gal_stracks *T = NEW(p->t, 1, gal_stracks);
    gal_zero_(out, (iz)sizeof(*out));
    gal_ctok const *k = gal_vpeek_(p);
    T->rep = -1;
    if (!autotracks && gal_vident_(k, "none")) { T->none = 1; p->i++; goto done; }
    if (!autotracks && gal_vident_(k, "subgrid")) {
        T->subgrid = 1;   // line names after subgrid are dropped
        p->i++;
        while (gal_vpeek_(p)) p->i = gal_cnext_(p->ts, p->i, p->end);
        goto done;
    }
    i32 cap = 0, ncap = 0;
    gal_str *names = 0;
    i32 *lines = 0;
    for (;;) {
        if (!autotracks && !gal_plinenames_(p, T, T->n, &names, &lines, &ncap)) return 0;
        k = gal_vpeek_(p);
        if (!k) break;
        if (gal_isfn_(k, S("repeat")) && !autotracks) {
            gal_vp q = gal_vsub_(p, k);
            gal_ctok const *c = gal_vpeek_(&q);
            i32 count = 0, autorep = 0;
            if (gal_vident_(c, "auto-fill")) { autorep = 1; q.i++; }
            else if (gal_vident_(c, "auto-fit")) { autorep = 2; q.i++; }
            else {
                f64 v;
                if (!gal_pnum_(&q, 1, 1, &v) || v < 1) return 0;
                count = v > GAL_MAX_TRACKS ? GAL_MAX_TRACKS : (i32)v;
            }
            c = gal_vpeek_(&q);
            if (!c || c->type != GAL_T_COMMA) return 0;
            q.i++;
            if (autorep && T->rep >= 0) return 0;   // one auto repeat only
            // parse the repeated list once, then copy it count times
            i32 first = T->n, nfirst = T->nnames;
            for (;;) {
                if (!gal_plinenames_(&q, T, T->n, &names, &lines, &ncap)) return 0;
                if (!gal_vpeek_(&q)) break;
                gal_strack tr;
                if (!gal_ptracksize_(&q, 0, &tr)) return 0;
                if (autorep && tr.max.kind == GAL_V_KW && tr.max.kw == GAL_L_FR) return 0;
                if (T->n >= GAL_MAX_TRACKS) return 0;
                *PUSH(p->t, T->t, T->n, cap) = tr;
            }
            i32 len = T->n - first, nlen = T->nnames - nfirst;
            if (len <= 0) return 0;
            if (autorep) {
                T->rep = first;
                T->nrep = len;
                T->autorep = autorep;
            } else {
                for (i32 r = 1; r < count; r++) {
                    if (T->n + len > GAL_MAX_TRACKS) return 0;
                    for (i32 q2 = 0; q2 < len; q2++) {
                        gal_strack tr = T->t[first + q2];
                        *PUSH(p->t, T->t, T->n, cap) = tr;
                    }
                    for (i32 q2 = 0; q2 < nlen; q2++) {
                        gal_str nm = names[nfirst + q2];
                        i32 ln = lines[nfirst + q2] + r * len;
                        i32 cap2 = ncap;
                        *PUSH(p->t, names, T->nnames, ncap) = nm;
                        i32 nn = T->nnames;
                        T->nnames = nn - 1;
                        *PUSH(p->t, lines, T->nnames, cap2) = ln;
                        T->nnames = nn;
                    }
                }
            }
            p->i = k->match + 1;
            continue;
        }
        gal_strack tr;
        if (!gal_ptracksize_(p, 0, &tr)) return 0;
        if (T->n >= GAL_MAX_TRACKS) return 0;
        *PUSH(p->t, T->t, T->n, cap) = tr;
    }
    if (!T->n) return 0;
    T->names = names;
    T->nameline = lines;
done:
    out->kind = GAL_V_DATA;
    out->p = T;
    return 1;
}

// grid-template-areas: strings of names, a rectangle per name.
typedef struct { gal_str *cells; i32 rows, cols; } gal_sareas;

static b32 gal_pareas_(gal_vp *p, gal_sval *out)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_zero_(out, (iz)sizeof(*out));
    if (gal_vident_(k, "none")) { out->kind = GAL_V_KW; p->i++; return 1; }
    gal_str *cells = 0;
    i32 n = 0, cap = 0, rows = 0, cols = -1;
    while ((k = gal_vpeek_(p))) {
        if (k->type != GAL_T_STRING) return 0;
        gal_str s = k->s;
        i32 c = 0;
        for (iz i = 0; i < s.len;) {
            u8 ch = (u8)s.data[i];
            if (gal_isspace_(ch)) { i++; continue; }
            iz j = i;
            if (ch == '.') { while (j < s.len && s.data[j] == '.') j++; }
            else {
                while (j < s.len && !gal_isspace_((u8)s.data[j]) && s.data[j] != '.') j++;
            }
            gal_str cell = {s.data + i, j - i};
            if (ch == '.') cell.len = 0;
            if (n >= GAL_MAX_TRACKS * 8) return 0;
            *PUSH(p->t, cells, n, cap) = cell;
            c++;
            i = j;
        }
        if (!c) return 0;
        if (cols >= 0 && c != cols) return 0;
        cols = c;
        rows++;
        if (rows > GAL_MAX_TRACKS) return 0;
        p->i++;
    }
    if (!rows) return 0;
    // every name must form a filled rectangle
    for (i32 a = 0; a < n; a++) {
        if (!cells[a].len) continue;
        b32 seen = 0;
        for (i32 b = 0; b < a && !seen; b++) seen = gal_streq_(cells[a], cells[b]);
        if (seen) continue;
        i32 r0 = rows, c0 = cols, r1 = -1, c1 = -1, cnt = 0;
        for (i32 b = a; b < n; b++) {
            if (!gal_streq_(cells[a], cells[b])) continue;
            i32 r = b / cols, c = b % cols;
            if (r < r0) r0 = r;
            if (c < c0) c0 = c;
            if (r > r1) r1 = r;
            if (c > c1) c1 = c;
            cnt++;
        }
        if (cnt != (r1 - r0 + 1) * (c1 - c0 + 1)) return 0;
        for (i32 r = r0; r <= r1; r++) for (i32 c = c0; c <= c1; c++) {
            if (!gal_streq_(cells[r * cols + c], cells[a])) return 0;
        }
    }
    gal_sareas *A = NEW(p->t, 1, gal_sareas);
    A->cells = cells;
    A->rows = rows;
    A->cols = cols;
    out->kind = GAL_V_DATA;
    out->p = A;
    return 1;
}

static b32 gal_pgridflow_(gal_vp *p, gal_sval *out)
{
    gal_zero_(out, (iz)sizeof(*out));
    i32 dir = -1, dense = 0;
    gal_ctok const *k;
    while ((k = gal_vpeek_(p))) {
        if (gal_vident_(k, "row") && dir < 0) dir = 0;
        else if (gal_vident_(k, "column") && dir < 0) dir = 1;
        else if (gal_vident_(k, "dense") && !dense) dense = 1;
        else break;
        p->i++;
    }
    if (dir < 0 && !dense) return 0;
    if (dir < 0) dir = 0;
    out->kind = GAL_V_KW;
    out->kw = (u16)(dir == 0 ? (dense ? GAL_GRIDFLOW_ROW_DENSE : GAL_GRIDFLOW_ROW)
                             : (dense ? GAL_GRIDFLOW_COLUMN_DENSE : GAL_GRIDFLOW_COLUMN));
    return 1;
}

// A grid line: auto | <ident> | [<integer> && <ident>?] | [span && [<integer> || <ident>]]
// Specified as a gal_sgridline; the name becomes an atom when computed.
typedef struct { i32 kind, n; gal_str name; } gal_sgridline;

static b32 gal_pgridline_(gal_vp *p, gal_sval *out)
{
    gal_sgridline *g = NEW(p->t, 1, gal_sgridline);
    gal_zero_(out, (iz)sizeof(*out));
    out->kind = GAL_V_DATA;
    out->p = g;
    gal_ctok const *k = gal_vpeek_(p);
    if (gal_vident_(k, "auto")) { p->i++; return 1; }
    b32 span = 0, haveint = 0;
    i32 n = 0;
    gal_str name = {0, 0};
    while ((k = gal_vpeek_(p))) {
        if (gal_vident_(k, "span")) { if (span) return 0; span = 1; p->i++; continue; }
        if (k->type == GAL_T_IDENT) {
            if (name.data || gal_vident_(k, "auto")) return 0;
            name = k->s;
            p->i++;
            continue;
        }
        f64 v;
        if ((k->type == GAL_T_NUMBER || k->type == GAL_T_FUNCTION) && !haveint && gal_pnum_(p, 0, 1, &v)) {
            if (v == 0) return 0;
            haveint = 1;
            n = v > 10000 ? 10000 : v < -10000 ? -10000 : (i32)v;
            continue;
        }
        return 0;
    }
    if (!haveint && !name.data) return 0;
    if (span && n < 0) return 0;
    g->kind = span ? GAL_GRIDLINE_SPAN : GAL_GRIDLINE_LINE;
    g->n = haveint ? n : (span ? 1 : 0);
    if (name.data) g->name = name;
    return 1;
}

static b32 gal_pbspacing_(gal_vp *p, gal_sval *out)
{
    gal_sval *v = NEW(p->t, 2, gal_sval);
    gal_zero_(out, (iz)sizeof(*out));
    if (!gal_plp_(p, GAL_F_NONNEG | GAL_F_NOPCT, &v[0])) return 0;
    if (!gal_vdone_(p)) { if (!gal_plp_(p, GAL_F_NONNEG | GAL_F_NOPCT, &v[1])) return 0; }
    else v[1] = v[0];
    out->kind = GAL_V_DATA;
    out->p = v;
    return 1;
}

static b32 gal_paspect_(gal_vp *p, gal_sval *out)
{
    gal_zero_(out, (iz)sizeof(*out));
    b32 isauto = 0, ratio = 0;
    f64 a = 0, b = 1;
    gal_ctok const *k;
    while ((k = gal_vpeek_(p))) {
        if (gal_vident_(k, "auto") && !isauto) { isauto = 1; p->i++; continue; }
        if (!ratio && (k->type == GAL_T_NUMBER || k->type == GAL_T_FUNCTION)) {
            if (!gal_pnum_(p, 1, 0, &a)) return 0;
            if (gal_vdelim_(gal_vpeek_(p), '/')) {
                p->i++;
                if (!gal_pnum_(p, 1, 0, &b)) return 0;
            }
            ratio = 1;
            continue;
        }
        return 0;
    }
    if (!isauto && !ratio) return 0;
    out->kind = GAL_V_NUM;
    out->num = ratio && b > 0 && a > 0 ? (f32)(a / b) : 0;
    out->kw = (u16)isauto;
    return 1;
}

static b32 gal_pradius_(gal_vp *p, gal_sval *out)
{
    if (!gal_plp_(p, GAL_F_NONNEG, out)) return 0;
    gal_sval v2;
    if (!gal_vdone_(p) && !gal_plp_(p, GAL_F_NONNEG, &v2)) return 0;
    return 1;
}

// display: one keyword, or the multi-keyword forms.
static b32 gal_pdisplay_(gal_vp *p, gal_ctx *cx, gal_sval *out)
{
    gal_zero_(out, (iz)sizeof(*out));
    out->kind = GAL_V_KW;
    gal_ctok const *k = gal_vpeek_(p);
    if (!k || k->type != GAL_T_IDENT) return 0;
    // custom display types from extensions
    i32 x = gal_ext_displayfind_(cx, k->s);
    if (x >= 0) { out->kw = (u16)(GAL_DISPLAY_CUSTOM + x); p->i++; return 1; }
    i32 outer = -1, inner = -1, list = 0;   // outer: 0 block, 1 inline; inner: 0 flow ...
    gal_str w[3];
    i32 nw = 0;
    while ((k = gal_vpeek_(p)) && k->type == GAL_T_IDENT && nw < 3) { w[nw++] = k->s; p->i++; }
    if (gal_vpeek_(p)) return 0;
    if (nw == 1) {
        static struct { char const *s; i32 v; } const one[] = {
            {"none", GAL_DISPLAY_NONE}, {"block", GAL_DISPLAY_BLOCK}, {"inline", GAL_DISPLAY_INLINE},
            {"inline-block", GAL_DISPLAY_INLINE_BLOCK}, {"flow-root", GAL_DISPLAY_FLOW_ROOT},
            {"list-item", GAL_DISPLAY_LIST_ITEM}, {"flex", GAL_DISPLAY_FLEX}, {"inline-flex", GAL_DISPLAY_INLINE_FLEX},
            {"grid", GAL_DISPLAY_GRID}, {"inline-grid", GAL_DISPLAY_INLINE_GRID}, {"table", GAL_DISPLAY_TABLE},
            {"inline-table", GAL_DISPLAY_INLINE_TABLE}, {"table-row-group", GAL_DISPLAY_TABLE_ROW_GROUP},
            {"table-header-group", GAL_DISPLAY_TABLE_HEADER_GROUP}, {"table-footer-group", GAL_DISPLAY_TABLE_FOOTER_GROUP},
            {"table-row", GAL_DISPLAY_TABLE_ROW}, {"table-cell", GAL_DISPLAY_TABLE_CELL},
            {"table-column-group", GAL_DISPLAY_TABLE_COLUMN_GROUP}, {"table-column", GAL_DISPLAY_TABLE_COLUMN},
            {"table-caption", GAL_DISPLAY_TABLE_CAPTION}, {"contents", GAL_DISPLAY_CONTENTS},
            {"ruby", GAL_DISPLAY_RUBY}, {"ruby-text", GAL_DISPLAY_RUBY_TEXT},
            {"run-in", GAL_DISPLAY_BLOCK}, {"flow", GAL_DISPLAY_BLOCK},
            {"-webkit-box", GAL_DISPLAY_FLEX}, {"-webkit-flex", GAL_DISPLAY_FLEX},
            {"-webkit-inline-box", GAL_DISPLAY_INLINE_FLEX}, {"-webkit-inline-flex", GAL_DISPLAY_INLINE_FLEX},
            {"ruby-base", GAL_DISPLAY_INLINE}, {"ruby-base-container", GAL_DISPLAY_INLINE},
            {"ruby-text-container", GAL_DISPLAY_RUBY_TEXT},
        };
        for (i32 i = 0; i < countof(one); i++) {
            iz n = 0;
            while (one[i].s[n]) n++;
            gal_str z = {one[i].s, n};
            if (gal_strieq_(w[0], z)) { out->kw = (u16)one[i].v; return 1; }
        }
        return 0;
    }
    for (i32 i = 0; i < nw; i++) {
        if (gal_strieq_(w[i], S("block")) && outer < 0) outer = 0;
        else if (gal_strieq_(w[i], S("inline")) && outer < 0) outer = 1;
        else if (gal_strieq_(w[i], S("run-in")) && outer < 0) outer = 0;
        else if (gal_strieq_(w[i], S("list-item")) && !list) list = 1;
        else if (gal_strieq_(w[i], S("flow")) && inner < 0) inner = 0;
        else if (gal_strieq_(w[i], S("flow-root")) && inner < 0) inner = 1;
        else if (gal_strieq_(w[i], S("flex")) && inner < 0) inner = 2;
        else if (gal_strieq_(w[i], S("grid")) && inner < 0) inner = 3;
        else if (gal_strieq_(w[i], S("table")) && inner < 0) inner = 4;
        else if (gal_strieq_(w[i], S("ruby")) && inner < 0) inner = 5;
        else return 0;
    }
    if (outer < 0) outer = 0;
    if (inner < 0) inner = 0;
    if (list) {
        if (inner > 1) return 0;
        out->kw = outer ? GAL_DISPLAY_INLINE_LIST_ITEM : GAL_DISPLAY_LIST_ITEM;
        return 1;
    }
    static i32 const map[2][6] = {
        {GAL_DISPLAY_BLOCK, GAL_DISPLAY_FLOW_ROOT, GAL_DISPLAY_FLEX, GAL_DISPLAY_GRID, GAL_DISPLAY_TABLE, GAL_DISPLAY_RUBY},
        {GAL_DISPLAY_INLINE, GAL_DISPLAY_INLINE_BLOCK, GAL_DISPLAY_INLINE_FLEX, GAL_DISPLAY_INLINE_GRID, GAL_DISPLAY_INLINE_TABLE, GAL_DISPLAY_RUBY},
    };
    out->kw = (u16)map[outer][inner];
    return 1;
}

// Parse a longhand's value from the parser's tokens; 1 if it is valid
// and uses all of them.
static b32 gal_pvalue_(gal_vp *p, i32 prop, gal_sval *out)
{
    gal_propdef const *d = &gal_props_[prop];
    b32 ok = 0;
    gal_zero_(out, (iz)sizeof(*out));
    switch (d->type) {
    case GAL_PT_KW: {
        i32 kw;
        ok = gal_vkwset_(p, d->arg, &kw);
        if (ok && d->arg == GAL_KS_VALIGN && kw == GAL_VALIGN_LENGTH) ok = 0;
        // keywords valid only in some uses
        if (ok && prop == GAL_P_OVERFLOW_WRAP && kw > GAL_OVERFLOWWRAP_ANYWHERE) ok = 0;
        out->kind = GAL_V_KW;
        out->kw = (u16)(ok ? kw : 0);
        break;
    }
    case GAL_PT_DISPLAY: ok = gal_pdisplay_(p, p->cx, out); break;
    case GAL_PT_LP: ok = gal_plp_(p, d->arg, out); break;
    case GAL_PT_BWIDTH: ok = gal_pbwidth_(p, out); break;
    case GAL_PT_COLOR: ok = gal_pcolor_(p, out); break;
    case GAL_PT_NUM: {
        f64 v;
        ok = gal_pnum_(p, 1, 0, &v);
        out->kind = GAL_V_NUM;
        out->num = (f32)v;
        break;
    }
    case GAL_PT_INT: {
        f64 v;
        ok = gal_pnum_(p, 0, 1, &v);
        out->kind = GAL_V_NUM;
        out->num = (f32)v;
        break;
    }
    case GAL_PT_ZINDEX: {
        gal_ctok const *k = gal_vpeek_(p);
        if (gal_vident_(k, "auto")) { out->kind = GAL_V_KW; out->kw = GAL_L_AUTO; p->i++; ok = 1; }
        else {
            f64 v;
            ok = gal_pnum_(p, 0, 1, &v);
            out->kind = GAL_V_NUM;
            out->num = (f32)v;
        }
        break;
    }
    case GAL_PT_OPACITY: {
        gal_ctok const *k = gal_vpeek_(p);
        f64 v = 0;
        if (k && k->type == GAL_T_PERCENTAGE) { v = k->num / 100; p->i++; ok = 1; }
        else if (k && k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)) {
            gal_calc *c = gal_calcparse_(p, GAL_TY_N, GAL_TY_N);
            ok = c != 0;
            if (ok) v = gal_calceval_(c, 0, 0);
        } else ok = gal_pnum_(p, 0, 0, &v);
        out->kind = GAL_V_NUM;
        out->num = (f32)v;
        break;
    }
    case GAL_PT_ASPECT: ok = gal_paspect_(p, out); break;
    case GAL_PT_FFAMILY: ok = gal_pfamily_(p, out); break;
    case GAL_PT_FSIZE: ok = gal_pfsize_(p, out); break;
    case GAL_PT_FWEIGHT: ok = gal_pfweight_(p, out); break;
    case GAL_PT_FSTYLE: ok = gal_pfstyle_(p, out); break;
    case GAL_PT_FSTRETCH: ok = gal_pfstretch_(p, out); break;
    case GAL_PT_LHEIGHT: ok = gal_plheight_(p, out); break;
    case GAL_PT_VALIGN: ok = gal_pvalign_(p, out); break;
    case GAL_PT_SPACING: ok = gal_pspacing_(p, out); break;
    case GAL_PT_TABSIZE: ok = gal_ptabsize_(p, out); break;
    case GAL_PT_LISTTYPE: ok = gal_plisttype_(p, out); break;
    case GAL_PT_IMAGE: ok = gal_pimage_(p, out); break;
    case GAL_PT_CONTENT: ok = gal_pcontent_(p, out); break;
    case GAL_PT_COUNTERS: ok = gal_pcounters_(p, d->arg, out); break;
    case GAL_PT_QUOTES: ok = gal_pquotes_(p, out); break;
    case GAL_PT_ALIGN: ok = gal_palign_(p, d->arg, out); break;
    case GAL_PT_TRACKS: ok = gal_ptracks_(p, d->arg, out); break;
    case GAL_PT_AREAS: ok = gal_pareas_(p, out); break;
    case GAL_PT_GRIDFLOW: ok = gal_pgridflow_(p, out); break;
    case GAL_PT_GRIDLINE: ok = gal_pgridline_(p, out); break;
    case GAL_PT_BSPACING: ok = gal_pbspacing_(p, out); break;
    case GAL_PT_RADIUS: ok = gal_pradius_(p, out); break;
    }
    return ok && gal_vdone_(p);
}

// ---- shorthands ----

// The longhands a shorthand sets, in order; returns the count.
static i32 gal_shlong_(i32 sh, i32 *out)
{
    static i16 const trbl[][4] = {
        {GAL_P_MARGIN_TOP, GAL_P_MARGIN_RIGHT, GAL_P_MARGIN_BOTTOM, GAL_P_MARGIN_LEFT},
        {GAL_P_PADDING_TOP, GAL_P_PADDING_RIGHT, GAL_P_PADDING_BOTTOM, GAL_P_PADDING_LEFT},
        {GAL_P_TOP, GAL_P_RIGHT, GAL_P_BOTTOM, GAL_P_LEFT},
        {GAL_P_BORDER_TOP_WIDTH, GAL_P_BORDER_RIGHT_WIDTH, GAL_P_BORDER_BOTTOM_WIDTH, GAL_P_BORDER_LEFT_WIDTH},
        {GAL_P_BORDER_TOP_STYLE, GAL_P_BORDER_RIGHT_STYLE, GAL_P_BORDER_BOTTOM_STYLE, GAL_P_BORDER_LEFT_STYLE},
        {GAL_P_BORDER_TOP_COLOR, GAL_P_BORDER_RIGHT_COLOR, GAL_P_BORDER_BOTTOM_COLOR, GAL_P_BORDER_LEFT_COLOR},
        {GAL_P_BORDER_TOP_LEFT_RADIUS, GAL_P_BORDER_TOP_RIGHT_RADIUS, GAL_P_BORDER_BOTTOM_RIGHT_RADIUS, GAL_P_BORDER_BOTTOM_LEFT_RADIUS},
    };
    i32 n = 0;
#define L4_(k) for (i32 q = 0; q < 4; q++) out[n++] = trbl[k][q]
#define SIDE_(s) out[n++] = trbl[3][s]; out[n++] = trbl[4][s]; out[n++] = trbl[5][s]
    switch (sh) {
    case GAL_SH_MARGIN: L4_(0); break;
    case GAL_SH_PADDING: L4_(1); break;
    case GAL_SH_INSET: L4_(2); break;
    case GAL_SH_BORDER_WIDTH: L4_(3); break;
    case GAL_SH_BORDER_STYLE: L4_(4); break;
    case GAL_SH_BORDER_COLOR: L4_(5); break;
    case GAL_SH_BORDER_RADIUS: L4_(6); break;
    case GAL_SH_BORDER: for (i32 s = 0; s < 4; s++) { SIDE_(s); } break;
    case GAL_SH_BORDER_TOP: SIDE_(0); break;
    case GAL_SH_BORDER_RIGHT: SIDE_(1); break;
    case GAL_SH_BORDER_BOTTOM: SIDE_(2); break;
    case GAL_SH_BORDER_LEFT: SIDE_(3); break;
    case GAL_SH_BORDER_BLOCK: SIDE_(0); SIDE_(2); break;
    case GAL_SH_BORDER_INLINE: SIDE_(3); SIDE_(1); break;
    case GAL_SH_MARGIN_BLOCK: out[n++] = GAL_P_MARGIN_TOP; out[n++] = GAL_P_MARGIN_BOTTOM; break;
    case GAL_SH_MARGIN_INLINE: out[n++] = GAL_P_MARGIN_LEFT; out[n++] = GAL_P_MARGIN_RIGHT; break;
    case GAL_SH_PADDING_BLOCK: out[n++] = GAL_P_PADDING_TOP; out[n++] = GAL_P_PADDING_BOTTOM; break;
    case GAL_SH_PADDING_INLINE: out[n++] = GAL_P_PADDING_LEFT; out[n++] = GAL_P_PADDING_RIGHT; break;
    case GAL_SH_INSET_BLOCK: out[n++] = GAL_P_TOP; out[n++] = GAL_P_BOTTOM; break;
    case GAL_SH_INSET_INLINE: out[n++] = GAL_P_LEFT; out[n++] = GAL_P_RIGHT; break;
    case GAL_SH_OVERFLOW: out[n++] = GAL_P_OVERFLOW_X; out[n++] = GAL_P_OVERFLOW_Y; break;
    case GAL_SH_FLEX: out[n++] = GAL_P_FLEX_GROW; out[n++] = GAL_P_FLEX_SHRINK; out[n++] = GAL_P_FLEX_BASIS; break;
    case GAL_SH_FLEX_FLOW: out[n++] = GAL_P_FLEX_DIRECTION; out[n++] = GAL_P_FLEX_WRAP; break;
    case GAL_SH_GAP: case GAL_SH_GRID_GAP: out[n++] = GAL_P_ROW_GAP; out[n++] = GAL_P_COLUMN_GAP; break;
    case GAL_SH_GRID_ROW_GAP: out[n++] = GAL_P_ROW_GAP; break;
    case GAL_SH_GRID_COLUMN_GAP: out[n++] = GAL_P_COLUMN_GAP; break;
    case GAL_SH_GRID_ROW: out[n++] = GAL_P_GRID_ROW_START; out[n++] = GAL_P_GRID_ROW_END; break;
    case GAL_SH_GRID_COLUMN: out[n++] = GAL_P_GRID_COLUMN_START; out[n++] = GAL_P_GRID_COLUMN_END; break;
    case GAL_SH_GRID_AREA: out[n++] = GAL_P_GRID_ROW_START; out[n++] = GAL_P_GRID_COLUMN_START;
                           out[n++] = GAL_P_GRID_ROW_END; out[n++] = GAL_P_GRID_COLUMN_END; break;
    case GAL_SH_GRID_TEMPLATE: out[n++] = GAL_P_GRID_TEMPLATE_ROWS; out[n++] = GAL_P_GRID_TEMPLATE_COLUMNS;
                               out[n++] = GAL_P_GRID_TEMPLATE_AREAS; break;
    case GAL_SH_GRID: out[n++] = GAL_P_GRID_TEMPLATE_ROWS; out[n++] = GAL_P_GRID_TEMPLATE_COLUMNS;
                      out[n++] = GAL_P_GRID_TEMPLATE_AREAS; out[n++] = GAL_P_GRID_AUTO_ROWS;
                      out[n++] = GAL_P_GRID_AUTO_COLUMNS; out[n++] = GAL_P_GRID_AUTO_FLOW; break;
    case GAL_SH_PLACE_ITEMS: out[n++] = GAL_P_ALIGN_ITEMS; out[n++] = GAL_P_JUSTIFY_ITEMS; break;
    case GAL_SH_PLACE_CONTENT: out[n++] = GAL_P_ALIGN_CONTENT; out[n++] = GAL_P_JUSTIFY_CONTENT; break;
    case GAL_SH_PLACE_SELF: out[n++] = GAL_P_ALIGN_SELF; out[n++] = GAL_P_JUSTIFY_SELF; break;
    case GAL_SH_FONT: out[n++] = GAL_P_FONT_STYLE; out[n++] = GAL_P_FONT_WEIGHT; out[n++] = GAL_P_FONT_STRETCH;
                      out[n++] = GAL_P_FONT_SIZE; out[n++] = GAL_P_LINE_HEIGHT; out[n++] = GAL_P_FONT_FAMILY; break;
    case GAL_SH_LIST_STYLE: out[n++] = GAL_P_LIST_STYLE_TYPE; out[n++] = GAL_P_LIST_STYLE_POSITION;
                            out[n++] = GAL_P_LIST_STYLE_IMAGE; break;
    case GAL_SH_WHITE_SPACE: out[n++] = GAL_P_WHITE_SPACE_COLLAPSE; out[n++] = GAL_P_TEXT_WRAP_MODE; break;
    case GAL_SH_TEXT_WRAP: out[n++] = GAL_P_TEXT_WRAP_MODE; break;
    case GAL_SH_BACKGROUND: out[n++] = GAL_P_BACKGROUND_COLOR; break;
    }
#undef L4_
#undef SIDE_
    return n;
}

typedef struct { gal_decl *v; i32 n, cap; } gal_declv;

static void gal_dpush_(gal_t *t, gal_declv *o, i32 prop, b32 imp, gal_sval v)
{
    gal_decl *d = PUSH(t, o->v, o->n, o->cap);
    d->prop = (u16)prop;
    d->imp = (u8)imp;
    d->v = v;
}

static b32 gal_pvalue_part_(gal_vp *p, i32 prop, gal_sval *out);

// 1 to 4 values in top, right, bottom, left order.
static b32 gal_p4_(gal_vp *p, i32 sh, b32 imp, gal_declv *o)
{
    i32 lh[4];
    gal_shlong_(sh, lh);
    gal_sval v[4];
    i32 n = 0;
    while (!gal_vdone_(p)) {
        if (n == 4 || !gal_pvalue_part_(p, lh[n], &v[n])) return 0;
        n++;
    }
    if (!n) return 0;
    if (n == 1) v[1] = v[0];
    if (n <= 2) v[2] = v[0];
    if (n <= 3) v[3] = v[1];
    for (i32 q = 0; q < 4; q++) gal_dpush_(p->t, o, lh[q], imp, v[q]);
    return 1;
}

// One component of a longhand's value, not necessarily the whole input.
static b32 gal_pvalue_part_(gal_vp *p, i32 prop, gal_sval *out)
{
    // parse with the input cut at the end of one component value run:
    // the value parsers stop at what they do not understand, so try the
    // parser and accept wherever it stops
    i32 end = p->end, save = p->i;
    gal_propdef const *d = &gal_props_[prop];
    b32 ok = 0;
    gal_zero_(out, (iz)sizeof(*out));
    switch (d->type) {
    case GAL_PT_KW: {
        i32 kw;
        ok = gal_vkwset_(p, d->arg, &kw);
        out->kind = GAL_V_KW;
        out->kw = (u16)(ok ? kw : 0);
        break;
    }
    case GAL_PT_LP: ok = gal_plp_(p, d->arg, out); break;
    case GAL_PT_BWIDTH: ok = gal_pbwidth_(p, out); break;
    case GAL_PT_COLOR: ok = gal_pcolor_(p, out); break;
    case GAL_PT_RADIUS: ok = gal_plp_(p, GAL_F_NONNEG, out); break;
    case GAL_PT_ALIGN: ok = gal_palign_(p, d->arg, out); break;
    default: {
        // whole-input parsers: give them one component value
        if (gal_vdone_(p)) break;
        p->end = gal_cnext_(p->ts, p->i, end);
        ok = gal_pvalue_(p, prop, out);
        p->end = end;
        break;
    }
    }
    if (!ok) p->i = save;
    return ok;
}

// [a || b || c] in any order: each parser tried in turn on each component.
static b32 gal_pany_(gal_vp *p, i32 const *props, i32 n, gal_sval *v, b32 *got)
{
    for (i32 q = 0; q < n; q++) got[q] = 0;
    while (!gal_vdone_(p)) {
        b32 any = 0;
        for (i32 q = 0; q < n && !any; q++) {
            if (got[q]) continue;
            if (gal_pvalue_part_(p, props[q], &v[q])) { got[q] = 1; any = 1; }
        }
        if (!any) return 0;
    }
    for (i32 q = 0; q < n; q++) if (got[q]) return 1;
    return 0;
}

// The initial specified value of a longhand (for omitted shorthand parts).
static gal_sval gal_pinitial_(i32 prop)
{
    gal_sval v;
    gal_zero_(&v, (iz)sizeof(v));
    v.kind = GAL_V_KW;
    v.kw = 0xffff;   // "initial": the computing code copies the initial value
    (void)prop;
    return v;
}
static b32 gal_isinitial_(gal_sval const *v) { return v->kind == GAL_V_KW && v->kw == 0xffff; }

// A grid line component of a slash-separated shorthand: [beg, end).
static b32 gal_pline_range_(gal_vp *p, i32 beg, i32 end, gal_sval *out)
{
    gal_vp q = *p;
    q.i = beg;
    q.end = end;
    return gal_pvalue_(&q, GAL_P_GRID_ROW_START, out);
}

// Split [p->i, p->end) at top-level / delims; returns the count of parts
// and their bounds in b[0..n] (part k is [b[k], b[k+1]-1)).
static i32 gal_slashes_(gal_vp *p, i32 *b, i32 max)
{
    i32 n = 0;
    b[0] = p->i;
    for (i32 i = p->i; i < p->end; i = gal_cnext_(p->ts, i, p->end)) {
        if (gal_vdelim_(&p->ts->t[i], '/')) {
            if (n + 1 >= max) return -1;
            b[++n] = i + 1;
        }
    }
    b[n + 1] = p->end + 1;
    return n + 1;
}

// A grid line from a part; an omitted end copies a custom ident start.
static b32 gal_pgridpair_(gal_vp *p, i32 *lh, i32 nl, b32 imp, gal_declv *o)
{
    i32 b[6];
    i32 n = gal_slashes_(p, b, 5);
    if (n < 1 || n > nl) return 0;
    gal_sval v[4];
    for (i32 k = 0; k < n; k++) {
        if (!gal_pline_range_(p, b[k], b[k+1] - 1, &v[k])) return 0;
    }
    for (i32 k = n; k < nl; k++) {
        // omitted: copy the matching start when it is a lone ident, else auto
        i32 from = k >= 2 ? k - 2 : 0;
        if (nl == 2) from = 0;
        gal_sgridline const *g = (gal_sgridline const *)v[from].p;
        gal_sgridline *c = NEW(p->t, 1, gal_sgridline);
        if (g && g->name.data && g->kind == GAL_GRIDLINE_LINE && g->n == 0) *c = *g;
        v[k].kind = GAL_V_DATA;
        v[k].p = c;
    }
    for (i32 k = 0; k < nl; k++) gal_dpush_(p->t, o, lh[k], imp, v[k]);
    p->i = p->end;
    return 1;
}

// grid-template: none | rows / columns | [names? string size? names?]+ [/ columns]?
static b32 gal_pgridtemplate_(gal_vp *p, b32 imp, gal_declv *o)
{
    gal_ctok const *k = gal_vpeek_(p);
    gal_sval none;
    gal_zero_(&none, (iz)sizeof(none));
    if (gal_vident_(k, "none")) {
        p->i++;
        if (!gal_vdone_(p)) return 0;
        gal_stracks *T = NEW(p->t, 1, gal_stracks);
        T->none = 1;
        T->rep = -1;
        gal_sval v = {GAL_V_DATA, 0, 0, 0, T};
        gal_dpush_(p->t, o, GAL_P_GRID_TEMPLATE_ROWS, imp, v);
        gal_dpush_(p->t, o, GAL_P_GRID_TEMPLATE_COLUMNS, imp, v);
        none.kind = GAL_V_KW;
        gal_dpush_(p->t, o, GAL_P_GRID_TEMPLATE_AREAS, imp, none);
        return 1;
    }
    // is there a string? then the areas form
    b32 strings = 0;
    i32 slash = -1;
    for (i32 i = p->i; i < p->end; i = gal_cnext_(p->ts, i, p->end)) {
        if (p->ts->t[i].type == GAL_T_STRING && slash < 0) strings = 1;
        if (gal_vdelim_(&p->ts->t[i], '/') && slash < 0) slash = i;
    }
    gal_sval rows, cols, areas;
    if (!strings) {
        if (slash < 0) return 0;
        gal_vp q = *p;
        q.end = slash;
        if (!gal_pvalue_(&q, GAL_P_GRID_TEMPLATE_ROWS, &rows)) return 0;
        q = *p;
        q.i = slash + 1;
        if (!gal_pvalue_(&q, GAL_P_GRID_TEMPLATE_COLUMNS, &cols)) return 0;
        areas.kind = GAL_V_KW;
        areas.p = 0;
    } else {
        // rows from the strings: each string is a row, followed by an
        // optional track size (auto by default)
        gal_stracks *T = NEW(p->t, 1, gal_stracks);
        T->rep = -1;
        i32 cap = 0, ncap = 0;
        gal_str *names = 0;
        i32 *lines = 0;
        gal_sareas *A = NEW(p->t, 1, gal_sareas);
        i32 ncell = 0, ccell = 0;
        gal_vp q = *p;
        q.end = slash >= 0 ? slash : p->end;
        for (;;) {
            if (!gal_plinenames_(&q, T, T->n, &names, &lines, &ncap)) return 0;
            gal_ctok const *s = gal_vpeek_(&q);
            if (!s) break;
            if (s->type != GAL_T_STRING) return 0;
            // the string's cells
            i32 i0 = q.i;
            gal_vp one = q;
            one.end = i0 + 1;
            gal_sval av;
            if (!gal_pareas_(&one, &av) || av.kind != GAL_V_DATA) return 0;
            gal_sareas const *sa = (gal_sareas const *)av.p;
            if (A->cols && sa->cols != A->cols) return 0;
            A->cols = sa->cols;
            for (i32 c = 0; c < sa->cols; c++) *PUSH(p->t, A->cells, ncell, ccell) = sa->cells[c];
            A->rows++;
            q.i = i0 + 1;
            gal_strack tr;
            gal_ctok const *nx = gal_vpeek_(&q);
            if (nx && nx->type != GAL_T_STRING && nx->type != GAL_T_LBRACKET) {
                if (!gal_ptracksize_(&q, 0, &tr)) return 0;
            } else {
                gal_zero_(&tr, (iz)sizeof(tr));
                tr.min.kind = tr.max.kind = GAL_V_KW;
                tr.min.kw = tr.max.kw = GAL_L_AUTO;
            }
            *PUSH(p->t, T->t, T->n, cap) = tr;
            if (!gal_plinenames_(&q, T, T->n, &names, &lines, &ncap)) return 0;
        }
        if (!A->rows) return 0;
        T->names = names;
        T->nameline = lines;
        // validate the areas as a whole (rectangles)
        {
            gal_vp chk = *p;
            (void)chk;
        }
        rows.kind = GAL_V_DATA;
        rows.p = T;
        areas.kind = GAL_V_DATA;
        areas.p = A;
        if (slash >= 0) {
            gal_vp c = *p;
            c.i = slash + 1;
            if (!gal_pvalue_(&c, GAL_P_GRID_TEMPLATE_COLUMNS, &cols)) return 0;
        } else {
            gal_stracks *N = NEW(p->t, 1, gal_stracks);
            N->none = 1;
            N->rep = -1;
            cols.kind = GAL_V_DATA;
            cols.p = N;
        }
    }
    gal_dpush_(p->t, o, GAL_P_GRID_TEMPLATE_ROWS, imp, rows);
    gal_dpush_(p->t, o, GAL_P_GRID_TEMPLATE_COLUMNS, imp, cols);
    gal_dpush_(p->t, o, GAL_P_GRID_TEMPLATE_AREAS, imp, areas);
    p->i = p->end;
    return 1;
}

// grid: a grid-template, or auto-flow on one side.
static b32 gal_pgrid_(gal_vp *p, b32 imp, gal_declv *o)
{
    i32 slash = -1;
    b32 af = 0;
    for (i32 i = p->i; i < p->end; i = gal_cnext_(p->ts, i, p->end)) {
        if (gal_vdelim_(&p->ts->t[i], '/') && slash < 0) slash = i;
        if (gal_vident_(&p->ts->t[i], "auto-flow")) af = 1;
    }
    gal_sval init = gal_pinitial_(0);
    if (!af) {
        if (!gal_pgridtemplate_(p, imp, o)) return 0;
        gal_dpush_(p->t, o, GAL_P_GRID_AUTO_ROWS, imp, init);
        gal_dpush_(p->t, o, GAL_P_GRID_AUTO_COLUMNS, imp, init);
        gal_dpush_(p->t, o, GAL_P_GRID_AUTO_FLOW, imp, init);
        return 1;
    }
    if (slash < 0) return 0;
    // which side has auto-flow?
    b32 left = 0;
    for (i32 i = p->i; i < slash; i++) if (gal_vident_(&p->ts->t[i], "auto-flow")) left = 1;
    gal_vp a = *p, b = *p;
    a.end = slash;
    b.i = slash + 1;
    gal_vp *flow = left ? &a : &b, *tmpl = left ? &b : &a;
    b32 dense = 0;
    gal_ctok const *k;
    i32 seen = 0;
    while ((k = gal_vpeek_(flow)) && (gal_vident_(k, "auto-flow") || gal_vident_(k, "dense"))) {
        if (gal_vident_(k, "dense")) dense = 1;
        seen++;
        flow->i++;
    }
    if (!seen) return 0;
    gal_sval autotr, tr, none, fl;
    if (gal_vdone_(flow)) autotr = init;
    else if (!gal_pvalue_(flow, left ? GAL_P_GRID_AUTO_ROWS : GAL_P_GRID_AUTO_COLUMNS, &autotr)) return 0;
    if (!gal_pvalue_(tmpl, left ? GAL_P_GRID_TEMPLATE_COLUMNS : GAL_P_GRID_TEMPLATE_ROWS, &tr)) return 0;
    gal_zero_(&none, (iz)sizeof(none));
    none.kind = GAL_V_KW;
    gal_zero_(&fl, (iz)sizeof(fl));
    fl.kind = GAL_V_KW;
    fl.kw = (u16)(left ? (dense ? GAL_GRIDFLOW_ROW_DENSE : GAL_GRIDFLOW_ROW)
                       : (dense ? GAL_GRIDFLOW_COLUMN_DENSE : GAL_GRIDFLOW_COLUMN));
    gal_dpush_(p->t, o, left ? GAL_P_GRID_TEMPLATE_COLUMNS : GAL_P_GRID_TEMPLATE_ROWS, imp, tr);
    gal_dpush_(p->t, o, left ? GAL_P_GRID_TEMPLATE_ROWS : GAL_P_GRID_TEMPLATE_COLUMNS, imp, init);
    gal_dpush_(p->t, o, GAL_P_GRID_TEMPLATE_AREAS, imp, none);
    gal_dpush_(p->t, o, left ? GAL_P_GRID_AUTO_ROWS : GAL_P_GRID_AUTO_COLUMNS, imp, autotr);
    gal_dpush_(p->t, o, left ? GAL_P_GRID_AUTO_COLUMNS : GAL_P_GRID_AUTO_ROWS, imp, init);
    gal_dpush_(p->t, o, GAL_P_GRID_AUTO_FLOW, imp, fl);
    p->i = p->end;
    return 1;
}

static b32 gal_pfont_(gal_vp *p, b32 imp, gal_declv *o)
{
    gal_sval v[6];
    for (i32 q = 0; q < 6; q++) v[q] = gal_pinitial_(0);
    gal_ctok const *k = gal_vpeek_(p);
    // system fonts: the initial values (the host may style them by UA rules)
    static char const *const sys[] = {"caption", "icon", "menu", "message-box", "small-caption", "status-bar"};
    for (i32 q = 0; q < countof(sys); q++) {
        if (gal_vident_(k, sys[q])) {
            p->i++;
            if (!gal_vdone_(p)) return 0;
            for (i32 r = 0; r < 6; r++) {
                static i32 const lh[6] = {GAL_P_FONT_STYLE, GAL_P_FONT_WEIGHT, GAL_P_FONT_STRETCH, GAL_P_FONT_SIZE, GAL_P_LINE_HEIGHT, GAL_P_FONT_FAMILY};
                gal_dpush_(p->t, o, lh[r], imp, v[r]);
            }
            return 1;
        }
    }
    // [style || variant || weight || stretch]? size [/ line-height]? family
    i32 seen = 0;
    for (i32 guard = 0; guard < 5; guard++) {
        k = gal_vpeek_(p);
        if (!k) return 0;
        if (gal_vident_(k, "normal")) { p->i++; seen++; continue; }
        if (!(seen & 1) && gal_pvalue_part_(p, GAL_P_FONT_STYLE, &v[0])) { seen |= 1; continue; }
        if (gal_vident_(k, "small-caps")) { p->i++; continue; }   // font-variant: not kept
        if (k->type != GAL_T_DIMENSION && k->type != GAL_T_PERCENTAGE) {
            i32 save = p->i;
            gal_sval w;
            if (gal_pvalue_part_(p, GAL_P_FONT_WEIGHT, &w)) { v[1] = w; continue; }
            p->i = save;
            if (gal_pvalue_part_(p, GAL_P_FONT_STRETCH, &w) && k->type == GAL_T_IDENT) { v[2] = w; continue; }
            p->i = save;
        }
        break;
    }
    if (!gal_pvalue_part_(p, GAL_P_FONT_SIZE, &v[3])) return 0;
    k = gal_vpeek_(p);
    if (gal_vdelim_(k, '/')) {
        p->i++;
        if (!gal_pvalue_part_(p, GAL_P_LINE_HEIGHT, &v[4])) return 0;
    }
    if (!gal_pvalue_(p, GAL_P_FONT_FAMILY, &v[5])) return 0;
    static i32 const lh[6] = {GAL_P_FONT_STYLE, GAL_P_FONT_WEIGHT, GAL_P_FONT_STRETCH, GAL_P_FONT_SIZE, GAL_P_LINE_HEIGHT, GAL_P_FONT_FAMILY};
    for (i32 q = 0; q < 6; q++) gal_dpush_(p->t, o, lh[q], imp, v[q]);
    return 1;
}

// Parse a shorthand's value into longhand declarations; 1 if valid.
static b32 gal_pshorthand_(gal_vp *p, i32 sh, b32 imp, gal_declv *o)
{
    i32 lh[24];
    i32 nl = gal_shlong_(sh, lh);
    i32 n0 = o->n;
    b32 ok = 0;
    gal_sval v[8];
    b32 got[8];
    switch (sh) {
    case GAL_SH_MARGIN: case GAL_SH_PADDING: case GAL_SH_INSET: case GAL_SH_BORDER_WIDTH:
    case GAL_SH_BORDER_STYLE: case GAL_SH_BORDER_COLOR:
        ok = gal_p4_(p, sh, imp, o);
        break;
    case GAL_SH_BORDER_RADIUS: {
        i32 b[4];
        i32 n = gal_slashes_(p, b, 3);
        if (n < 1 || n > 2) break;
        gal_vp q = *p;
        q.end = b[1] - 1;
        ok = gal_p4_(&q, sh, imp, o);
        p->i = p->end;
        break;
    }
    case GAL_SH_MARGIN_BLOCK: case GAL_SH_MARGIN_INLINE: case GAL_SH_PADDING_BLOCK:
    case GAL_SH_PADDING_INLINE: case GAL_SH_INSET_BLOCK: case GAL_SH_INSET_INLINE:
    case GAL_SH_GAP: case GAL_SH_GRID_GAP: {
        if (!gal_pvalue_part_(p, lh[0], &v[0])) break;
        if (!gal_vdone_(p)) { if (!gal_pvalue_part_(p, lh[1], &v[1])) break; }
        else v[1] = v[0];
        gal_dpush_(p->t, o, lh[0], imp, v[0]);
        gal_dpush_(p->t, o, lh[1], imp, v[1]);
        ok = 1;
        break;
    }
    case GAL_SH_GRID_ROW_GAP: case GAL_SH_GRID_COLUMN_GAP:
        if (gal_pvalue_part_(p, lh[0], &v[0])) { gal_dpush_(p->t, o, lh[0], imp, v[0]); ok = 1; }
        break;
    case GAL_SH_BORDER: case GAL_SH_BORDER_TOP: case GAL_SH_BORDER_RIGHT: case GAL_SH_BORDER_BOTTOM:
    case GAL_SH_BORDER_LEFT: case GAL_SH_BORDER_BLOCK: case GAL_SH_BORDER_INLINE: {
        i32 three[3] = {lh[0], lh[1], lh[2]};
        if (!gal_pany_(p, three, 3, v, got)) break;
        for (i32 q = 0; q < 3; q++) if (!got[q]) v[q] = gal_pinitial_(three[q]);
        for (i32 q = 0; q < nl; q++) gal_dpush_(p->t, o, lh[q], imp, v[q % 3]);
        ok = 1;
        break;
    }
    case GAL_SH_OVERFLOW:
        if (!gal_pvalue_part_(p, lh[0], &v[0])) break;
        if (!gal_vdone_(p)) { if (!gal_pvalue_part_(p, lh[1], &v[1])) break; }
        else v[1] = v[0];
        gal_dpush_(p->t, o, lh[0], imp, v[0]);
        gal_dpush_(p->t, o, lh[1], imp, v[1]);
        ok = 1;
        break;
    case GAL_SH_FLEX: {
        gal_ctok const *k = gal_vpeek_(p);
        gal_sval g, s, b;
        gal_zero_(&g, (iz)sizeof(g)); g.kind = GAL_V_NUM;
        gal_zero_(&s, (iz)sizeof(s)); s.kind = GAL_V_NUM;
        gal_zero_(&b, (iz)sizeof(b));
        if (gal_vident_(k, "none") || gal_vident_(k, "auto")) {
            b32 none = gal_vident_(k, "none");
            p->i++;
            if (!gal_vdone_(p)) break;
            g.num = s.num = none ? 0 : 1;
            b.kind = GAL_V_KW;
            b.kw = GAL_L_AUTO;
        } else {
            b32 hg = 0, hs = 0, hb = 0;
            while (!gal_vdone_(p)) {
                k = gal_vpeek_(p);
                f64 x;
                if (!hg && (k->type == GAL_T_NUMBER || k->type == GAL_T_FUNCTION) && !(k->type == GAL_T_NUMBER && k->num == 0 && hg)) {
                    i32 save = p->i;
                    if (gal_pnum_(p, 1, 0, &x)) {
                        g.num = (f32)x;
                        hg = 1;
                        k = gal_vpeek_(p);
                        if (k && (k->type == GAL_T_NUMBER || (k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)))) {
                            i32 s2 = p->i;
                            if (gal_pnum_(p, 1, 0, &x)) { s.num = (f32)x; hs = 1; }
                            else p->i = s2;
                        }
                        continue;
                    }
                    p->i = save;
                }
                if (!hb && gal_pvalue_part_(p, GAL_P_FLEX_BASIS, &b)) { hb = 1; continue; }
                goto bad;
            }
            if (!hg && !hb) break;
            if (!hg) g.num = 1;
            if (!hs) s.num = 1;
            if (!hb) { b.kind = GAL_V_LEN; b.unit = GAL_U_PX; b.num = 0; }
        }
        gal_dpush_(p->t, o, GAL_P_FLEX_GROW, imp, g);
        gal_dpush_(p->t, o, GAL_P_FLEX_SHRINK, imp, s);
        gal_dpush_(p->t, o, GAL_P_FLEX_BASIS, imp, b);
        ok = 1;
        break;
    }
    case GAL_SH_FLEX_FLOW:
        if (!gal_pany_(p, lh, 2, v, got)) break;
        for (i32 q = 0; q < 2; q++) gal_dpush_(p->t, o, lh[q], imp, got[q] ? v[q] : gal_pinitial_(lh[q]));
        ok = 1;
        break;
    case GAL_SH_GRID_ROW: case GAL_SH_GRID_COLUMN: case GAL_SH_GRID_AREA:
        ok = gal_pgridpair_(p, lh, nl, imp, o);
        break;
    case GAL_SH_GRID_TEMPLATE: ok = gal_pgridtemplate_(p, imp, o); break;
    case GAL_SH_GRID: ok = gal_pgrid_(p, imp, o); break;
    case GAL_SH_PLACE_ITEMS: case GAL_SH_PLACE_CONTENT: case GAL_SH_PLACE_SELF: {
        if (!gal_pvalue_part_(p, lh[0], &v[0])) break;
        if (!gal_vdone_(p)) { if (!gal_pvalue_part_(p, lh[1], &v[1])) break; }
        else {
            v[1] = v[0];
            // the same keyword must be valid for the justify property too
            gal_ctok const *k = &p->ts->t[p->i - 1];
            if (k->type == GAL_T_IDENT && gal_vident_(k, "baseline") && sh == GAL_SH_PLACE_CONTENT) {
                v[1].kw = GAL_ALIGN_START;
            }
        }
        gal_dpush_(p->t, o, lh[0], imp, v[0]);
        gal_dpush_(p->t, o, lh[1], imp, v[1]);
        ok = 1;
        break;
    }
    case GAL_SH_FONT: ok = gal_pfont_(p, imp, o); break;
    case GAL_SH_LIST_STYLE: {
        gal_ctok const *k;
        b32 none = 0;
        for (i32 q = 0; q < 3; q++) got[q] = 0;
        while ((k = gal_vpeek_(p))) {
            if (gal_vident_(k, "none")) { if (none >= 2) goto bad; none++; p->i++; continue; }
            b32 any = 0;
            for (i32 q = 0; q < 3 && !any; q++) {
                if (got[q]) continue;
                if (gal_pvalue_part_(p, lh[q], &v[q])) { got[q] = 1; any = 1; }
            }
            if (!any) goto bad;
        }
        if (none && got[0] && got[2]) goto bad;
        if (none) {
            gal_sval nonev;
            gal_zero_(&nonev, (iz)sizeof(nonev));
            gal_str *ns = NEW(p->t, 1, gal_str);
            *ns = S("none");
            if (!got[0]) { v[0].kind = GAL_V_DATA; v[0].p = ns; v[0].num = 0; got[0] = 1; }
            else if (!got[2]) { nonev.kind = GAL_V_KW; v[2] = nonev; got[2] = 1; }
        }
        if (!got[0] && !got[1] && !got[2]) goto bad;
        for (i32 q = 0; q < 3; q++) gal_dpush_(p->t, o, lh[q], imp, got[q] ? v[q] : gal_pinitial_(lh[q]));
        ok = 1;
        break;
    }
    case GAL_SH_WHITE_SPACE: {
        gal_ctok const *k = gal_vpeek_(p);
        static struct { char const *k; i32 c, w; } const ws[] = {
            {"normal", GAL_WSCOLLAPSE_COLLAPSE, GAL_TEXTWRAP_WRAP}, {"pre", GAL_WSCOLLAPSE_PRESERVE, GAL_TEXTWRAP_NOWRAP},
            {"pre-wrap", GAL_WSCOLLAPSE_PRESERVE, GAL_TEXTWRAP_WRAP}, {"pre-line", GAL_WSCOLLAPSE_PRESERVE_BREAKS, GAL_TEXTWRAP_WRAP},
            {"nowrap", GAL_WSCOLLAPSE_COLLAPSE, GAL_TEXTWRAP_NOWRAP}, {"break-spaces", GAL_WSCOLLAPSE_BREAK_SPACES, GAL_TEXTWRAP_WRAP},
        };
        for (i32 q = 0; q < countof(ws); q++) {
            if (gal_vident_(k, ws[q].k)) {
                p->i++;
                if (!gal_vdone_(p)) goto bad;
                gal_sval c, w;
                gal_zero_(&c, (iz)sizeof(c)); c.kind = GAL_V_KW; c.kw = (u16)ws[q].c;
                gal_zero_(&w, (iz)sizeof(w)); w.kind = GAL_V_KW; w.kw = (u16)ws[q].w;
                gal_dpush_(p->t, o, GAL_P_WHITE_SPACE_COLLAPSE, imp, c);
                gal_dpush_(p->t, o, GAL_P_TEXT_WRAP_MODE, imp, w);
                ok = 1;
                break;
            }
        }
        if (ok) break;
        if (!gal_pany_(p, lh, 2, v, got)) break;
        for (i32 q = 0; q < 2; q++) gal_dpush_(p->t, o, lh[q], imp, got[q] ? v[q] : gal_pinitial_(lh[q]));
        ok = 1;
        break;
    }
    case GAL_SH_TEXT_WRAP: {
        i32 kw;
        if (!gal_vkwset_(p, GAL_KS_TEXTWRAP, &kw)) {
            gal_ctok const *k = gal_vpeek_(p);
            if (!(gal_vident_(k, "auto"))) break;
            p->i++;
            kw = GAL_TEXTWRAP_WRAP;
        }
        // balance, pretty and stable are text-wrap-style; wrapping stays on
        if (kw != GAL_TEXTWRAP_NOWRAP) kw = GAL_TEXTWRAP_WRAP;
        k_tw: {
            gal_ctok const *k2 = gal_vpeek_(p);
            if (k2 && k2->type == GAL_T_IDENT) { p->i++; goto k_tw; }
        }
        v[0].kind = GAL_V_KW;
        v[0].kw = (u16)kw;
        gal_dpush_(p->t, o, GAL_P_TEXT_WRAP_MODE, imp, v[0]);
        ok = 1;
        break;
    }
    case GAL_SH_BACKGROUND: {
        // only the color of the final layer is kept
        i32 last = p->i;
        for (i32 i = p->i; i < p->end; i = gal_cnext_(p->ts, i, p->end)) {
            if (p->ts->t[i].type == GAL_T_COMMA) last = i + 1;
        }
        gal_sval c;
        gal_zero_(&c, (iz)sizeof(c));
        b32 have = 0;
        for (i32 i = last; i < p->end; i = gal_cnext_(p->ts, i, p->end)) {
            gal_vp q = *p;
            q.i = i;
            q.end = gal_cnext_(p->ts, i, p->end);
            gal_ctok const *k = &p->ts->t[i];
            if (k->type == GAL_T_WS) continue;
            if (k->type == GAL_T_IDENT || k->type == GAL_T_HASH || k->type == GAL_T_FUNCTION) {
                gal_sval cc;
                if (gal_pcolor_(&q, &cc) && gal_vdone_(&q)) { c = cc; have = 1; }
            }
        }
        if (!have) {
            gal_scolor *tr = NEW(p->t, 1, gal_scolor);
            tr->legacy = 1;
            c.kind = GAL_V_COLOR;
            c.p = tr;
        }
        gal_dpush_(p->t, o, GAL_P_BACKGROUND_COLOR, imp, c);
        p->i = p->end;
        ok = 1;
        break;
    }
    }
    if (ok && !gal_vdone_(p)) ok = 0;
bad:
    if (!ok) o->n = n0;
    return ok;
}

// Does a value use var() (or env(), or a custom function)?
static b32 gal_hasvar_(gal_ctoks const *ts, i32 beg, i32 end)
{
    for (i32 i = beg; i < end; i++) {
        gal_ctok const *k = &ts->t[i];
        if (k->type == GAL_T_FUNCTION && (gal_strieq_(k->s, S("var")) || gal_strieq_(k->s, S("env")) ||
                                          (k->s.len > 2 && k->s.data[0] == '-' && k->s.data[1] == '-'))) return 1;
    }
    return 0;
}

static i32 gal_wide_(gal_ctoks const *ts, i32 beg, i32 end)
{
    while (beg < end && ts->t[beg].type == GAL_T_WS) beg++;
    while (end > beg && ts->t[end-1].type == GAL_T_WS) end--;
    if (end - beg != 1 || ts->t[beg].type != GAL_T_IDENT) return 0;
    gal_str s = ts->t[beg].s;
    if (gal_strieq_(s, S("initial"))) return GAL_W_INITIAL;
    if (gal_strieq_(s, S("inherit"))) return GAL_W_INHERIT;
    if (gal_strieq_(s, S("unset"))) return GAL_W_UNSET;
    if (gal_strieq_(s, S("revert"))) return GAL_W_REVERT;
    if (gal_strieq_(s, S("revert-layer"))) return GAL_W_REVERT_LAYER;
    return 0;
}

// Parse one declaration node into longhand declarations. Returns 0 when
// it is invalid or unknown (nothing added).
static b32 gal_parsedecl_(gal_t *t, gal_ctx *cx, gal_ctoks const *ts, gal_cssnode const *c, gal_declv *o)
{
    gal_str name = c->name;
    i32 beg = c->pre, end = c->pre + c->npre;
    b32 imp = c->important;
    if (name.len > 2 && name.data[0] == '-' && name.data[1] == '-') {
        // custom property: the tokens, whitespace trimmed
        while (beg < end && ts->t[beg].type == GAL_T_WS) beg++;
        while (end > beg && ts->t[end-1].type == GAL_T_WS) end--;
        gal_decl *d = PUSH(t, o->v, o->n, o->cap);
        d->prop = GAL_P_CUSTOM;
        d->imp = (u8)imp;
        d->wide = (u8)gal_wide_(ts, beg, end);
        gal_raw *r = NEW(t, 1, gal_raw);
        r->ts = ts;
        r->beg = beg;
        r->end = end;
        r->name = name;
        d->v.kind = GAL_V_DATA;
        d->v.p = r;
        return 1;
    }
    i32 prop = gal_propfind_(name), sh = -1;
    if (prop < 0) {
        sh = gal_shfind_(name);
        if (sh < 0) return 0;
    }
    i32 lh[24], nl = 1;
    if (sh >= 0) nl = gal_shlong_(sh, lh);
    else lh[0] = prop;
    i32 wide = gal_wide_(ts, beg, end);
    if (wide) {
        for (i32 q = 0; q < nl; q++) {
            gal_sval v;
            gal_zero_(&v, (iz)sizeof(v));
            gal_dpush_(t, o, lh[q], imp, v);
            o->v[o->n - 1].wide = (u8)wide;
        }
        return 1;
    }
    if (gal_hasvar_(ts, beg, end)) {
        gal_raw *r = NEW(t, 1, gal_raw);
        r->ts = ts;
        r->beg = beg;
        r->end = end;
        r->name = name;
        for (i32 q = 0; q < nl; q++) {
            gal_sval v;
            gal_zero_(&v, (iz)sizeof(v));
            v.kind = GAL_V_DATA;
            v.p = r;
            gal_dpush_(t, o, lh[q], imp, v);
            o->v[o->n - 1].pending = 1;
            o->v[o->n - 1].sh = (u16)(sh + 1);
        }
        return 1;
    }
    gal_vp p;
    gal_zero_(&p, (iz)sizeof(p));
    p.t = t;
    p.cx = cx;
    p.ts = ts;
    p.i = beg;
    p.end = end;
    if (sh >= 0) return gal_pshorthand_(&p, sh, imp, o);
    gal_sval v;
    if (!gal_pvalue_(&p, prop, &v)) return 0;
    gal_dpush_(t, o, prop, imp, v);
    return 1;
}
// ----------------------------------------------------------------------
// Computed values
// ----------------------------------------------------------------------

// Custom properties of an element, computed: names and values as CSS
// text, sorted by name.
typedef struct gal_customs gal_customs;
struct gal_customs {
    i32 n;
    gal_str const *names;
    gal_str const *values;
};

// A computing context: one element (or pseudo-element) being computed.
typedef struct {
    gal_t *t;
    gal_doc *d;
    gal_media const *m;
    gal_cstyle *s;
    gal_cstyle const *parent;   // the parent's style (the initial style for the root)
    gal_cstyle const *init;     // the initial style
    gal_cstyle const *root;     // the root element's style (rem), null while computing it
    gal_ureso u;
    u32 have;                   // which GAL_REL_ entries of u are filled
    b32 dark;
    gal_calc const *tmpcalc;    // an expression with custom units folded (gal_ccureso_)
} gal_cc;

static void gal_hostmetrics_(gal_ctx *cx, i32 font, f32 size, gal_metrics *m)
{
    if (cx->host.metrics) { cx->host.metrics(cx->host.ctx, font, size, m); return; }
    // the Ahem font, with ascent and descent rounded as browsers do
    f32 a = (f32)gal_floor_(size * 0.8 + 0.5), dsc = (f32)gal_floor_(size * 0.2 + 0.5);
    m->ascent = a;
    m->descent = dsc;
    m->linegap = 0;
    m->xheight = size * 0.8f;
    m->capheight = size * 0.8f;
    m->zero = size;
    m->ideo = size;
    m->underline = size * 0.1f;
}

// Fill the relative unit r of c->u (font-relative ones need metrics).
static f64 gal_rel_(gal_cc *c, i32 r)
{
    if (c->have >> r & 1) return c->u.rel[r];
    gal_cstyle const *s = c->s;
    gal_media const *m = c->m;
    f64 v = 0;
    switch (r) {
    case GAL_REL_EM: v = s->font_size; break;
    case GAL_REL_REM: v = c->root ? c->root->font_size : s->font_size; break;
    case GAL_REL_EX: case GAL_REL_CH: case GAL_REL_CAP: case GAL_REL_IC:
    case GAL_REL_REX: case GAL_REL_RCH: case GAL_REL_RCAP: case GAL_REL_RIC: {
        b32 rootrel = r == GAL_REL_REX || r == GAL_REL_RCH || r == GAL_REL_RCAP || r == GAL_REL_RIC;
        gal_cstyle const *fs = rootrel && c->root ? c->root : s;
        gal_metrics mt;
        gal_zero_(&mt, (iz)sizeof(mt));
        gal_hostmetrics_(c->d->cx, fs->font, fs->font_size, &mt);
        v = r == GAL_REL_EX || r == GAL_REL_REX ? mt.xheight :
            r == GAL_REL_CH || r == GAL_REL_RCH ? mt.zero :
            r == GAL_REL_CAP || r == GAL_REL_RCAP ? mt.capheight : mt.ideo;
        break;
    }
    case GAL_REL_LH: case GAL_REL_RLH: {
        gal_cstyle const *fs = r == GAL_REL_RLH && c->root ? c->root : s;
        if (fs->line_height_isnum) v = fs->line_height_num * fs->font_size;
        else if (fs->line_height.kind == GAL_L_LEN) v = fs->line_height.px;
        else {
            gal_metrics mt;
            gal_zero_(&mt, (iz)sizeof(mt));
            gal_hostmetrics_(c->d->cx, fs->font, fs->font_size, &mt);
            v = mt.ascent + mt.descent + mt.linegap;
        }
        break;
    }
    case GAL_REL_VW: case GAL_REL_VI: v = m->width / 100; break;
    case GAL_REL_VH: case GAL_REL_VB: v = m->height / 100; break;
    case GAL_REL_VMIN: v = (m->width < m->height ? m->width : m->height) / 100; break;
    case GAL_REL_VMAX: v = (m->width > m->height ? m->width : m->height) / 100; break;
    }
    c->u.rel[r] = v;
    c->have |= 1u << r;
    return v;
}

static f64 gal_ext_unitpx_(gal_cc *c, i32 k);

// A ureso with every unit the expression needs filled.
static gal_ureso const *gal_ccureso_(gal_cc *c, gal_calc const *k)
{
    for (i32 q = 0; q < k->n; q++) {
        gal_cop const *o = &k->op[q];
        if (o->op == GAL_C_LEAF && o->unit < GAL_U_COUNT && gal_units_[o->unit].rel) gal_rel_(c, gal_units_[o->unit].rel);
        if (o->op == GAL_C_LEAF && o->unit >= GAL_U_CUSTOM) {
            // custom units have no slot: fold them to px in a copy
            gal_calc *k2 = NEW(c->t, 1, gal_calc);
            *k2 = *k;
            gal_cop *ops = NEWRAW(c->t, k->n, gal_cop);
            for (i32 r = 0; r < k->n; r++) {
                ops[r] = k->op[r];
                if (ops[r].op == GAL_C_LEAF && ops[r].unit >= GAL_U_CUSTOM) {
                    ops[r].v *= gal_ext_unitpx_(c, ops[r].unit - GAL_U_CUSTOM);
                    ops[r].unit = GAL_U_PX;
                }
            }
            k2->op = ops;
            *(gal_calc const **)&c->tmpcalc = k2;
        }
    }
    return &c->u;
}

// px per custom unit (gal_ext_unit) for this element.
static f64 gal_ext_unitpx_(gal_cc *c, i32 k)
{
    gal_extunit const *u = &c->d->cx->x->units[k];
    return u->px + u->em * c->s->font_size + u->vw * c->m->width / 100 + u->vh * c->m->height / 100;
}

static f64 gal_ccabs_(gal_cc *c, f64 v, i32 unit)
{
    if (unit < GAL_U_COUNT && gal_units_[unit].rel) return v * gal_rel_(c, gal_units_[unit].rel);
    if (unit >= GAL_U_CUSTOM) return v * gal_ext_unitpx_(c, unit - GAL_U_CUSTOM);
    return gal_tocanon_(v, unit, 0);
}

// A specified length-percentage to its computed value.
static gal_len gal_cclen_(gal_cc *c, gal_sval const *v)
{
    gal_len l;
    gal_zero_(&l, (iz)sizeof(l));
    switch (v->kind) {
    case GAL_V_KW:
        l.kind = (u8)v->kw;
        if (v->kw == GAL_L_FIT_CONTENT && v->p) {
            gal_len a = gal_cclen_(c, (gal_sval const *)v->p);
            l.px = a.px;
            l.pct = a.pct;
            l.haspct = a.haspct;
            l.hasarg = 1;
        }
        break;
    case GAL_V_LEN:
        l.kind = GAL_L_LEN;
        if (v->unit == GAL_U_PCT) { l.pct = v->num; l.haspct = 1; }
        else l.px = (f32)gal_ccabs_(c, v->num, v->unit);
        break;
    case GAL_V_CALC: {
        gal_calc const *k = (gal_calc const *)v->p;
        c->tmpcalc = 0;
        gal_ureso const *u = gal_ccureso_(c, k);
        if (c->tmpcalc) k = c->tmpcalc;
        f64 px, pct;
        if (gal_calclinear_(k, u, &px, &pct)) {
            l.kind = GAL_L_LEN;
            l.px = (f32)px;
            l.pct = (f32)pct;
            l.haspct = k->haspct;
            if (v->unit && !k->haspct && l.px < 0) l.px = 0;   // non-negative contexts clamp
        } else {
            l.kind = GAL_L_CALC;
            l.calc = gal_calcabs_(c->t, k, u);
            l.haspct = 1;
        }
        break;
    }
    case GAL_V_NUM:
        l.kind = GAL_L_LEN;
        l.px = v->num;
        break;
    }
    return l;
}

// A length that must be absolute (no percentages allowed here).
static f32 gal_cclenpx_(gal_cc *c, gal_sval const *v)
{
    gal_len l = gal_cclen_(c, v);
    if (l.kind == GAL_L_CALC) return (f32)gal_calceval_(l.calc, 0, 0);
    return l.px;
}

// The default font size ("medium").
static f32 gal_medium_(gal_media const *m) { return m->font_size > 0 ? m->font_size : 16; }

// Set the initial values of every property.
static void gal_initstyle_(gal_cstyle *s, gal_media const *m)
{
    gal_zero_(s, (iz)sizeof(*s));
    s->display = GAL_DISPLAY_INLINE;
    s->visibility = GAL_VISIBILITY_VISIBLE;
    gal_color black = {0, 0, 0, 1}, transparent = {0, 0, 0, 0};
    s->color = black;
    s->background_color = transparent;
    for (i32 q = 0; q < 4; q++) {
        s->border_width[q] = 3;      // medium (zeroed by style none below)
        s->border_color[q] = black;  // currentcolor, resolved
        s->margin[q].kind = GAL_L_LEN;
        s->padding[q].kind = GAL_L_LEN;
        s->inset[q].kind = GAL_L_AUTO;
    }
    s->width.kind = s->height.kind = GAL_L_AUTO;
    s->min_width.kind = s->min_height.kind = GAL_L_AUTO;
    s->max_width.kind = s->max_height.kind = GAL_L_NONE;
    s->z_auto = 1;
    s->aspect_auto = 1;
    s->opacity = 1;
    static gal_str const serif = {"serif", 5};
    s->font_family = &serif;
    s->nfont_family = 1;
    s->font_size = gal_medium_(m);
    s->font_weight = 400;
    s->font_stretch = 100;
    s->line_height.kind = GAL_L_NORMAL;
    s->text_indent.kind = GAL_L_LEN;
    s->tab_size = 8;
    s->tab_size_isnum = 1;
    s->vertical_align_len.kind = GAL_L_LEN;
    s->list_style_type = S("disc");
    s->content_kind = GAL_CONTENT_NORMAL;
    s->nquotes = -1;
    s->flex_shrink = 1;
    s->flex_basis.kind = GAL_L_AUTO;
    s->row_gap.kind = s->column_gap.kind = GAL_L_NORMAL;
    s->justify_content = GAL_ALIGN_NORMAL;
    s->align_items = GAL_ALIGN_NORMAL;
    s->align_self = GAL_ALIGN_AUTO;
    s->align_content = GAL_ALIGN_NORMAL;
    s->justify_items = GAL_ALIGN_LEGACY;
    s->justify_self = GAL_ALIGN_AUTO;
    s->grid_template_rows.rep = s->grid_template_columns.rep = -1;
    s->grid_auto_rows.rep = s->grid_auto_columns.rep = -1;
    static gal_track const autotrack = {{0, 0, GAL_L_AUTO, 0, 0, 0, 0}, {0, 0, GAL_L_AUTO, 0, 0, 0, 0}};
    s->grid_auto_rows.t = &autotrack;
    s->grid_auto_rows.n = 1;
    s->grid_auto_columns.t = &autotrack;
    s->grid_auto_columns.n = 1;
}

// Copy a property's computed value from another style.
static void gal_copyprop_(gal_cstyle *dst, gal_cstyle const *src, i32 prop)
{
    gal_propdef const *d = &gal_props_[prop];
    gal_cpy_((char *)dst + d->off, (char const *)src + d->off, d->size);
}

// ---- var() substitution ----

typedef struct {
    gal_str *names;    // custom properties declared on the element (winners)
    gal_decl const **decl;
    i32 n;
    gal_str *out;      // computed text, by index
    u8 *state;         // 0 not done, 1 in progress, 2 done, 3 invalid (cycle)
} gal_cvars;

static gal_str gal_customlookup_(gal_customs const *cs, gal_str name, b32 *found)
{
    gal_str none = {"", 0};
    *found = 0;
    if (!cs) return none;
    i32 lo = 0, hi = cs->n - 1;
    while (lo <= hi) {
        i32 mid = (lo + hi) / 2;
        gal_str a = cs->names[mid];
        i32 cmp = 0;
        iz k = 0;
        for (; !cmp && k < a.len && k < name.len; k++) cmp = (i32)(u8)a.data[k] - (i32)(u8)name.data[k];
        if (!cmp) cmp = (i32)(a.len - name.len);
        if (!cmp) { *found = 1; return cs->values[mid]; }
        if (cmp > 0) hi = mid - 1; else lo = mid + 1;
    }
    return none;
}

#ifndef GAL_MAX_VAR_LENGTH
#define GAL_MAX_VAR_LENGTH (1 << 20)
#endif

static b32 gal_varresolve_(gal_cc *c, gal_cvars *V, gal_customs const *inherited, gal_str name, gal_str *out, i32 depth);

// Substitute var() in tokens [beg, end) of ts into b. Returns 0 when the
// value is invalid at computed-value time (an unknown var() with no
// fallback, a cycle, or the length limit).
static b32 gal_varsubst_(gal_cc *c, gal_cvars *V, gal_customs const *inh, gal_ctoks const *ts,
                         i32 beg, i32 end, gal_buf *b, i32 depth)
{
    if (depth > GAL_MAX_CSS_DEPTH) return 0;
    i32 i = beg;
    while (i < end) {
        gal_ctok const *k = &ts->t[i];
        if (k->type == GAL_T_FUNCTION && (gal_strieq_(k->s, S("var")) || gal_strieq_(k->s, S("env")))) {
            b32 env = (k->s.data[0] | 32) == 'e';
            i32 close = k->match < end ? k->match : end;
            i32 j = i + 1;
            while (j < close && ts->t[j].type == GAL_T_WS) j++;
            if (j >= close || ts->t[j].type != GAL_T_IDENT) return 0;
            gal_str name = ts->t[j].s;
            j++;
            while (j < close && ts->t[j].type == GAL_T_WS) j++;
            i32 fb = -1;
            if (j < close) {
                if (ts->t[j].type != GAL_T_COMMA) return 0;
                fb = j + 1;
            }
            gal_str val;
            b32 ok = !env && gal_varresolve_(c, V, inh, name, &val, depth + 1);
            gal_bputs_(c->t, b, S("/**/"));
            if (ok) gal_bputs_(c->t, b, val);
            else if (fb >= 0) { if (!gal_varsubst_(c, V, inh, ts, fb, close, b, depth + 1)) return 0; }
            else return 0;
            gal_bputs_(c->t, b, S("/**/"));
            i = close + (close < end ? 1 : 0);
            if (b->len > GAL_MAX_VAR_LENGTH) return 0;
            continue;
        }
        // copy the token's source text; functions and blocks recurse via
        // their contents so nested var()s are found
        if (k->type == GAL_T_FUNCTION || k->type == GAL_T_LPAREN || k->type == GAL_T_LBRACKET || k->type == GAL_T_LBRACE) {
            i32 close = k->match < end ? k->match : end;
            gal_bput_(c->t, b, ts->src.data + k->pos, k->len);
            if (!gal_varsubst_(c, V, inh, ts, i + 1, close, b, depth + 1)) return 0;
            if (close < end && ts->t[close].type != GAL_T_EOF) gal_bput_(c->t, b, ts->src.data + ts->t[close].pos, ts->t[close].len);
            i = close + 1;
            continue;
        }
        if (k->type == GAL_T_EOF) break;
        gal_bput_(c->t, b, ts->src.data + k->pos, k->len);
        if (b->len > GAL_MAX_VAR_LENGTH) return 0;
        i++;
    }
    return 1;
}

// The computed value of custom property name on this element.
static b32 gal_varresolve_(gal_cc *c, gal_cvars *V, gal_customs const *inh, gal_str name, gal_str *out, i32 depth)
{
    for (i32 q = 0; q < V->n; q++) {
        if (!gal_streq_(V->names[q], name)) continue;
        if (V->state[q] == 2) { *out = V->out[q]; return 1; }
        if (V->state[q] == 1 || V->state[q] == 3) { V->state[q] = 3; return 0; }   // a cycle
        V->state[q] = 1;
        gal_decl const *d = V->decl[q];
        gal_raw const *r = (gal_raw const *)d->v.p;
        gal_buf b = {0, 0, 0};
        b32 ok;
        if (d->wide == GAL_W_INHERIT || d->wide == GAL_W_UNSET || d->wide == GAL_W_REVERT || d->wide == GAL_W_REVERT_LAYER) {
            b32 f;
            gal_str v = gal_customlookup_(inh, name, &f);
            ok = f;
            gal_bputs_(c->t, &b, v);
        } else if (d->wide == GAL_W_INITIAL) {
            ok = 0;
        } else {
            ok = gal_varsubst_(c, V, inh, r->ts, r->beg, r->end, &b, depth);
        }
        if (V->state[q] == 3) ok = 0;   // part of a cycle
        V->state[q] = ok ? 2 : 3;
        V->out[q].data = b.data ? b.data : "";
        V->out[q].len = b.len;
        if (!ok) return 0;
        *out = V->out[q];
        return 1;
    }
    b32 f;
    *out = gal_customlookup_(inh, name, &f);
    return f;
}

// ---- computing one property from a declaration ----

static gal_atom gal_ccatom_(gal_cc *c, gal_str s)
{
    // names used by grid lines and areas: atoms of the document, found
    // without making new ones (an unknown name can never match a line)
    gal_atom a = gal_atom_find2_(c->d->cx, c->d->x, s);
    return a ? a : -1 - (gal_atom)(gal_hash_(s) & 0x3fffffff);
}

static void gal_cctracks_(gal_cc *c, gal_stracks const *S, gal_tracks *T)
{
    gal_zero_(T, (iz)sizeof(*T));
    T->rep = -1;
    if (S->none) return;
    if (S->subgrid) { T->subgrid = 1; return; }
    gal_track *t = NEW(c->t, S->n, gal_track);
    for (i32 q = 0; q < S->n; q++) {
        t[q].min = gal_cclen_(c, &S->t[q].min);
        t[q].max = gal_cclen_(c, &S->t[q].max);
        if (S->t[q].max.kind == GAL_V_KW && S->t[q].max.kw == GAL_L_FR) t[q].max.px = S->t[q].max.num;
        if (S->t[q].fit) { t[q].max.hasarg = 1; t[q].max.kind = GAL_L_FIT_CONTENT; }
    }
    T->t = t;
    T->n = S->n;
    T->rep = S->rep;
    T->nrep = S->nrep;
    T->autorep = S->autorep;
    if (S->nnames) {
        i32 *cnt = NEW(c->t, S->n + 1, i32);
        i32 mx = 0;
        for (i32 q = 0; q < S->nnames; q++) {
            i32 l = S->nameline[q];
            if (l >= 0 && l <= S->n && ++cnt[l] > mx) mx = cnt[l];
        }
        gal_atom *names = NEW(c->t, (S->n + 1) * mx, gal_atom);
        i32 *fill = NEW(c->t, S->n + 1, i32);
        for (i32 q = 0; q < S->nnames; q++) {
            i32 l = S->nameline[q];
            if (l < 0 || l > S->n) continue;
            names[l * mx + fill[l]++] = gal_ccatom_(c, S->names[q]);
        }
        T->names = names;
        T->nnames = cnt;
        T->maxnames = mx;
    }
}

static void gal_ccareas_(gal_cc *c, gal_sareas const *A)
{
    gal_cstyle *s = c->s;
    i32 n = A->rows * A->cols;
    gal_area *v = NEW(c->t, n > 0 ? n : 1, gal_area);
    i32 k = 0;
    for (i32 a = 0; a < n; a++) {
        if (!A->cells[a].len) continue;
        b32 seen = 0;
        for (i32 b = 0; b < a && !seen; b++) seen = gal_streq_(A->cells[a], A->cells[b]);
        if (seen) continue;
        i32 r0 = A->rows, c0 = A->cols, r1 = -1, c1 = -1;
        for (i32 b = a; b < n; b++) {
            if (!gal_streq_(A->cells[a], A->cells[b])) continue;
            i32 r = b / A->cols, cc = b % A->cols;
            if (r < r0) r0 = r;
            if (cc < c0) c0 = cc;
            if (r > r1) r1 = r;
            if (cc > c1) c1 = cc;
        }
        v[k].name = gal_ccatom_(c, A->cells[a]);
        v[k].row0 = r0 + 1; v[k].col0 = c0 + 1; v[k].row1 = r1 + 2; v[k].col1 = c1 + 2;
        k++;
    }
    s->grid_areas = v;
    s->ngrid_areas = k;
    s->grid_area_rows = A->rows;
    s->grid_area_cols = A->cols;
}

static void gal_ccprop_(gal_cc *c, i32 prop, gal_sval const *v)
{
    gal_cstyle *s = c->s;
    gal_propdef const *d = &gal_props_[prop];
    char *f = (char *)s + d->off;
    if (gal_isinitial_(v)) { gal_copyprop_(s, c->init, prop); return; }
    switch (d->type) {
    case GAL_PT_KW: case GAL_PT_DISPLAY:
        *(u8 *)f = (u8)v->kw;
        break;
    case GAL_PT_ALIGN:
        *(u8 *)f = (u8)v->kw;
        break;
    case GAL_PT_LP:
        *(gal_len *)f = gal_cclen_(c, v);
        break;
    case GAL_PT_BWIDTH:
        *(f32 *)f = gal_cclenpx_(c, v);
        break;
    case GAL_PT_COLOR: {
        gal_scolor const *sc = (gal_scolor const *)v->p;
        // currentcolor: on color itself it means inherit
        gal_color cur = prop == GAL_P_COLOR ? c->parent->color : s->color;
        *(gal_color *)f = gal_colorresolve_(sc, cur, c->dark);
        break;
    }
    case GAL_PT_NUM: *(f32 *)f = v->num; break;
    case GAL_PT_INT: *(i32 *)f = (i32)v->num; break;
    case GAL_PT_ZINDEX:
        if (v->kind == GAL_V_KW) { s->z_auto = 1; s->z_index = 0; }
        else { s->z_auto = 0; s->z_index = (i32)v->num; }
        break;
    case GAL_PT_OPACITY: s->opacity = gal_clampf_(v->num, 0, 1); break;
    case GAL_PT_ASPECT: s->aspect_ratio = v->num; s->aspect_auto = (u8)(v->kw || v->num <= 0); break;
    case GAL_PT_FFAMILY:
        s->font_family = (gal_str const *)v->p;
        s->nfont_family = (i32)v->num;
        break;
    case GAL_PT_FSIZE: {
        f32 pf = c->parent->font_size;
        if (v->kind == GAL_V_NUM) s->font_size = v->num > 0 ? gal_medium_(c->m) * v->num : pf * -v->num;
        else if (v->kind == GAL_V_LEN && v->unit == GAL_U_PCT) s->font_size = pf * v->num / 100;
        else {
            // em and ex here are relative to the parent's font
            gal_cc pc = *c;
            pc.s = (gal_cstyle *)c->parent;
            pc.have = 0;
            gal_len l = gal_cclen_(&pc, v);
            s->font_size = l.kind == GAL_L_CALC ? (f32)gal_calceval_(l.calc, 0, pf) : l.px + l.pct * pf / 100;
        }
        if (s->font_size < 0) s->font_size = 0;
        c->have = 0;
        break;
    }
    case GAL_PT_FWEIGHT: {
        i32 w = (i32)v->num, pw = c->parent->font_weight;
        if (w == -1) w = pw < 350 ? 400 : pw < 550 ? 700 : pw < 900 ? 900 : pw;
        else if (w == -2) w = pw < 100 ? pw : pw < 550 ? 100 : pw < 750 ? 400 : 700;
        s->font_weight = w;
        break;
    }
    case GAL_PT_FSTYLE: s->font_style = (u8)v->kw; break;
    case GAL_PT_FSTRETCH: s->font_stretch = v->num; break;
    case GAL_PT_LHEIGHT:
        s->line_height_isnum = 0;
        s->line_height_num = 0;
        if (v->kind == GAL_V_KW) { gal_zero_(&s->line_height, (iz)sizeof(s->line_height)); s->line_height.kind = GAL_L_NORMAL; }
        else if (v->kind == GAL_V_NUM) {
            s->line_height_isnum = 1;
            s->line_height_num = v->num;
            gal_zero_(&s->line_height, (iz)sizeof(s->line_height));
            s->line_height.kind = GAL_L_LEN;
            s->line_height.px = v->num * s->font_size;
        } else {
            gal_len l = gal_cclen_(c, v);
            f32 px = l.kind == GAL_L_CALC ? (f32)gal_calceval_(l.calc, 0, s->font_size) : l.px + l.pct * s->font_size / 100;
            gal_zero_(&s->line_height, (iz)sizeof(s->line_height));
            s->line_height.kind = GAL_L_LEN;
            s->line_height.px = px < 0 ? 0 : px;
        }
        break;
    case GAL_PT_VALIGN:
        if (v->kind == GAL_V_KW) {
            s->vertical_align = (u8)v->kw;
            gal_zero_(&s->vertical_align_len, (iz)sizeof(gal_len));
        } else {
            s->vertical_align = GAL_VALIGN_LENGTH;
            s->vertical_align_len = gal_cclen_(c, v);
        }
        break;
    case GAL_PT_SPACING: {
        f32 px = 0;
        if (v->kind != GAL_V_KW) {
            gal_len l = gal_cclen_(c, v);
            px = l.kind == GAL_L_CALC ? (f32)gal_calceval_(l.calc, 0, s->font_size) : l.px + l.pct * s->font_size / 100;
        }
        *(f32 *)f = px;
        break;
    }
    case GAL_PT_TABSIZE:
        if (v->kind == GAL_V_NUM) { s->tab_size = v->num; s->tab_size_isnum = 1; }
        else { s->tab_size = gal_cclenpx_(c, v); s->tab_size_isnum = 0; }
        break;
    case GAL_PT_LISTTYPE:
        s->list_style_type = *(gal_str const *)v->p;
        s->list_style_type_isstr = (u8)(v->num != 0);
        break;
    case GAL_PT_IMAGE:
        if (v->kind == GAL_V_KW) { s->list_style_image.data = ""; s->list_style_image.len = 0; }
        else s->list_style_image = *(gal_str const *)v->p;
        break;
    case GAL_PT_CONTENT:
        if (v->kind == GAL_V_KW) { s->content_kind = v->kw; s->content = 0; s->ncontent = 0; }
        else { s->content_kind = GAL_CONTENT_LIST; s->content = (gal_content const *)v->p; s->ncontent = (i32)v->num; }
        break;
    case GAL_PT_COUNTERS: {
        gal_counter const *list = v->kind == GAL_V_KW ? 0 : (gal_counter const *)v->p;
        i32 n = v->kind == GAL_V_KW ? 0 : (i32)v->num;
        if (prop == GAL_P_COUNTER_RESET) { s->counter_reset = list; s->ncounter_reset = n; }
        else if (prop == GAL_P_COUNTER_INCREMENT) { s->counter_increment = list; s->ncounter_increment = n; }
        else { s->counter_set = list; s->ncounter_set = n; }
        break;
    }
    case GAL_PT_QUOTES:
        if (v->kind == GAL_V_KW) { s->quotes = 0; s->nquotes = v->kw ? -1 : 0; }
        else { s->quotes = (gal_str const *)v->p; s->nquotes = (i32)v->num; }
        break;
    case GAL_PT_TRACKS:
        gal_cctracks_(c, (gal_stracks const *)v->p, (gal_tracks *)f);
        if (d->arg && ((gal_tracks *)f)->n == 0) gal_copyprop_(s, c->init, prop);
        break;
    case GAL_PT_AREAS:
        if (v->kind == GAL_V_KW) { s->grid_areas = 0; s->ngrid_areas = 0; s->grid_area_rows = s->grid_area_cols = 0; }
        else gal_ccareas_(c, (gal_sareas const *)v->p);
        break;
    case GAL_PT_GRIDFLOW: s->grid_auto_flow = (u8)v->kw; break;
    case GAL_PT_GRIDLINE: {
        gal_sgridline const *g = (gal_sgridline const *)v->p;
        gal_gridline *o = (gal_gridline *)f;
        o->kind = g->kind;
        o->n = g->n;
        o->name = g->name.len ? gal_ccatom_(c, g->name) : 0;
        break;
    }
    case GAL_PT_BSPACING: {
        gal_sval const *b = (gal_sval const *)v->p;
        s->border_spacing[0] = gal_cclenpx_(c, &b[0]);
        s->border_spacing[1] = gal_cclenpx_(c, &b[1]);
        break;
    }
    case GAL_PT_RADIUS: {
        gal_len l = gal_cclen_(c, v);
        *(f32 *)f = l.px;
        break;
    }
    }
}

// Apply a declaration (resolving pending var() values and CSS-wide
// keywords). Pending values are substituted, tokenized and parsed here.
static void gal_ccdecl_(gal_cc *c, gal_cvars *V, gal_customs const *inh, gal_decl const *dl, gal_decl const *revert)
{
    i32 prop = dl->prop;
    i32 wide = dl->wide;
    if (wide == GAL_W_REVERT || wide == GAL_W_REVERT_LAYER) {
        if (revert) { gal_ccdecl_(c, V, inh, revert, 0); return; }
        wide = GAL_W_UNSET;
    }
    if (wide == GAL_W_UNSET) wide = gal_props_[prop].inherited ? GAL_W_INHERIT : GAL_W_INITIAL;
    if (wide == GAL_W_INHERIT) { gal_copyprop_(c->s, c->parent, prop); return; }
    if (wide == GAL_W_INITIAL) { gal_copyprop_(c->s, c->init, prop); return; }
    if (!dl->pending) { gal_ccprop_(c, prop, &dl->v); return; }
    // substitute, then parse as the declared property (a shorthand is
    // parsed whole and this longhand picked from it)
    gal_raw const *r = (gal_raw const *)dl->v.p;
    gal_buf b = {0, 0, 0};
    b32 ok = gal_varsubst_(c, V, inh, r->ts, r->beg, r->end, &b, 0);
    if (ok) {
        gal_str text = {b.data ? b.data : "", b.len};
        gal_ctoks *ts = gal_ctokenize_(c->t, text, 0);
        gal_cssnode node;
        gal_zero_(&node, (iz)sizeof(node));
        node.kind = GAL_CN_DECL;
        node.name = r->name;
        node.pre = 0;
        node.npre = ts->n - 1;
        gal_declv o = {0, 0, 0};
        ok = 0;
        if (gal_parsedecl_(c->t, c->d->cx, ts, &node, &o)) {
            for (i32 q = 0; q < o.n; q++) {
                if (o.v[q].prop != prop || o.v[q].pending) continue;
                gal_decl d2 = o.v[q];
                gal_ccdecl_(c, V, inh, &d2, 0);
                ok = 1;
                break;
            }
        }
    }
    if (!ok) {
        // invalid at computed-value time: as unset
        if (gal_props_[prop].inherited) gal_copyprop_(c->s, c->parent, prop);
        else gal_copyprop_(c->s, c->init, prop);
    }
}

// ---- fixups after the cascade ----

static b32 gal_isinlinelevel_(i32 d)
{
    return d == GAL_DISPLAY_INLINE || d == GAL_DISPLAY_INLINE_BLOCK || d == GAL_DISPLAY_INLINE_FLEX ||
           d == GAL_DISPLAY_INLINE_GRID || d == GAL_DISPLAY_INLINE_TABLE || d == GAL_DISPLAY_INLINE_LIST_ITEM ||
           d == GAL_DISPLAY_RUBY || d == GAL_DISPLAY_RUBY_TEXT;
}

// Blockify a display value (CSS Display 3, 2.7).
static i32 gal_blockify_(i32 d)
{
    switch (d) {
    case GAL_DISPLAY_INLINE: case GAL_DISPLAY_INLINE_BLOCK: case GAL_DISPLAY_RUBY: case GAL_DISPLAY_RUBY_TEXT:
    case GAL_DISPLAY_TABLE_ROW_GROUP: case GAL_DISPLAY_TABLE_HEADER_GROUP: case GAL_DISPLAY_TABLE_FOOTER_GROUP:
    case GAL_DISPLAY_TABLE_ROW: case GAL_DISPLAY_TABLE_CELL: case GAL_DISPLAY_TABLE_COLUMN_GROUP:
    case GAL_DISPLAY_TABLE_COLUMN: case GAL_DISPLAY_TABLE_CAPTION:
        return GAL_DISPLAY_BLOCK;
    case GAL_DISPLAY_INLINE_FLEX: return GAL_DISPLAY_FLEX;
    case GAL_DISPLAY_INLINE_GRID: return GAL_DISPLAY_GRID;
    case GAL_DISPLAY_INLINE_TABLE: return GAL_DISPLAY_TABLE;
    case GAL_DISPLAY_INLINE_LIST_ITEM: return GAL_DISPLAY_LIST_ITEM;
    }
    return d;
}

static b32 gal_isflexgrid_(i32 d)
{
    return d == GAL_DISPLAY_FLEX || d == GAL_DISPLAY_INLINE_FLEX || d == GAL_DISPLAY_GRID || d == GAL_DISPLAY_INLINE_GRID;
}

// Borders snap like browsers: widths between 0 and 1 device pixel become
// one, others round down to whole device pixels.
static f32 gal_snapborder_(f32 w, f32 dpr)
{
    if (dpr <= 0) dpr = 1;
    if (w <= 0) return 0;
    f32 dw = w * dpr;
    if (dw < 1) return 1 / dpr;
    return (f32)gal_floor_(dw) / dpr;
}

static void gal_fixup_(gal_cc *c, b32 root, i32 parentdisplay, b32 pseudo)
{
    gal_cstyle *s = c->s;
    s->is_root = (u8)root;
    // borders: none and hidden have zero width
    for (i32 q = 0; q < 4; q++) {
        if (s->border_style[q] == GAL_BORDERSTYLE_NONE || s->border_style[q] == GAL_BORDERSTYLE_HIDDEN) s->border_width[q] = 0;
        else s->border_width[q] = gal_snapborder_(s->border_width[q], c->m->dpr);
    }
    // display: position and float blockify; flex and grid items too
    i32 d = s->display;
    if (s->position == GAL_POSITION_ABSOLUTE || s->position == GAL_POSITION_FIXED) s->float_ = GAL_FLOAT_NONE;
    if (s->float_ == GAL_FLOAT_INLINE_START) s->float_ = s->direction == GAL_DIRECTION_RTL ? GAL_FLOAT_RIGHT : GAL_FLOAT_LEFT;
    if (s->float_ == GAL_FLOAT_INLINE_END) s->float_ = s->direction == GAL_DIRECTION_RTL ? GAL_FLOAT_LEFT : GAL_FLOAT_RIGHT;
    if (s->clear == GAL_CLEAR_INLINE_START) s->clear = s->direction == GAL_DIRECTION_RTL ? GAL_CLEAR_RIGHT : GAL_CLEAR_LEFT;
    if (s->clear == GAL_CLEAR_INLINE_END) s->clear = s->direction == GAL_DIRECTION_RTL ? GAL_CLEAR_LEFT : GAL_CLEAR_RIGHT;
    if (d != GAL_DISPLAY_NONE) {
        b32 b = root || s->position == GAL_POSITION_ABSOLUTE || s->position == GAL_POSITION_FIXED ||
                s->float_ != GAL_FLOAT_NONE || (!pseudo && gal_isflexgrid_(parentdisplay));
        if (b && d < GAL_DISPLAY_CUSTOM) {
            i32 nd = gal_blockify_(d);
            if (root && nd == GAL_DISPLAY_CONTENTS) nd = GAL_DISPLAY_BLOCK;
            if (root && nd == GAL_DISPLAY_LIST_ITEM) nd = GAL_DISPLAY_BLOCK;
            s->blockified = (u8)(nd != d);
            s->display = (u8)nd;
        }
    }
    // overflow: visible and clip pair only with each other
    b32 vx = s->overflow_x == GAL_OVERFLOW_VISIBLE || s->overflow_x == GAL_OVERFLOW_CLIP;
    b32 vy = s->overflow_y == GAL_OVERFLOW_VISIBLE || s->overflow_y == GAL_OVERFLOW_CLIP;
    if (vx != vy) {
        if (vx) s->overflow_x = s->overflow_x == GAL_OVERFLOW_VISIBLE ? GAL_OVERFLOW_AUTO : GAL_OVERFLOW_HIDDEN;
        else s->overflow_y = s->overflow_y == GAL_OVERFLOW_VISIBLE ? GAL_OVERFLOW_AUTO : GAL_OVERFLOW_HIDDEN;
    }
    // line-height as a number follows the final font size
    if (s->line_height_isnum) s->line_height.px = s->line_height_num * s->font_size;
    // the font handle
    gal_cstyle const *p = c->parent;
    b32 same = !root && p->font_family == s->font_family && p->nfont_family == s->nfont_family &&
               p->font_weight == s->font_weight && p->font_style == s->font_style && p->font_stretch == s->font_stretch;
    if (same) s->font = p->font;
    else if (c->d->cx->host.font) {
        gal_fontreq fr;
        fr.families = s->font_family;
        fr.nfamilies = s->nfont_family;
        fr.weight = s->font_weight;
        fr.style = s->font_style;
        fr.stretch = s->font_stretch;
        s->font = c->d->cx->host.font(c->d->cx->host.ctx, &fr);
    }
    (void)gal_isinlinelevel_;
}
// ----------------------------------------------------------------------
// Style: sheets, the cascade, computing every element
// ----------------------------------------------------------------------

// The user-agent style sheet (HTML's rendering section, with the values
// Chromium uses where they differ). Physical properties throughout, as
// the logical ones map to them for horizontal-tb, ltr.
static char const gal_uacss_[] =
    "html, address, blockquote, body, center, dialog, div, figure, figcaption, footer, form,"
    " header, hr, legend, listing, main, p, plaintext, pre, search, xmp, article, aside,"
    " h1, h2, h3, h4, h5, h6, hgroup, nav, section, dir, dd, dl, dt, menu, ol, ul,"
    " details, summary, fieldset, optgroup, frameset, frame { display: block }\n"
    "area, base, basefont, datalist, head, link, meta, noembed, noframes, param, rp, script,"
    " style, template, title { display: none }\n"
    "[hidden]:not([hidden=until-found i]):not(embed) { display: none }\n"
    "embed[hidden] { display: inline; height: 0; width: 0 }\n"
    "input[type=hidden i] { display: none !important }\n"
    "body { margin: 8px }\n"
    "p, blockquote, figure, listing, plaintext, pre, xmp, dl, dir, menu, ol, ul"
    " { margin-top: 1em; margin-bottom: 1em }\n"
    "blockquote, figure { margin-left: 40px; margin-right: 40px }\n"
    "li { display: list-item; text-align: match-parent }\n"
    ":is(dir, dl, menu, ol, ul) :is(dir, dl, menu, ol, ul) { margin-top: 0; margin-bottom: 0 }\n"
    "dd { margin-left: 40px }\n"
    "dir, menu, ol, ul { padding-left: 40px }\n"
    "ol { list-style-type: decimal }\n"
    "dir, menu, ul { list-style-type: disc }\n"
    ":is(dir, menu, ol, ul) :is(dir, menu, ul) { list-style-type: circle }\n"
    ":is(dir, menu, ol, ul) :is(dir, menu, ol, ul) :is(dir, menu, ul) { list-style-type: square }\n"
    "table { display: table; box-sizing: border-box; border-spacing: 2px;"
    " border-collapse: separate; text-indent: initial; border-color: gray }\n"
    "caption { display: table-caption; text-align: center }\n"
    "colgroup { display: table-column-group } col { display: table-column }\n"
    "thead { display: table-header-group; vertical-align: middle; border-color: inherit }\n"
    "tbody { display: table-row-group; vertical-align: middle; border-color: inherit }\n"
    "tfoot { display: table-footer-group; vertical-align: middle; border-color: inherit }\n"
    "tr { display: table-row; vertical-align: inherit; border-color: inherit }\n"
    "td, th { display: table-cell; vertical-align: inherit; padding: 1px }\n"
    "th { font-weight: bold; text-align: -webkit-center }\n"
    "h1 { font-size: 2em; margin-top: 0.67em; margin-bottom: 0.67em; font-weight: bold }\n"
    "h2 { font-size: 1.5em; margin-top: 0.83em; margin-bottom: 0.83em; font-weight: bold }\n"
    "h3 { font-size: 1.17em; margin-top: 1em; margin-bottom: 1em; font-weight: bold }\n"
    "h4 { font-size: 1em; margin-top: 1.33em; margin-bottom: 1.33em; font-weight: bold }\n"
    "h5 { font-size: 0.83em; margin-top: 1.67em; margin-bottom: 1.67em; font-weight: bold }\n"
    "h6 { font-size: 0.67em; margin-top: 2.33em; margin-bottom: 2.33em; font-weight: bold }\n"
    "hr { color: gray; border-style: inset; border-width: 1px; margin: 0.5em auto; overflow: hidden }\n"
    "pre, listing, xmp, plaintext { font-family: monospace; white-space: pre }\n"
    "textarea { white-space: pre-wrap }\n"
    "b, strong { font-weight: bolder }\n"
    "i, cite, em, var, dfn, address { font-style: italic }\n"
    "code, kbd, samp, tt { font-family: monospace }\n"
    "big { font-size: larger } small { font-size: smaller }\n"
    "sub { vertical-align: sub; font-size: smaller }\n"
    "sup { vertical-align: super; font-size: smaller }\n"
    "center { text-align: -webkit-center }\n"
    "a:any-link { color: #0000ee }\n"
    "mark { background-color: yellow; color: black }\n"
    "ruby { display: ruby } rt { display: ruby-text }\n"
    "q::before { content: open-quote } q::after { content: close-quote }\n"
    "iframe { border: 2px inset }\n"
    "video { object-fit: contain }\n"
    "fieldset { margin-left: 2px; margin-right: 2px; padding: 0.35em 0.75em 0.625em;"
    " border: 2px groove ThreeDFace; min-width: min-content }\n"
    "legend { padding-left: 2px; padding-right: 2px }\n"
    "details > summary:first-of-type { display: list-item; list-style: disclosure-closed inside }\n"
    "details[open] > summary:first-of-type { list-style-type: disclosure-open }\n"
    "dialog:not([open]) { display: none }\n"
    "dialog { position: absolute; left: 0; right: 0; width: fit-content; height: fit-content;"
    " margin: auto; border: solid; padding: 1em; background-color: Canvas; color: CanvasText }\n"
    "input, select, button, textarea, meter, progress { display: inline-block }\n"
    "button { padding: 1px 6px; border: 2px outset ButtonBorder; text-align: center }\n"
    "input { padding: 1px 2px; border: 2px inset }\n"
    "select { border: 1px solid }\n"
    "textarea { padding: 2px; border: 1px solid }\n"
    "option { display: block; padding: 0 2px 1px; white-space: nowrap }\n"
    "img, video, canvas, iframe, embed, object, svg { overflow: clip }\n"
    "slot { display: contents }\n"
    "::marker { unicode-bidi: isolate; white-space: pre; text-transform: none }\n";

// A condition on rules (@media, @supports and the like), evaluated per
// gal_style call; conditions nest through parent.
enum { GAL_COND_MEDIA, GAL_COND_FIXED };
typedef struct {
    i32 parent;
    u8  kind;
    u8  value;           // GAL_COND_FIXED: the result
    gal_ctoks const *ts;
    i32 beg, end;        // the media query list
} gal_cond;

// A cascade layer: a tree of names, in order of first appearance.
typedef struct {
    i32 parent;
    gal_str name;        // last component (empty: anonymous)
    i32 rank;            // computed: lower ranks lose (for normal declarations)
} gal_layer;

typedef struct {
    gal_sels const *S;
    i32 list;
    gal_decl *d; i32 nd;
    i32 cond;
    i32 layer;
    u8  origin;
    u8  hasimp, hasnorm;
    u8  pad;
    gal_str src;         // sheet URL (diagnostics)
} gal_rule;

// Rules compiled from a set of sheets: the context's UA sheet, or a
// document's sheets.
typedef struct gal_ruleset_ {
    gal_sels   S;
    gal_rule  *r;  i32 nr, cr;
    gal_cond  *c;  i32 nc, cc;
    gal_layer *l;  i32 nl, cl;
} gal_ruleset;

// A style sheet of a document, before compiling.
typedef struct {
    gal_str css, url;
    gal_str media;       // a media attribute (<style media>, <link media>), or null
    u8 origin;
    i32 depth;           // @import depth
    i32 cond;            // condition the import was under
    i32 layer;           // layer the import was put in
} gal_sheetsrc;

// ---- media queries ----

typedef struct {
    gal_media const *m;
    gal_ctoks const *ts;
    i32 depth;
} gal_mq;

// A value in a media feature: a length (px), a number, a ratio, a
// resolution (dppx) or an identifier. Returns its kind: 1 number/length,
// 2 ident, 0 invalid. Advances *i.
static i32 gal_mqval_(gal_mq *q, i32 *i, i32 end, f64 *v, gal_str *id)
{
    gal_ctok const *T = q->ts->t;
    while (*i < end && T[*i].type == GAL_T_WS) (*i)++;
    if (*i >= end) return 0;
    gal_ctok const *k = &T[*i];
    if (k->type == GAL_T_IDENT) { *id = k->s; (*i)++; return 2; }
    if (k->type == GAL_T_NUMBER) {
        *v = k->num;
        (*i)++;
        // a ratio: n / m
        i32 j = *i;
        while (j < end && T[j].type == GAL_T_WS) j++;
        if (j < end && gal_vdelim_(&T[j], '/')) {
            j++;
            while (j < end && T[j].type == GAL_T_WS) j++;
            if (j < end && T[j].type == GAL_T_NUMBER) {
                *v = T[j].num ? *v / T[j].num : 0;
                *i = j + 1;
            }
        }
        return 1;
    }
    if (k->type == GAL_T_DIMENSION) {
        i32 u = gal_unitfind_(k->s);
        if (u < 0) return 0;
        f64 x = k->num;
        if (gal_units_[u].type == GAL_TY_LENGTH) {
            f64 fs = q->m->font_size > 0 ? q->m->font_size : 16;
            if (u == GAL_U_EM || u == GAL_U_REM) x *= fs;
            else if (u == GAL_U_EX || u == GAL_U_CH) x *= fs * 0.5;
            else if (gal_units_[u].rel == GAL_REL_VW) x *= q->m->width / 100;
            else if (gal_units_[u].rel == GAL_REL_VH) x *= q->m->height / 100;
            else x = gal_tocanon_(x, u, 0);
        } else x = gal_tocanon_(x, u, 0);
        *v = x;
        (*i)++;
        return 1;
    }
    return 0;
}

// Evaluate a feature's value against a comparison: op 0 '=', 1 '<', 2
// '<=', 3 '>', 4 '>='.
static b32 gal_mqcmp_(f64 a, i32 op, f64 b)
{
    f64 eps = 1e-9;
    switch (op) {
    case 0: return a > b - eps && a < b + eps;
    case 1: return a < b - eps;
    case 2: return a <= b + eps;
    case 3: return a > b + eps;
    case 4: return a >= b - eps;
    }
    return 0;
}

// The numeric value of a feature (and whether it is one).
static b32 gal_mqfeature_(gal_mq *q, gal_str name, f64 *v, gal_str *idv, b32 *isid)
{
    gal_media const *m = q->m;
    *isid = 0;
    if (gal_strieq_(name, S("width")) || gal_strieq_(name, S("device-width"))) { *v = m->width; return 1; }
    if (gal_strieq_(name, S("height")) || gal_strieq_(name, S("device-height"))) { *v = m->height; return 1; }
    if (gal_strieq_(name, S("aspect-ratio")) || gal_strieq_(name, S("device-aspect-ratio"))) { *v = m->height ? m->width / m->height : 0; return 1; }
    if (gal_strieq_(name, S("resolution"))) { *v = m->dpr > 0 ? m->dpr : 1; return 1; }
    if (gal_strieq_(name, S("-webkit-device-pixel-ratio"))) { *v = m->dpr > 0 ? m->dpr : 1; return 1; }
    if (gal_strieq_(name, S("color"))) { *v = m->color; return 1; }
    if (gal_strieq_(name, S("monochrome"))) { *v = m->color ? 0 : 1; return 1; }
    if (gal_strieq_(name, S("color-index")) || gal_strieq_(name, S("grid"))) { *v = 0; return 1; }
    *isid = 1;
    if (gal_strieq_(name, S("orientation"))) { *idv = m->height >= m->width ? S("portrait") : S("landscape"); return 1; }
    if (gal_strieq_(name, S("prefers-color-scheme"))) { *idv = m->dark ? S("dark") : S("light"); return 1; }
    if (gal_strieq_(name, S("prefers-reduced-motion"))) { *idv = m->reduced_motion ? S("reduce") : S("no-preference"); return 1; }
    if (gal_strieq_(name, S("hover")) || gal_strieq_(name, S("any-hover"))) { *idv = m->hover ? S("hover") : S("none"); return 1; }
    if (gal_strieq_(name, S("pointer")) || gal_strieq_(name, S("any-pointer"))) {
        *idv = m->pointer == 2 ? S("fine") : m->pointer == 1 ? S("coarse") : S("none");
        return 1;
    }
    if (gal_strieq_(name, S("scripting"))) { *idv = S("none"); return 1; }
    if (gal_strieq_(name, S("update"))) { *idv = m->type == GAL_MEDIA_PRINT ? S("none") : S("fast"); return 1; }
    if (gal_strieq_(name, S("display-mode"))) { *idv = S("browser"); return 1; }
    if (gal_strieq_(name, S("forced-colors")) || gal_strieq_(name, S("inverted-colors"))) { *idv = S("none"); return 1; }
    if (gal_strieq_(name, S("prefers-contrast")) || gal_strieq_(name, S("prefers-reduced-transparency")) ||
        gal_strieq_(name, S("prefers-reduced-data"))) { *idv = S("no-preference"); return 1; }
    if (gal_strieq_(name, S("dynamic-range")) || gal_strieq_(name, S("video-dynamic-range"))) { *idv = S("standard"); return 1; }
    if (gal_strieq_(name, S("color-gamut"))) { *idv = S("srgb"); return 1; }
    if (gal_strieq_(name, S("overflow-block"))) { *idv = m->type == GAL_MEDIA_PRINT ? S("paged") : S("scroll"); return 1; }
    if (gal_strieq_(name, S("overflow-inline"))) { *idv = S("scroll"); return 1; }
    return 0;
}

// A comparison operator token at *i: returns its op (see gal_mqcmp_), -1.
static i32 gal_mqop_(gal_ctok const *T, i32 *i, i32 end)
{
    while (*i < end && T[*i].type == GAL_T_WS) (*i)++;
    if (*i >= end || T[*i].type != GAL_T_DELIM) return -1;
    char c = T[*i].s.data[0];
    if (c != '<' && c != '>' && c != '=') return -1;
    (*i)++;
    if (c == '=') return 0;
    if (*i < end && gal_vdelim_(&T[*i], '=')) { (*i)++; return c == '<' ? 2 : 4; }
    return c == '<' ? 1 : 3;
}

static i32 gal_mqflip_(i32 op) { return op == 1 ? 3 : op == 2 ? 4 : op == 3 ? 1 : op == 4 ? 2 : 0; }

// One feature in parens: [beg, end) is the inside. 1 true, 0 false
// (unknown features are false).
static b32 gal_mqparen_(gal_mq *q, i32 beg, i32 end)
{
    gal_ctok const *T = q->ts->t;
    i32 i = beg;
    while (i < end && T[i].type == GAL_T_WS) i++;
    if (i >= end) return 0;
    // (feature), (feature: value), (min-/max-feature: value)
    if (T[i].type == GAL_T_IDENT) {
        i32 j = i + 1;
        while (j < end && T[j].type == GAL_T_WS) j++;
        if (j >= end || T[j].type == GAL_T_COLON) {
            gal_str name = T[i].s;
            i32 mm = 0;
            if (name.len > 4 && gal_strieq_((gal_str){name.data, 4}, S("min-"))) { mm = 4; name.data += 4; name.len -= 4; }
            else if (name.len > 4 && gal_strieq_((gal_str){name.data, 4}, S("max-"))) { mm = 2; name.data += 4; name.len -= 4; }
            f64 fv;
            gal_str fid = {0, 0};
            b32 isid;
            if (!gal_mqfeature_(q, name, &fv, &fid, &isid)) return 0;
            if (j >= end) {   // boolean context
                if (mm) return 0;
                if (isid) return !gal_strieq_(fid, S("none")) && !gal_strieq_(fid, S("no-preference"));
                return fv != 0;
            }
            j++;
            f64 v;
            gal_str id = {0, 0};
            i32 k = gal_mqval_(q, &j, end, &v, &id);
            while (j < end && T[j].type == GAL_T_WS) j++;
            if (!k || j < end) return 0;
            if (isid) return k == 2 && !mm && gal_strieq_(fid, id);
            if (k != 1) return 0;
            return gal_mqcmp_(fv, mm == 4 ? 4 : mm == 2 ? 2 : 0, v);
        }
    }
    // range forms: (feature op value), (value op feature), (v op feature op v)
    {
        i32 j = i;
        f64 a = 0, b = 0;
        gal_str ida = {0, 0}, idb = {0, 0};
        i32 ka = gal_mqval_(q, &j, end, &a, &ida);
        i32 op1 = gal_mqop_(T, &j, end);
        if (!ka || op1 < 0) return 0;
        i32 kb = gal_mqval_(q, &j, end, &b, &idb);
        if (!kb) return 0;
        f64 fv;
        gal_str fid;
        b32 isid;
        while (j < end && T[j].type == GAL_T_WS) j++;
        if (j >= end) {
            if (ka == 2 && kb == 1) {
                if (!gal_mqfeature_(q, ida, &fv, &fid, &isid) || isid) return 0;
                return gal_mqcmp_(fv, op1, b);
            }
            if (ka == 1 && kb == 2) {
                if (!gal_mqfeature_(q, idb, &fv, &fid, &isid) || isid) return 0;
                return gal_mqcmp_(fv, gal_mqflip_(op1), a);
            }
            return 0;
        }
        i32 op2 = gal_mqop_(T, &j, end);
        f64 c;
        gal_str idc;
        i32 kc = gal_mqval_(q, &j, end, &c, &idc);
        while (j < end && T[j].type == GAL_T_WS) j++;
        if (op2 < 0 || kc != 1 || ka != 1 || kb != 2 || j < end) return 0;
        if (!gal_mqfeature_(q, idb, &fv, &fid, &isid) || isid) return 0;
        return gal_mqcmp_(a, op1, fv) && gal_mqcmp_(fv, op2, c);
    }
}

// A condition: [not] (x) [and|or (x)]*, with nesting; [beg, end).
static b32 gal_mqcond_(gal_mq *q, i32 beg, i32 end, b32 *ok)
{
    gal_ctok const *T = q->ts->t;
    if (++q->depth > GAL_MAX_CSS_DEPTH) { *ok = 0; return 0; }
    i32 i = beg;
    while (i < end && T[i].type == GAL_T_WS) i++;
    b32 neg = 0;
    if (i < end && gal_vident_(&T[i], "not")) { neg = 1; i++; }
    b32 result = 0, first = 1;
    i32 mode = 0;   // 1 and, 2 or
    for (;;) {
        while (i < end && T[i].type == GAL_T_WS) i++;
        if (i >= end) break;
        if (!first) {
            i32 m = gal_vident_(&T[i], "and") ? 1 : gal_vident_(&T[i], "or") ? 2 : 0;
            if (!m || (mode && m != mode)) { *ok = 0; break; }
            mode = m;
            i++;
            while (i < end && T[i].type == GAL_T_WS) i++;
            if (i >= end) { *ok = 0; break; }
        }
        b32 v;
        if (T[i].type == GAL_T_LPAREN) {
            i32 close = T[i].match < end ? T[i].match : end;
            // a nested condition, or a feature
            i32 j = i + 1;
            while (j < close && T[j].type == GAL_T_WS) j++;
            if (j < close && (T[j].type == GAL_T_LPAREN || gal_vident_(&T[j], "not"))) v = gal_mqcond_(q, i + 1, close, ok);
            else v = gal_mqparen_(q, i + 1, close);
            i = close + 1;
        } else if (T[i].type == GAL_T_FUNCTION) {
            v = 0;   // general enclosed: false
            i = (T[i].match < end ? T[i].match : end) + 1;
        } else { *ok = 0; break; }
        if (first) result = v;
        else if (mode == 1) result = result && v;
        else result = result || v;
        first = 0;
        if (neg) { neg = 0; result = !result; if (i < end) { /* not applies to one term */ } }
    }
    q->depth--;
    return result;
}

// A media query list [beg, end). Empty lists are true.
static b32 gal_mqlist_(gal_mq *q, i32 beg, i32 end)
{
    gal_ctok const *T = q->ts->t;
    i32 i = beg;
    while (i < end && T[i].type == GAL_T_WS) i++;
    if (i >= end) return 1;
    for (;;) {
        i32 j = i;
        while (j < end && T[j].type != GAL_T_COMMA) j = gal_cnext_(q->ts, j, end);
        // one query [i, j)
        b32 ok = 1, v = 0;
        i32 k = i;
        while (k < j && T[k].type == GAL_T_WS) k++;
        b32 neg = 0;
        if (k < j && T[k].type == GAL_T_IDENT && !gal_vident_(&T[k], "not") ? 0 : 0) {}
        // [not|only]? type [and cond]?
        i32 k2 = k;
        if (k2 < j && (gal_vident_(&T[k2], "not") || gal_vident_(&T[k2], "only"))) {
            i32 k3 = k2 + 1;
            while (k3 < j && T[k3].type == GAL_T_WS) k3++;
            if (k3 < j && T[k3].type == GAL_T_IDENT) { neg = gal_vident_(&T[k2], "not"); k2 = k3; }
        }
        if (k2 < j && T[k2].type == GAL_T_IDENT && !gal_vident_(&T[k2], "not")) {
            gal_str ty = T[k2].s;
            b32 tv = gal_strieq_(ty, S("all")) ||
                     (gal_strieq_(ty, S("screen")) && q->m->type == GAL_MEDIA_SCREEN) ||
                     (gal_strieq_(ty, S("print")) && q->m->type == GAL_MEDIA_PRINT);
            if (gal_strieq_(ty, S("and")) || gal_strieq_(ty, S("or")) || gal_strieq_(ty, S("only"))) ok = 0;
            k2++;
            while (k2 < j && T[k2].type == GAL_T_WS) k2++;
            v = tv;
            if (k2 < j) {
                if (!gal_vident_(&T[k2], "and")) ok = 0;
                else {
                    b32 c = gal_mqcond_(q, k2 + 1, j, &ok);
                    v = v && c;
                }
            }
            if (neg) v = !v;
        } else {
            v = gal_mqcond_(q, k, j, &ok);
        }
        if (ok && v) return 1;
        if (j >= end) break;
        i = j + 1;
    }
    return 0;
}

// ---- @supports ----

static b32 gal_supports_(gal_t *t, gal_ctx *cx, gal_doc *d, gal_ctoks const *ts, i32 beg, i32 end, i32 depth)
{
    gal_ctok const *T = ts->t;
    if (depth > GAL_MAX_CSS_DEPTH) return 0;
    i32 i = beg;
    while (i < end && T[i].type == GAL_T_WS) i++;
    b32 neg = 0;
    if (i < end && gal_vident_(&T[i], "not")) { neg = 1; i++; }
    b32 result = 0, first = 1;
    i32 mode = 0;
    for (;;) {
        while (i < end && T[i].type == GAL_T_WS) i++;
        if (i >= end) break;
        if (!first) {
            i32 m = gal_vident_(&T[i], "and") ? 1 : gal_vident_(&T[i], "or") ? 2 : 0;
            if (!m || (mode && m != mode)) return 0;
            mode = m;
            i++;
            while (i < end && T[i].type == GAL_T_WS) i++;
        }
        if (i >= end) return 0;
        b32 v = 0;
        if (T[i].type == GAL_T_LPAREN) {
            i32 close = T[i].match < end ? T[i].match : end;
            i32 j = i + 1;
            while (j < close && T[j].type == GAL_T_WS) j++;
            if (j < close && (T[j].type == GAL_T_LPAREN || gal_vident_(&T[j], "not"))) {
                v = gal_supports_(t, cx, d, ts, i + 1, close, depth + 1);
            } else {
                // a declaration: does it parse?
                gal_cssnode *nodes;
                gal_cpar p;
                gal_zero_(&p, (iz)sizeof(p));
                p.t = t;
                p.ts = ts;
                gal_cparse_(&p, i + 1, close, GAL_CP_DECL);
                nodes = p.v;
                if (p.n == 1 && nodes[0].kind == GAL_CN_DECL) {
                    gal_declv o = {0, 0, 0};
                    v = gal_parsedecl_(t, cx, ts, &nodes[0], &o);
                }
            }
            i = close + 1;
        } else if (T[i].type == GAL_T_FUNCTION) {
            i32 close = T[i].match < end ? T[i].match : end;
            if (gal_strieq_(T[i].s, S("selector"))) {
                gal_sels S;
                gal_zero_(&S, (iz)sizeof(S));
                gal_spar sp;
                gal_zero_(&sp, (iz)sizeof(sp));
                sp.t = t;
                sp.cx = cx;
                sp.d = d;
                sp.ts = ts;
                sp.S = &S;
                v = gal_sellist_(&sp, i + 1, close, 0, 0) >= 0;
            }
            i = close + 1;
        } else return 0;
        if (neg) { v = !v; neg = 0; }
        if (first) result = v;
        else if (mode == 1) result = result && v;
        else result = result || v;
        first = 0;
    }
    return result;
}

// ---- compiling sheets into rules ----

typedef struct {
    gal_t *t;
    gal_ctx *cx;
    gal_doc *d;          // null for the context's UA sheet
    gal_ruleset *R;
    gal_sheetsrc *src; i32 nsrc, csrc;   // sheets still to load (imports)
    i32 nsheets;
    gal_media const *m;
} gal_comp;

// The layer named by tokens (a.b.c) under parent; made if new.
static i32 gal_layerget_(gal_comp *C, i32 parent, gal_ctoks const *ts, i32 beg, i32 end)
{
    gal_ruleset *R = C->R;
    if (!R->nl) {
        gal_layer *root = PUSH(C->t, R->l, R->nl, R->cl);
        root->parent = -1;
    }
    i32 cur = parent;
    i32 i = beg;
    for (;;) {
        while (i < end && ts->t[i].type == GAL_T_WS) i++;
        if (i >= end || ts->t[i].type != GAL_T_IDENT) return cur;
        gal_str name = ts->t[i].s;
        i32 found = -1;
        for (i32 q = 1; q < R->nl && found < 0; q++) {
            if (R->l[q].parent == cur && R->l[q].name.len && gal_streq_(R->l[q].name, name)) found = q;
        }
        if (found < 0) {
            gal_layer *l = PUSH(C->t, R->l, R->nl, R->cl);
            l->parent = cur;
            l->name = name;
            found = R->nl - 1;
        }
        cur = found;
        i++;
        if (i < end && gal_vdelim_(&ts->t[i], '.')) i++;
        else return cur;
    }
}

static i32 gal_condnew_(gal_comp *C, i32 parent, i32 kind, b32 value, gal_ctoks const *ts, i32 beg, i32 end)
{
    gal_cond *c = PUSH(C->t, C->R->c, C->R->nc, C->R->cc);
    c->parent = parent;
    c->kind = (u8)kind;
    c->value = (u8)value;
    c->ts = ts;
    c->beg = beg;
    c->end = end;
    return C->R->nc - 1;
}

// A style rule: selectors from the prelude, declarations from the block.
static void gal_comprule_(gal_comp *C, gal_ctoks const *ts, gal_cssnode const *n, i32 cond, i32 layer,
                          u8 origin, gal_str url)
{
    gal_spar sp;
    gal_zero_(&sp, (iz)sizeof(sp));
    sp.t = C->t;
    sp.cx = C->cx;
    sp.d = C->d;
    sp.ts = ts;
    sp.S = &C->R->S;
    i32 list = gal_sellist_(&sp, n->pre, n->pre + n->npre, 0, 0);
    if (list < 0) {
        gal_diag_(C->t, GAL_D_SELECTOR, gal_tokstext_(ts, n->pre, n->pre + n->npre), url, ts->t[n->pre].pos);
        return;
    }
    gal_cpar p;
    gal_zero_(&p, (iz)sizeof(p));
    p.t = C->t;
    p.ts = ts;
    gal_cparse_(&p, n->blk, n->blk + n->nblk, GAL_CP_BLOCK);
    gal_declv o = {0, 0, 0};
    for (i32 q = 0; q < p.n; q++) {
        if (p.v[q].kind != GAL_CN_DECL) continue;   // nested rules are not supported yet
        if (!gal_parsedecl_(C->t, C->cx, ts, &p.v[q], &o)) {
            gal_diag_(C->t, GAL_D_DECL, p.v[q].name, url, ts->t[p.v[q].pre > 0 ? p.v[q].pre - 1 : 0].pos);
        }
    }
    if (!o.n) return;
    gal_rule *r = PUSH(C->t, C->R->r, C->R->nr, C->R->cr);
    r->S = &C->R->S;
    r->list = list;
    r->d = o.v;
    r->nd = o.n;
    r->cond = cond;
    r->layer = layer;
    r->origin = origin;
    r->src = url;
    for (i32 q = 0; q < o.n; q++) { if (o.v[q].imp) r->hasimp = 1; else r->hasnorm = 1; }
}

static void gal_ext_atrule_(gal_comp *C, gal_ctoks const *ts, gal_cssnode const *n);

// Walk a sheet's rules with an explicit stack of nested blocks.
typedef struct { gal_cssnode *v; i32 n, i; i32 cond, layer; } gal_cframe;

static void gal_compsheet_(gal_comp *C, gal_sheetsrc const *src)
{
    gal_t *t = C->t;
    gal_ctoks *ts = gal_ctokenize_(t, src->css, 0);
    i32 cond0 = src->cond;
    if (src->media.data) {
        gal_ctoks *mts = gal_ctokenize_(t, src->media, 0);
        cond0 = gal_condnew_(C, cond0, GAL_COND_MEDIA, 0, mts, 0, mts->n - 1);
    }
    gal_cpar p;
    gal_zero_(&p, (iz)sizeof(p));
    p.t = t;
    p.ts = ts;
    gal_cparse_(&p, 0, ts->n - 1, GAL_CP_STYLESHEET);
    gal_cframe stack[GAL_MAX_CSS_DEPTH];
    i32 sp = 0;
    stack[0].v = p.v; stack[0].n = p.n; stack[0].i = 0;
    stack[0].cond = cond0; stack[0].layer = src->layer;
    b32 importsok = 1;
    while (sp >= 0) {
        gal_cframe *f = &stack[sp];
        if (f->i >= f->n) { sp--; continue; }
        gal_cssnode *n = &f->v[f->i++];
        if (n->kind == GAL_CN_QUALIFIED) {
            importsok = 0;
            gal_comprule_(C, ts, n, f->cond, f->layer, src->origin, src->url);
            continue;
        }
        if (n->kind != GAL_CN_AT) continue;
        gal_str name = n->name;
        i32 pb = n->pre, pe = n->pre + n->npre;
        b32 nest = 0;
        i32 cond = f->cond, layer = f->layer;
        if (gal_strieq_(name, S("import"))) {
            if (!importsok || n->hasblock || !C->d) continue;
            // url or string, then layer, supports(), media
            i32 i = pb;
            while (i < pe && ts->t[i].type == GAL_T_WS) i++;
            gal_str url = {0, 0};
            if (i < pe && (ts->t[i].type == GAL_T_STRING || ts->t[i].type == GAL_T_URL)) url = ts->t[i].s;
            else if (i < pe && gal_isfn_(&ts->t[i], S("url"))) {
                i32 j = i + 1;
                while (j < ts->t[i].match && ts->t[j].type == GAL_T_WS) j++;
                if (j < ts->t[i].match && ts->t[j].type == GAL_T_STRING) url = ts->t[j].s;
                i = ts->t[i].match;
            } else continue;
            i++;
            while (i < pe && ts->t[i].type == GAL_T_WS) i++;
            i32 ilayer = layer;
            if (i < pe && gal_vident_(&ts->t[i], "layer")) {
                gal_layer *anon;
                if (!C->R->nl) gal_layerget_(C, 0, ts, 0, 0);
                anon = PUSH(t, C->R->l, C->R->nl, C->R->cl);
                anon->parent = layer;
                ilayer = C->R->nl - 1;
                i++;
            } else if (i < pe && gal_isfn_(&ts->t[i], S("layer"))) {
                if (!C->R->nl) gal_layerget_(C, 0, ts, 0, 0);
                ilayer = gal_layerget_(C, layer, ts, i + 1, ts->t[i].match);
                i = ts->t[i].match + 1;
            }
            while (i < pe && ts->t[i].type == GAL_T_WS) i++;
            i32 icond = cond;
            if (i < pe && gal_isfn_(&ts->t[i], S("supports"))) {
                b32 ok = gal_supports_(t, C->cx, C->d, ts, i + 1, ts->t[i].match, 0);
                icond = gal_condnew_(C, icond, GAL_COND_FIXED, ok, 0, 0, 0);
                i = ts->t[i].match + 1;
            }
            if (i < pe) icond = gal_condnew_(C, icond, GAL_COND_MEDIA, 0, ts, i, pe);
            if (src->depth + 1 > GAL_MAX_IMPORT_DEPTH || C->nsheets >= GAL_MAX_SHEETS) {
                gal_limit_(t, S("@import depth or sheet count"));
                continue;
            }
            gal_str body;
            gal_host const *h = &C->cx->host;
            if (!h->fetch || !h->fetch(h->ctx, src->url, url, C->d->arena, &body)) {
                gal_diag_(t, GAL_D_LOAD, url, src->url, ts->t[pb].pos);
                continue;
            }
            C->nsheets++;
            gal_sheetsrc in;
            gal_zero_(&in, (iz)sizeof(in));
            in.css = body;
            in.url = url;
            in.origin = src->origin;
            in.depth = src->depth + 1;
            in.cond = icond;
            in.layer = ilayer;
            // imported rules come before the rest of this sheet: compile now
            gal_compsheet_(C, &in);
            continue;
        }
        if (gal_strieq_(name, S("charset")) || gal_strieq_(name, S("namespace"))) continue;
        if (gal_strieq_(name, S("layer"))) {
            if (!C->R->nl) gal_layerget_(C, 0, ts, 0, 0);
            if (!n->hasblock) {
                // statement: declare each name in order
                i32 i = pb;
                for (;;) {
                    i32 j = i;
                    while (j < pe && ts->t[j].type != GAL_T_COMMA) j++;
                    gal_layerget_(C, layer, ts, i, j);
                    if (j >= pe) break;
                    i = j + 1;
                }
                continue;
            }
            i32 i = pb;
            while (i < pe && ts->t[i].type == GAL_T_WS) i++;
            if (i < pe) layer = gal_layerget_(C, layer, ts, pb, pe);
            else {
                gal_layer *anon = PUSH(t, C->R->l, C->R->nl, C->R->cl);
                anon->parent = layer;
                layer = C->R->nl - 1;
            }
            nest = 1;
        } else if (gal_strieq_(name, S("media"))) {
            importsok = 0;
            if (!n->hasblock) continue;
            cond = gal_condnew_(C, cond, GAL_COND_MEDIA, 0, ts, pb, pe);
            nest = 1;
        } else if (gal_strieq_(name, S("supports"))) {
            importsok = 0;
            if (!n->hasblock) continue;
            b32 ok = gal_supports_(t, C->cx, C->d, ts, pb, pe, 0);
            cond = gal_condnew_(C, cond, GAL_COND_FIXED, ok, 0, 0, 0);
            nest = 1;
        } else if (gal_strieq_(name, S("container")) || gal_strieq_(name, S("scope")) ||
                   gal_strieq_(name, S("starting-style"))) {
            // container queries need layout; @scope and @starting-style
            // are not supported: their rules never apply
            importsok = 0;
            continue;
        } else {
            importsok = 0;
            gal_ext_atrule_(C, ts, n);
            continue;
        }
        if (nest) {
            importsok = 0;
            if (sp + 1 >= GAL_MAX_CSS_DEPTH) { gal_limit_(t, S("CSS nesting depth")); continue; }
            gal_cpar q;
            gal_zero_(&q, (iz)sizeof(q));
            q.t = t;
            q.ts = ts;
            gal_cparse_(&q, n->blk, n->blk + n->nblk, GAL_CP_RULES);
            sp++;
            stack[sp].v = q.v; stack[sp].n = q.n; stack[sp].i = 0;
            stack[sp].cond = cond; stack[sp].layer = layer;
        }
    }
}

// Layer ranks: a post-order walk of the layer tree, so sublayers come
// before their parent's own rules and the unlayered root ranks highest.
static void gal_layerranks_(gal_t *t, gal_ruleset *R)
{
    if (!R->nl) {
        gal_layer *root = PUSH(t, R->l, R->nl, R->cl);
        root->parent = -1;
    }
    i32 n = R->nl, rank = 0;
    // children lists in order of creation
    i32 *first = NEW(t, n, i32), *next = NEW(t, n, i32), *last = NEW(t, n, i32);
    for (i32 q = 0; q < n; q++) first[q] = next[q] = last[q] = -1;
    for (i32 q = 1; q < n; q++) {
        i32 p = R->l[q].parent;
        if (p < 0) p = 0;
        if (last[p] < 0) first[p] = q; else next[last[p]] = q;
        last[p] = q;
    }
    // iterative post-order
    i32 *stack = NEW(t, n + 1, i32), *it = NEW(t, n, i32);
    i32 sp = 0;
    stack[0] = 0;
    for (i32 q = 0; q < n; q++) it[q] = first[q];
    while (sp >= 0) {
        i32 x = stack[sp];
        if (it[x] >= 0) {
            i32 c = it[x];
            it[x] = next[c];
            stack[++sp] = c;
            continue;
        }
        R->l[x].rank = rank++;
        sp--;
    }
}

static void gal_ext_atrule_(gal_comp *C, gal_ctoks const *ts, gal_cssnode const *n);

// ---- the cascade ----

// Rule entries in the index: one per complex selector.
typedef struct {
    i32 rule;
    i32 complex;    // in the rule's sels
    u32 spec;
} gal_rentry;

typedef struct {
    gal_rentry *e; i32 ne;
    // CSR buckets by atom: ids, classes, names; and the rest
    i32 *idb, *clb, *tgb;   // offsets (natoms + 1)
    gal_rentry *ide, *cle, *tge, *uni;
    i32 nuni;
    i32 natoms;
} gal_rindex;

// The rules of a style computation: UA rules then the document's, with
// their conditions evaluated for the media.
typedef struct {
    gal_rule *r; i32 nr;
    u8 *active;
    i32 *layerrank; i32 maxrank;   // per rule
    gal_rindex ix;
} gal_rules;

static b32 gal_condeval_(gal_t *t, gal_ruleset const *R, i32 c, gal_media const *m, u8 *memo)
{
    // memo: 0 unknown, 1 false, 2 true; conditions are evaluated parent
    // first by index order (parents always have lower indices)
    (void)t;
    if (c < 0) return 1;
    if (memo[c]) return memo[c] == 2;
    gal_cond const *k = &R->c[c];
    b32 v = k->parent >= 0 ? gal_condeval_(t, R, k->parent, m, memo) : 1;
    if (v) {
        if (k->kind == GAL_COND_FIXED) v = k->value;
        else {
            gal_mq q;
            q.m = m;
            q.ts = k->ts;
            q.depth = 0;
            v = gal_mqlist_(&q, k->beg, k->end);
        }
    }
    memo[c] = (u8)(v ? 2 : 1);
    return v;
}

// The rightmost compound's bucket key: 0 id, 1 class, 2 name, 3 none.
static i32 gal_rkey_(gal_sels const *S, gal_complex const *c, gal_atom *key)
{
    i32 best = 3;
    for (i32 q = 0; q < c->n; q++) {
        gal_simple const *s = &S->s[c->first + q];
        if (s->kind == GAL_SS_COMB) break;
        if (s->kind == GAL_SS_ID && s->name) { *key = s->name; return 0; }
        if (s->kind == GAL_SS_CLASS && s->name && best > 1) { *key = s->name; best = 1; }
        if (s->kind == GAL_SS_TYPE && s->lname && s->lname == s->name && !s->ns && best > 2) { *key = s->lname; best = 2; }
    }
    return best;
}

static void gal_buildindex_(gal_t *t, gal_doc *d, gal_rules *RS)
{
    gal_rindex *X = &RS->ix;
    i32 natoms = d->x->atoms.base + d->x->atoms.n + 1;
    X->natoms = natoms;
    X->idb = NEW(t, natoms + 1, i32);
    X->clb = NEW(t, natoms + 1, i32);
    X->tgb = NEW(t, natoms + 1, i32);
    // count
    i32 nid = 0, ncl = 0, ntg = 0, nun = 0;
    for (i32 pass = 0; pass < 2; pass++) {
        if (pass) {
            // offsets
            i32 a = 0, b = 0, c = 0;
            for (i32 q = 0; q <= natoms; q++) {
                i32 x = X->idb[q]; X->idb[q] = a; a += x;
                x = X->clb[q]; X->clb[q] = b; b += x;
                x = X->tgb[q]; X->tgb[q] = c; c += x;
            }
            X->ide = NEW(t, nid + 1, gal_rentry);
            X->cle = NEW(t, ncl + 1, gal_rentry);
            X->tge = NEW(t, ntg + 1, gal_rentry);
            X->uni = NEW(t, nun + 1, gal_rentry);
        }
        for (i32 r = 0; r < RS->nr; r++) {
            if (!RS->active[r]) continue;
            gal_rule const *R = &RS->r[r];
            gal_sellist L = R->S->lists[R->list];
            for (i32 k = 0; k < L.n; k++) {
                gal_complex const *c = &R->S->c[L.first + k];
                gal_atom key = 0;
                i32 kind = gal_rkey_(R->S, c, &key);
                if (key >= natoms) kind = 3;
                gal_rentry e = {r, L.first + k, c->spec};
                if (!pass) {
                    if (kind == 0) { X->idb[key]++; nid++; }
                    else if (kind == 1) { X->clb[key]++; ncl++; }
                    else if (kind == 2) { X->tgb[key]++; ntg++; }
                    else nun++;
                } else {
                    if (kind == 0) X->ide[X->idb[key]++] = e;
                    else if (kind == 1) X->cle[X->clb[key]++] = e;
                    else if (kind == 2) X->tge[X->tgb[key]++] = e;
                    else X->uni[X->nuni++] = e;
                }
            }
        }
    }
    // the fill pass advanced each offset to its bucket's end: shift back
    for (i32 q = natoms; q > 0; q--) { X->idb[q] = X->idb[q-1]; X->clb[q] = X->clb[q-1]; X->tgb[q] = X->tgb[q-1]; }
    X->idb[0] = X->clb[0] = X->tgb[0] = 0;
}

// A matched rule for an element: its cascade key and the rule.
typedef struct { u64 key; i32 rule; u8 imp; u8 pseudo; } gal_match;

// The cascade key: origin and importance level, layer, style attribute,
// specificity, and order.
static u64 gal_cascadekey_(gal_rules const *RS, i32 rule, u32 spec, b32 imp, b32 styleattr)
{
    gal_rule const *R = &RS->r[rule];
    u64 level;
    if (!imp) level = R->origin;                       // 0 UA, 1 user, 2 author
    else level = 5 - R->origin;                        // 3 author!, 4 user!, 5 UA!
    u64 lr = (u64)RS->layerrank[rule];
    if (imp) lr = (u64)RS->maxrank - lr;
    if (lr > 0xfff) lr = 0xfff;
    u32 a = spec >> 20, b = spec >> 10 & 1023, c = spec & 1023;
    if (a > 255) a = 255;
    if (b > 255) b = 255;
    if (c > 255) c = 255;
    u64 sp = (u64)a << 16 | (u64)b << 8 | c;
    u64 order = (u64)rule & 0xffffff;
    return level << 61 | lr << 49 | (u64)(styleattr ? 1 : 0) << 48 | sp << 24 | order;
}

// Sort matches by key (stable merge sort into scratch).
static void gal_sortmatches_(gal_match *v, i32 n, gal_match *tmp)
{
    for (i32 w = 1; w < n; w *= 2) {
        for (i32 lo = 0; lo < n; lo += 2 * w) {
            i32 mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n;
            i32 a = lo, b = mid, k = lo;
            while (a < mid && b < hi) tmp[k++] = v[b].key < v[a].key ? v[b++] : v[a++];
            while (a < mid) tmp[k++] = v[a++];
            while (b < hi) tmp[k++] = v[b++];
        }
        for (i32 q = 0; q < n; q++) v[q] = tmp[q];
    }
}

// ---- per-document style state ----

typedef struct gal_sstate_ {
    gal_ruleset **sets; i32 nsets;   // UA first, then the document's sheets
    i32 *setfirst;                    // first rule of each set in the merged list
    gal_rules RS;
    gal_einfo *E;
    gal_decl **sattr; i32 *nsattr;    // style attribute declarations by element
    gal_cstyle init;
    gal_cstyle const **pseudo;        // nelems * GAL_PSEUDO_COUNT
    gal_customs const **customs;      // by element (also in the style)
    gal_media media;
    b32 dark;
} gal_sstate;

// Scratch for one worker.
typedef struct {
    gal_t t;
    gal_arena arena;
    gal_match *m, *tmp; i32 cm;
    gal_decl const *win[GAL_P_COUNT];
    gal_decl const *prev[GAL_P_COUNT];
    u8 wlev[GAL_P_COUNT];
    gal_decl const **cust; i32 ncust, ccust;
    b32 failed;
} gal_wstate;

typedef struct {
    gal_doc *d;
    gal_sstate *st;
    gal_wstate *w; i32 nw;
    i32 *order;       // elements by level
    i32 *levelstart;  // levels: order[levelstart[l] .. levelstart[l+1])
    i32 level;        // the level being run
    gal_media const *m;
} gal_sjob;

#define GAL_STYLE_CHUNK 64

static gal_cstyle const *gal_parentstyle_(gal_doc *d, gal_sstate *st, i32 e)
{
    i32 p = st->E[e].parent;
    return p >= 0 ? &d->styles[p] : &st->init;
}

// Collect winners from sorted matches of one pseudo kind (0: the
// element). Style attribute declarations are added at their place.
static void gal_cascade_(gal_wstate *W, gal_rules const *RS, gal_match const *m, i32 n, i32 pseudo,
                         gal_decl const *sa, i32 nsa)
{
    for (i32 q = 0; q < GAL_P_COUNT; q++) { W->win[q] = 0; W->prev[q] = 0; W->wlev[q] = 0; }
    W->ncust = 0;
    for (i32 k = 0; k < n; k++) {
        if (m[k].pseudo != pseudo) continue;
        gal_decl const *dv;
        i32 nd;
        u8 origin;
        if (m[k].rule < 0) { dv = sa; nd = nsa; origin = GAL_ORIGIN_AUTHOR; }
        else { dv = RS->r[m[k].rule].d; nd = RS->r[m[k].rule].nd; origin = RS->r[m[k].rule].origin; }
        for (i32 q = 0; q < nd; q++) {
            gal_decl const *dl = &dv[q];
            if (dl->imp != m[k].imp) continue;
            if (dl->prop == GAL_P_CUSTOM) {
                gal_raw const *r = (gal_raw const *)dl->v.p;
                i32 f = -1;
                for (i32 c = 0; c < W->ncust && f < 0; c++) {
                    if (gal_streq_(((gal_raw const *)W->cust[c]->v.p)->name, r->name)) f = c;
                }
                if (f < 0) *PUSH(&W->t, W->cust, W->ncust, W->ccust) = dl;
                else W->cust[f] = dl;
                continue;
            }
            i32 p = dl->prop;
            u8 lev = (u8)(origin + 1);
            if (W->win[p] && W->wlev[p] < lev) W->prev[p] = W->win[p];
            else if (!W->win[p]) W->prev[p] = 0;
            W->win[p] = dl;
            W->wlev[p] = lev;
        }
    }
}

static void gal_sortstr_(gal_str *names, gal_str *vals, i32 n)
{
    for (i32 i = 1; i < n; i++) {
        gal_str a = names[i], b = vals[i];
        i32 j = i;
        for (; j > 0; j--) {
            gal_str x = names[j-1];
            i32 cmp = 0;
            iz k = 0;
            for (; !cmp && k < x.len && k < a.len; k++) cmp = (i32)(u8)x.data[k] - (i32)(u8)a.data[k];
            if (!cmp) cmp = (i32)(x.len - a.len);
            if (cmp <= 0) break;
            names[j] = names[j-1];
            vals[j] = vals[j-1];
        }
        names[j] = a;
        vals[j] = b;
    }
}

// Compute a style from the winners in W into s.
static void gal_computeone_(gal_sjob *J, gal_wstate *W, i32 e, gal_cstyle *s, gal_cstyle const *parent,
                            b32 root, i32 parentdisplay, b32 pseudo)
{
    gal_doc *d = J->d;
    gal_sstate *st = J->st;
    gal_cc c;
    gal_zero_(&c, (iz)sizeof(c));
    c.t = &W->t;
    c.d = d;
    c.m = J->m;
    c.s = s;
    c.parent = parent;
    c.init = &st->init;
    c.root = root ? 0 : &d->styles[d->nodes[d->elems[0]].elem];
    c.dark = st->dark;
    *s = st->init;
    for (i32 p = 0; p < GAL_P_COUNT; p++) if (gal_props_[p].inherited) gal_copyprop_(s, parent, p);
    s->font = parent->font;
    s->lang = parent->lang;
    // custom properties
    gal_customs const *inh = parent->customs;
    gal_cvars V;
    gal_zero_(&V, (iz)sizeof(V));
    if (W->ncust) {
        i32 n = W->ncust;
        V.n = n;
        V.names = NEW(&W->t, n, gal_str);
        V.decl = (gal_decl const **)NEW(&W->t, n, gal_decl *);
        V.out = NEW(&W->t, n, gal_str);
        V.state = NEW(&W->t, n, u8);
        for (i32 q = 0; q < n; q++) { V.decl[q] = W->cust[q]; V.names[q] = ((gal_raw const *)W->cust[q]->v.p)->name; }
        for (i32 q = 0; q < n; q++) { gal_str tmp; gal_varresolve_(&c, &V, inh, V.names[q], &tmp, 0); }
        // merge: inherited ones not overridden, plus the valid own ones
        i32 ni = inh ? inh->n : 0, cnt = 0;
        gal_str *names = NEW(&W->t, ni + n, gal_str), *vals = NEW(&W->t, ni + n, gal_str);
        for (i32 q = 0; q < ni; q++) {
            b32 over = 0;
            for (i32 r = 0; r < n && !over; r++) over = gal_streq_(V.names[r], inh->names[q]);
            if (!over) { names[cnt] = inh->names[q]; vals[cnt] = inh->values[q]; cnt++; }
        }
        for (i32 r = 0; r < n; r++) {
            if (V.state[r] != 2) continue;
            if (V.decl[r]->wide == GAL_W_INITIAL) continue;
            names[cnt] = V.names[r];
            vals[cnt] = V.out[r];
            cnt++;
        }
        gal_sortstr_(names, vals, cnt);
        gal_customs *cs = NEW(&W->t, 1, gal_customs);
        cs->n = cnt;
        cs->names = names;
        cs->values = vals;
        s->customs = cs;
    } else {
        s->customs = inh;
    }
    // order: color, fonts, line-height, then the rest
    static i32 const first[] = {
        GAL_P_COLOR, GAL_P_FONT_SIZE, GAL_P_FONT_FAMILY, GAL_P_FONT_WEIGHT, GAL_P_FONT_STYLE,
        GAL_P_FONT_STRETCH, GAL_P_LINE_HEIGHT,
    };
    u8 done[GAL_P_COUNT];
    for (i32 q = 0; q < GAL_P_COUNT; q++) done[q] = 0;
    for (i32 k = 0; k < countof(first); k++) {
        i32 p = first[k];
        if (p == GAL_P_LINE_HEIGHT) {
            // the font handle before line-height (lh, ex and ch need it)
            gal_cstyle const *pa = parent;
            b32 same = !root && pa->font_family == s->font_family && pa->nfont_family == s->nfont_family &&
                       pa->font_weight == s->font_weight && pa->font_style == s->font_style &&
                       pa->font_stretch == s->font_stretch;
            if (!same && d->cx->host.font) {
                gal_fontreq fr;
                fr.families = s->font_family;
                fr.nfamilies = s->nfont_family;
                fr.weight = s->font_weight;
                fr.style = s->font_style;
                fr.stretch = s->font_stretch;
                s->font = d->cx->host.font(d->cx->host.ctx, &fr);
            }
            c.have = 0;
        }
        if (W->win[p]) gal_ccdecl_(&c, &V, inh, W->win[p], W->prev[p]);
        done[p] = 1;
    }
    for (i32 p = 0; p < GAL_P_COUNT; p++) {
        if (done[p] || !W->win[p]) continue;
        gal_ccdecl_(&c, &V, inh, W->win[p], W->prev[p]);
    }
    // the lang attribute
    if (!pseudo) {
        gal_str l = gal_attr_get(d, d->elems[e], GAL_A_lang);
        if (l.data) s->lang = l;
    }
    gal_fixup_(&c, root, parentdisplay, pseudo);
}

// Style one element: match, cascade, compute; and its pseudo-elements.
static void gal_styleelem_(gal_sjob *J, gal_wstate *W, i32 e)
{
    gal_doc *d = J->d;
    gal_sstate *st = J->st;
    gal_rules const *RS = &st->RS;
    gal_rindex const *X = &RS->ix;
    gal_einfo const *ei = &st->E[e];
    gal_node const *nd = &d->nodes[d->elems[e]];
    gal_mctx mc;
    gal_zero_(&mc, (iz)sizeof(mc));
    mc.d = d;
    mc.E = st->E;
    mc.scope = -1;
    i32 nm = 0;
    u32 pseudos = 0;
    // candidate buckets
    gal_rentry const *bk[4 + 64];
    i32 bn[4 + 64], nb = 0;
    if (ei->id > 0 && ei->id < X->natoms) { bk[nb] = X->ide + X->idb[ei->id]; bn[nb++] = X->idb[ei->id + 1] - X->idb[ei->id]; }
    for (i32 q = 0; q < ei->ncls && nb < 64; q++) {
        gal_atom a = ei->cls[q];
        b32 dup = 0;
        for (i32 r = 0; r < q && !dup; r++) dup = ei->cls[r] == a;
        if (dup || a <= 0 || a >= X->natoms) continue;
        bk[nb] = X->cle + X->clb[a];
        bn[nb++] = X->clb[a + 1] - X->clb[a];
    }
    if (nd->name > 0 && nd->name < X->natoms) { bk[nb] = X->tge + X->tgb[nd->name]; bn[nb++] = X->tgb[nd->name + 1] - X->tgb[nd->name]; }
    bk[nb] = X->uni;
    bn[nb++] = X->nuni;
    for (i32 b = 0; b < nb; b++) {
        for (i32 k = 0; k < bn[b]; k++) {
            gal_rentry const *en = &bk[b][k];
            gal_rule const *R = &RS->r[en->rule];
            gal_complex const *cx = &R->S->c[en->complex];
            if (cx->pseudo == GAL_PSEUDO_COUNT) continue;   // pseudo-elements galley does not make
            if (!gal_bloomok_(cx, ei)) continue;
            mc.S = R->S;
            if (!gal_complexmatch_(&mc, cx, e)) continue;
            for (i32 imp = 0; imp < 2; imp++) {
                if (imp ? !R->hasimp : !R->hasnorm) continue;
                if (nm + 2 > W->cm) {
                    i32 nc = W->cm ? W->cm * 2 : 64;
                    gal_match *a = NEWRAW(&W->t, nc, gal_match), *b2 = NEWRAW(&W->t, nc, gal_match);
                    gal_cpy_(a, W->m, (iz)nm * (iz)sizeof(gal_match));
                    W->m = a;
                    W->tmp = b2;
                    W->cm = nc;
                }
                gal_match *mt = &W->m[nm++];
                mt->key = gal_cascadekey_(RS, en->rule, en->spec, imp, 0);
                mt->rule = en->rule;
                mt->imp = (u8)imp;
                mt->pseudo = cx->pseudo;
                pseudos |= 1u << cx->pseudo;
            }
        }
    }
    // the style attribute: author, above every selector
    gal_decl const *sa = st->sattr ? st->sattr[e] : 0;
    i32 nsa = st->nsattr ? st->nsattr[e] : 0;
    if (nsa) {
        for (i32 imp = 0; imp < 2; imp++) {
            if (nm + 2 > W->cm) {
                i32 nc = W->cm ? W->cm * 2 : 64;
                gal_match *a = NEWRAW(&W->t, nc, gal_match), *b2 = NEWRAW(&W->t, nc, gal_match);
                gal_cpy_(a, W->m, (iz)nm * (iz)sizeof(gal_match));
                W->m = a;
                W->tmp = b2;
                W->cm = nc;
            }
            gal_match *mt = &W->m[nm++];
            u64 level = imp ? 3 : 2;
            u64 lr = imp ? 0 : (u64)RS->maxrank;
            mt->key = level << 61 | (lr > 0xfff ? 0xfff : lr) << 49 | (u64)1 << 48;
            mt->rule = -1;
            mt->imp = (u8)imp;
            mt->pseudo = 0;
        }
    }
    gal_sortmatches_(W->m, nm, W->tmp);
    // the element
    gal_cascade_(W, RS, W->m, nm, 0, sa, nsa);
    gal_cstyle *s = &d->styles[e];
    gal_cstyle const *parent = gal_parentstyle_(d, st, e);
    b32 root = ei->parent < 0;
    i32 pdisp = root ? GAL_DISPLAY_BLOCK : parent->display;
    gal_computeone_(J, W, e, s, parent, root, pdisp, 0);
    // pseudo-elements: ::before and ::after with content, ::marker on
    // list items, ::placeholder when styled
    b32 listitem = s->display == GAL_DISPLAY_LIST_ITEM || s->display == GAL_DISPLAY_INLINE_LIST_ITEM;
    for (i32 pk = GAL_PSEUDO_BEFORE; pk < GAL_PSEUDO_COUNT; pk++) {
        b32 want = (pseudos >> pk & 1) || (pk == GAL_PSEUDO_MARKER && listitem);
        if (!want || s->display == GAL_DISPLAY_NONE) continue;
        if (pk == GAL_PSEUDO_MARKER && !listitem) continue;
        gal_cascade_(W, RS, W->m, nm, pk, 0, 0);
        gal_cstyle *ps = NEW(&W->t, 1, gal_cstyle);
        gal_computeone_(J, W, e, ps, s, 0, s->display, 1);
        if (pk == GAL_PSEUDO_BEFORE || pk == GAL_PSEUDO_AFTER) {
            if (ps->content_kind != GAL_CONTENT_LIST || ps->display == GAL_DISPLAY_NONE) continue;
            if (pk == GAL_PSEUDO_BEFORE) s->has_before = 1; else s->has_after = 1;
        }
        if (pk == GAL_PSEUDO_MARKER) s->has_marker = 1;
        st->pseudo[(iz)e * GAL_PSEUDO_COUNT + pk] = ps;
    }
}

typedef struct { gal_sjob *J; i32 i, w; } gal_sjobarg;

static void gal_stylechunk_(void *arg)
{
    gal_sjobarg *a = (gal_sjobarg *)arg;
    gal_sjob *J = a->J;
    gal_wstate *W = &J->w[a->w];
    i32 l = J->level;
    i32 b = J->levelstart[l] + a->i * GAL_STYLE_CHUNK, e = J->levelstart[l + 1];
    if (b + GAL_STYLE_CHUNK < e) e = b + GAL_STYLE_CHUNK;
    for (i32 k = b; k < e; k++) {
        gal_mark mk = gal_save(W->t.arena);
        (void)mk;
        gal_styleelem_(J, W, J->order[k]);
    }
}

static void gal_stylejob_(void *arg, i32 i, i32 w)
{
    gal_sjob *J = (gal_sjob *)arg;
    gal_wstate *W = &J->w[w];
    if (W->failed) return;
    gal_sjobarg a = {J, i, w};
    if (!gal_run_(&W->t, &J->d->cx->host, gal_stylechunk_, &a)) W->failed = 1;
}

// ---- sheets of a document ----

typedef struct {
    gal_comp C;
    gal_sheetsrc src;
    gal_ruleset *out;
    gal_t t;
    gal_arena arena;
    b32 failed;
} gal_sheetjob;

typedef struct { gal_doc *d; gal_sheetjob *jobs; gal_t *main; b32 workers; } gal_sheetrun;

static void gal_sheetcompile_(void *arg)
{
    gal_sheetjob *j = (gal_sheetjob *)arg;
    j->C.t = &j->t;
    j->out = NEW(&j->t, 1, gal_ruleset);
    j->C.R = j->out;
    gal_compsheet_(&j->C, &j->src);
}

static void gal_sheetjob_(void *arg, i32 i, i32 w)
{
    gal_sheetrun *r = (gal_sheetrun *)arg;
    gal_sheetjob *j = &r->jobs[i];
    (void)w;
    if (!gal_run_(&j->t, &r->d->cx->host, gal_sheetcompile_, j)) j->failed = 1;
}

// The text of an element's text children (for <style>).
static gal_str gal_textof_(gal_t *t, gal_doc *d, i32 node)
{
    gal_node *N = d->nodes;
    i32 c = N[node].first;
    if (c && N[c].type == GAL_TEXT && !N[c].next) return N[c].text;
    gal_buf b = {0, 0, 0};
    for (; c; c = N[c].next) if (N[c].type == GAL_TEXT) gal_bputs_(t, &b, N[c].text);
    gal_str r = {b.data ? b.data : "", b.len};
    return r;
}

static b32 gal_relstylesheet_(gal_str rel)
{
    for (iz i = 0; i < rel.len;) {
        while (i < rel.len && gal_isspace_((u8)rel.data[i])) i++;
        iz j = i;
        while (j < rel.len && !gal_isspace_((u8)rel.data[j])) j++;
        gal_str w = {rel.data + i, j - i};
        if (gal_strieq_(w, S("stylesheet"))) return 1;
        i = j;
    }
    return 0;
}

// Host-added sheets (gal_add_sheet), kept on the document.
typedef struct gal_extrasheet { gal_str css, url; u8 origin; struct gal_extrasheet *next; } gal_extrasheet;

// ---- context: the UA sheet ----

typedef struct { gal_t *t; gal_ctx *cx; } gal_uajob;

static void gal_compileua_job_(void *arg)
{
    gal_uajob *j = (gal_uajob *)arg;
    gal_ctx *cx = j->cx;
    struct gal_ctxx *X = gal_ctxx_(cx);
    if (!X) gal_oom_(j->t);
    gal_comp C;
    gal_zero_(&C, (iz)sizeof(C));
    C.t = j->t;
    C.cx = cx;
    C.R = NEW(j->t, 1, gal_ruleset);
    gal_sheetsrc src;
    gal_zero_(&src, (iz)sizeof(src));
    src.css.data = gal_uacss_;
    src.css.len = (iz)sizeof(gal_uacss_) - 1;
    src.url = S("galley:ua");
    src.origin = GAL_ORIGIN_UA;
    src.cond = -1;
    gal_compsheet_(&C, &src);
    if (X->uacss.len) {
        src.css.data = X->uacss.data;
        src.css.len = X->uacss.len;
        src.url = S("galley:ua-ext");
        gal_compsheet_(&C, &src);
    }
    X->ua = C.R;
}

// (Re)compile the context's UA rules: at gal_new and after each
// gal_ext_uastyle, before any document exists.
static b32 gal_compileua_(gal_ctx *cx)
{
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = cx->arena;
    gal_uajob j = {&t, cx};
    return gal_run_(&t, &cx->host, gal_compileua_job_, &j);
}

// Custom at-rules: the extension's callback sees the prelude and block.
static void gal_ext_atrule_(gal_comp *C, gal_ctoks const *ts, gal_cssnode const *n)
{
    struct gal_ctxx *X = C->cx->x;
    if (!X) return;
    for (i32 q = 0; q < X->natrule; q++) {
        if (!gal_strieq_(X->atrule[q].name, n->name)) continue;
        if (!C->d) return;   // not in the UA sheet
        X->atrule[q].fn(X->atrule[q].ctx, C->d, ts, n->pre, n->pre + n->npre,
                        n->hasblock ? n->blk : -1, n->hasblock ? n->blk + n->nblk : -1);
        return;
    }
}

// ---- gal_style ----

typedef struct {
    gal_t *t;
    gal_doc *d;
    gal_media const *m;
} gal_stylearg;

static void gal_mergelayers_(gal_t *t, gal_sstate *st)
{
    gal_ruleset G;
    gal_zero_(&G, (iz)sizeof(G));
    gal_layer *root = PUSH(t, G.l, G.nl, G.cl);
    root->parent = -1;
    i32 **maps = NEW(t, st->nsets, i32 *);
    for (i32 s = 0; s < st->nsets; s++) {
        gal_ruleset *R = st->sets[s];
        i32 nl = R->nl ? R->nl : 1;
        maps[s] = NEW(t, nl, i32);
        for (i32 q = 1; q < R->nl; q++) {
            i32 gp = R->l[q].parent >= 0 ? maps[s][R->l[q].parent] : 0;
            gal_str nm = R->l[q].name;
            i32 found = -1;
            if (nm.len) {
                for (i32 g = 1; g < G.nl && found < 0; g++) {
                    if (G.l[g].parent == gp && G.l[g].name.len && gal_streq_(G.l[g].name, nm)) found = g;
                }
            }
            if (found < 0) {
                gal_layer *l = PUSH(t, G.l, G.nl, G.cl);
                l->parent = gp;
                l->name = nm;
                found = G.nl - 1;
            }
            maps[s][q] = found;
        }
    }
    gal_layerranks_(t, &G);
    st->RS.maxrank = G.l[0].rank;
    for (i32 s = 0; s < st->nsets; s++) {
        gal_ruleset *R = st->sets[s];
        for (i32 q = 0; q < R->nr; q++) {
            i32 lay = R->r[q].layer;
            i32 g = lay > 0 && lay < R->nl ? maps[s][lay] : 0;
            st->RS.layerrank[st->setfirst[s] + q] = G.l[g].rank;
        }
    }
}

static void gal_style_job_(void *arg)
{
    gal_stylearg *A = (gal_stylearg *)arg;
    gal_t *t = A->t;
    gal_doc *d = A->d;
    gal_ctx *cx = d->cx;
    gal_sstate *st = NEW(t, 1, gal_sstate);
    st->media = *A->m;
    if (st->media.dpr <= 0) st->media.dpr = 1;
    gal_media const *m = &st->media;
    st->dark = m->dark;
    d->x->style = st;
    // element facts (interns ids and classes before selectors look them up)
    st->E = NEW(t, d->nelems + 1, gal_einfo);
    gal_einfo_(t, d, st->E);

    // sheet sources: host sheets (user, then author), then the document's
    gal_sheetsrc *srcs = 0;
    i32 ns = 0, cs = 0;
    for (i32 origin = GAL_ORIGIN_USER; origin <= GAL_ORIGIN_AUTHOR; origin++) {
        for (gal_extrasheet *x = d->x->extra; x; x = x->next) {
            if (x->origin != origin) continue;
            gal_sheetsrc *s = PUSH(t, srcs, ns, cs);
            s->css = x->css; s->url = x->url; s->origin = (u8)origin; s->cond = -1;
        }
    }
    gal_node *N = d->nodes;
    for (i32 e = 0; e < d->nelems; e++) {
        i32 node = d->elems[e];
        gal_node *n = &N[node];
        if (n->ns != GAL_NS_HTML && !(n->ns == GAL_NS_SVG && n->name == GAL_A_style)) continue;
        gal_str css = {0, 0}, url = d->url, media = {0, 0};
        if (n->name == GAL_A_style) {
            css = gal_textof_(t, d, node);
            media = gal_attr_get(d, node, GAL_A_media);
        } else if (n->name == GAL_A_link && n->ns == GAL_NS_HTML) {
            gal_str rel = gal_attr_get(d, node, GAL_A_rel), href = gal_attr_get(d, node, GAL_A_href);
            if (!gal_relstylesheet_(rel) || !href.data || gal_attr_get(d, node, GAL_A_disabled).data) continue;
            if (ns >= GAL_MAX_SHEETS) { gal_limit_(t, S("style sheets")); continue; }
            gal_host const *h = &cx->host;
            if (!h->fetch || !h->fetch(h->ctx, d->url, href, d->arena, &css)) {
                gal_diag_(t, GAL_D_LOAD, href, d->url, -1);
                continue;
            }
            url = href;
            media = gal_attr_get(d, node, GAL_A_media);
        } else continue;
        if (ns >= GAL_MAX_SHEETS) { gal_limit_(t, S("style sheets")); continue; }
        gal_sheetsrc *s = PUSH(t, srcs, ns, cs);
        s->css = css; s->url = url; s->origin = GAL_ORIGIN_AUTHOR; s->cond = -1;
        s->layer = 0;
        s->media = media;   // the media attribute: a condition made when compiling
    }
    // style attributes
    st->sattr = NEW(t, d->nelems + 1, gal_decl *);
    st->nsattr = NEW(t, d->nelems + 1, i32);
    for (i32 e = 0; e < d->nelems; e++) {
        i32 node = d->elems[e];
        gal_str sv = gal_attr_get(d, node, GAL_A_style);
        if (!sv.data || !sv.len || d->nodes[node].ns == GAL_NS_MATHML) continue;
        gal_ctoks *ts = gal_ctokenize_(t, sv, 0);
        gal_cpar p;
        gal_zero_(&p, (iz)sizeof(p));
        p.t = t;
        p.ts = ts;
        gal_cparse_(&p, 0, ts->n - 1, GAL_CP_DECLS);
        gal_declv o = {0, 0, 0};
        for (i32 q = 0; q < p.n; q++) {
            if (p.v[q].kind != GAL_CN_DECL) continue;
            if (!gal_parsedecl_(t, cx, ts, &p.v[q], &o)) gal_diag_(t, GAL_D_DECL, p.v[q].name, S("style attribute"), -1);
        }
        st->sattr[e] = o.v;
        st->nsattr[e] = o.n;
    }

    // compile the sheets, one job each
    gal_sheetjob *jobs = NEW(t, ns + 1, gal_sheetjob);
    b32 par = cx->workers.run && d->arena->grow && ns > 1;
    for (i32 q = 0; q < ns; q++) {
        gal_sheetjob *j = &jobs[q];
        j->src = srcs[q];
        j->C.cx = cx;
        j->C.d = d;
        j->C.m = m;
        j->C.nsheets = ns;
        j->t.cx = cx;
        j->t.doc = d;
        j->t.worker = par ? 1 : 0;
        if (par) {
            j->arena.grow = d->arena->grow;
            j->arena.drop = d->arena->drop;
            j->arena.ctx = d->arena->ctx;
            j->t.arena = &j->arena;
        } else {
            j->t.arena = t->arena;
        }
    }
    gal_sheetrun run = {d, jobs, t, par};
    if (par) cx->workers.run(cx->workers.ctx, ns, gal_sheetjob_, &run);
    else for (i32 q = 0; q < ns; q++) gal_sheetjob_(&run, q, 0);
    for (i32 q = 0; q < ns; q++) {
        if (par) gal_splice_(d->arena, &jobs[q].arena);
        if (jobs[q].failed) gal_oom_(t);
    }

    // merge: UA rules, then each sheet's
    st->nsets = ns + 1;
    st->sets = NEW(t, ns + 1, gal_ruleset *);
    st->setfirst = NEW(t, ns + 2, i32);
    st->sets[0] = cx->x->ua;
    for (i32 q = 0; q < ns; q++) st->sets[q + 1] = jobs[q].out;
    i32 nr = 0;
    for (i32 s = 0; s < st->nsets; s++) { st->setfirst[s] = nr; nr += st->sets[s]->nr; }
    st->setfirst[st->nsets] = nr;
    if (nr >= (1 << 24)) gal_oom_(t);
    st->RS.r = NEW(t, nr + 1, gal_rule);
    st->RS.nr = nr;
    st->RS.active = NEW(t, nr + 1, u8);
    st->RS.layerrank = NEW(t, nr + 1, i32);
    for (i32 s = 0; s < st->nsets; s++) {
        gal_ruleset *R = st->sets[s];
        u8 *memo = NEW(t, R->nc + 1, u8);
        for (i32 q = 0; q < R->nr; q++) {
            st->RS.r[st->setfirst[s] + q] = R->r[q];
            st->RS.active[st->setfirst[s] + q] = (u8)gal_condeval_(t, R, R->r[q].cond, m, memo);
        }
    }
    gal_mergelayers_(t, st);
    gal_buildindex_(t, d, &st->RS);

    // initial style, then levels
    gal_initstyle_(&st->init, m);
    d->styles = NEW(t, d->nelems + 1, gal_cstyle);
    st->pseudo = (gal_cstyle const **)NEW(t, (iz)(d->nelems + 1) * GAL_PSEUDO_COUNT, gal_cstyle *);
    i32 *depth = NEW(t, d->nelems + 1, i32);
    i32 maxd = 0;
    for (i32 e = 0; e < d->nelems; e++) {
        i32 p = st->E[e].parent;
        depth[e] = p >= 0 ? depth[p] + 1 : 0;
        if (depth[e] > maxd) maxd = depth[e];
    }
    i32 *ls = NEW(t, maxd + 3, i32), *order = NEW(t, d->nelems + 1, i32);
    for (i32 e = 0; e < d->nelems; e++) ls[depth[e] + 1]++;
    for (i32 l = 1; l <= maxd + 2; l++) ls[l] += ls[l - 1];
    i32 *fill = NEW(t, maxd + 2, i32);
    for (i32 e = 0; e < d->nelems; e++) order[ls[depth[e]] + fill[depth[e]]++] = e;

    gal_sjob J;
    gal_zero_(&J, (iz)sizeof(J));
    J.d = d;
    J.st = st;
    J.m = m;
    J.order = order;
    J.levelstart = ls;
    b32 threads = cx->workers.run && d->arena->grow;
    J.nw = threads ? cx->workers.nworkers : 1;
    J.w = NEW(t, J.nw, gal_wstate);
    for (i32 w = 0; w < J.nw; w++) {
        gal_wstate *W = &J.w[w];
        W->t.cx = cx;
        W->t.doc = d;
        W->t.worker = threads ? 1 + w : 0;
        if (threads) {
            W->arena.grow = d->arena->grow;
            W->arena.drop = d->arena->drop;
            W->arena.ctx = d->arena->ctx;
            W->t.arena = &W->arena;
        } else W->t.arena = t->arena;
    }
    for (i32 l = 0; l <= maxd; l++) {
        J.level = l;
        i32 cnt = ls[l + 1] - ls[l];
        i32 nj = (cnt + GAL_STYLE_CHUNK - 1) / GAL_STYLE_CHUNK;
        if (threads && nj > 1) cx->workers.run(cx->workers.ctx, nj, gal_stylejob_, &J);
        else for (i32 q = 0; q < nj; q++) gal_stylejob_(&J, q, 0);
        for (i32 w = 0; w < J.nw; w++) if (J.w[w].failed) goto done;
    }
done:
    for (i32 w = 0; w < J.nw; w++) {
        if (threads) gal_splice_(d->arena, &J.w[w].arena);
        if (J.w[w].failed) gal_oom_(t);
    }
}

int32_t gal_style(gal_doc *d, gal_media const *m)
{
    if (!d || d->failed || !m) return 0;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = d->cx;
    t.arena = d->arena;
    t.doc = d;
    gal_stylearg a = {&t, d, m};
    if (!gal_run_(&t, &d->cx->host, gal_style_job_, &a)) {
        d->failed = 1;
        d->styles = 0;
        gal_diag_(&t, GAL_D_OOM, S("gal_style"), S(""), -1);
        return 0;
    }
    return 1;
}

typedef struct { gal_t *t; gal_doc *d; gal_str css, url; i32 origin; } gal_addsheetarg;

static void gal_addsheet_job_(void *arg)
{
    gal_addsheetarg *a = (gal_addsheetarg *)arg;
    gal_extrasheet *x = NEW(a->t, 1, gal_extrasheet);
    x->css = a->css;
    x->url = a->url;
    x->origin = (u8)a->origin;
    gal_extrasheet **p = &a->d->x->extra;
    while (*p) p = &(*p)->next;
    *p = x;
}

int32_t gal_add_sheet(gal_doc *d, gal_str css, gal_str url, int32_t origin)
{
    if (!d || d->failed || origin < GAL_ORIGIN_USER || origin > GAL_ORIGIN_AUTHOR) return 0;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = d->cx;
    t.arena = d->arena;
    gal_addsheetarg a = {&t, d, css, url, origin};
    return gal_run_(&t, &d->cx->host, gal_addsheet_job_, &a);
}

gal_cstyle const *gal_style_of(gal_doc *d, int32_t node)
{
    if (!d || !d->styles || node <= 0 || node >= d->nnodes || d->nodes[node].type != GAL_ELEMENT) return 0;
    return &d->styles[d->nodes[node].elem];
}

gal_cstyle const *gal_pseudo_style(gal_doc *d, int32_t node, int32_t pseudo)
{
    if (!gal_style_of(d, node) || pseudo <= 0 || pseudo >= GAL_PSEUDO_COUNT) return 0;
    gal_sstate *st = d->x->style;
    return st->pseudo[(iz)d->nodes[node].elem * GAL_PSEUDO_COUNT + pseudo];
}

gal_str gal_custom_get(gal_doc *d, int32_t node, gal_str name)
{
    gal_str none = {0, 0};
    gal_cstyle const *s = gal_style_of(d, node);
    if (!s) return none;
    b32 f;
    gal_str v = gal_customlookup_(s->customs, name, &f);
    return f ? v : none;
}

gal_media gal_screen(float width, float height)
{
    gal_media m;
    gal_zero_(&m, (iz)sizeof(m));
    m.width = width;
    m.height = height;
    m.dpr = 1;
    m.type = GAL_MEDIA_SCREEN;
    m.hover = 1;
    m.pointer = 2;
    m.color = 8;
    m.font_size = 16;
    return m;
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
