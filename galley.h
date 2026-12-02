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
        i32 u = gal_unitfind_(k->s);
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
