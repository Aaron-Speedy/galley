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
// Deepest element nesting in the tree. Past it, the HTML parser inserts
// start tags as empty elements in the deepest open element (their content
// goes there too, and their end tags are matched by count), and nesting
// that its error recovery deepens later is moved up after parsing; so the
// tree is at most this deep. Style and layout walk the tree with explicit
// stacks sized by it.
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
// GAL_PI is a processing instruction (<?target data?>): name is the
// target's atom, text the data.
enum { GAL_DOCUMENT, GAL_DOCTYPE, GAL_ELEMENT, GAL_TEXT, GAL_COMMENT, GAL_PI };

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
    int32_t  elem;    // elements: index in doc->elems (styles, boxes); -1
                      // for elements the parser left out of the tree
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
    gal_str  context;      // fragment parsing: the context element's local
                           // name (as "td" or "foreignObject"); empty: a document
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
// The HTML tokenizer, alone
// ----------------------------------------------------------------------

// gal_parse runs the tokenizer and tree construction together. This entry
// runs the tokenizer alone, for tests (html5lib's tokenizer suite) and
// tools: every token goes to a callback, valid only during the call.
// Adjacent character tokens are not merged. Bytes are UTF-8, preprocessed
// as gal_parse does (CR LF and CR become LF, invalid sequences U+FFFD).

// Tokenizer states a run may start in.
enum { GAL_TOK_DATA, GAL_TOK_RCDATA, GAL_TOK_RAWTEXT, GAL_TOK_SCRIPT,
       GAL_TOK_PLAINTEXT, GAL_TOK_CDATA };

// Token types.
enum { GAL_TK_CHARS = 1, GAL_TK_START, GAL_TK_END, GAL_TK_COMMENT,
       GAL_TK_DOCTYPE, GAL_TK_PI, GAL_TK_EOF };

typedef struct {
    int32_t        type;      // GAL_TK_
    gal_str        name;      // tag name, doctype name, PI target
    gal_str        data;      // characters, comment data, PI data
    gal_str const *attrs;     // start and end tags: name, value pairs
    int32_t        nattrs;    // pairs; duplicates already dropped
    int32_t        selfclosing;
    // DOCTYPE: identifiers, with whether each was present (missing is not
    // the same as empty), and the force-quirks flag.
    gal_str        pub, sys;
    int32_t        hasname, haspub, hassys, quirks;
} gal_token;

// Tokenize html from state (GAL_TOK_). last is the name of the last start
// tag (for "appropriate end tag"), or empty. Returns the number of parse
// errors, or -1 on out-of-memory. Scratch memory comes from the arena.
int32_t gal_html_tokens(gal_ctx *, gal_arena *, gal_str html, int32_t state,
                        gal_str last, void (*fn)(void *u, gal_token const *),
                        void *u);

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
    ((iz)(need) <= (iz)(cap) ? (arr) : \
     ((arr) = gal_grow_(t, arr, &(cap), need, (iz)sizeof(*(arr)), (iz)gal_alignof_(*(arr)))))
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
    i32       fragment;     // fragment parsing: the root html element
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

// Append bytes to text node c's data. Text grows in blocks shared by all
// text nodes; data that is the last thing in the current block is
// extended where it lies. A node that must move gets a buffer of its own
// with room to double, whose size it keeps in its attr field (unused by
// text nodes), so appends that alternate between nodes (foster parented
// text) still cost amortized constant time per byte.
static void gal_textappend_(gal_t *t, gal_doc *d, i32 c, char const *s, iz n)
{
    gal_docx *x = d->x;
    gal_node *nd = &d->nodes[c];
    iz old = nd->text.len;
    if (n <= 0) return;
    if (n > 0x3fffffff - old) gal_oom_(t);
    if (nd->attr > 0 && old + n <= nd->attr) {   // its own buffer, with room
        gal_cpy_((char *)nd->text.data + old, s, n);
        nd->text.len = old + n;
        return;
    }
    b32 atend = nd->attr <= 0 && old && nd->text.data + old == x->tb + x->tblen;
    if ((atend || !old) && x->tblen + n <= x->tbcap) {
        if (!old) nd->text.data = x->tb + x->tblen;
        gal_cpy_(x->tb + x->tblen, s, n);
        x->tblen += n;
        nd->text.len = old + n;
        return;
    }
    if (!old) {   // a new block to share
        iz cap = 4096;
        while (cap < n) cap *= 2;
        x->tb = NEWRAW(t, cap, char);
        x->tbcap = cap;
        x->tblen = n;
        gal_cpy_(x->tb, s, n);
        nd = &d->nodes[c];
        nd->text.data = x->tb;
        nd->text.len = n;
        return;
    }
    iz cap = 64;
    while (cap < (old + n) * 2) cap *= 2;
    char *nb = NEWRAW(t, cap, char);
    nd = &d->nodes[c];
    gal_cpy_(nb, nd->text.data, old);
    gal_cpy_(nb + old, s, n);
    nd->text.data = nb;
    nd->text.len = old + n;
    nd->attr = (i32)cap;
}

// Number the elements in tree order (doc->elems, node.elem). Iterative.
static void gal_numberelems_(gal_t *t, gal_doc *d)
{
    gal_node *N = d->nodes;
    i32 count = 0;
    for (i32 i = 1; i < d->nnodes; i++) {
        if (N[i].type != GAL_ELEMENT) continue;
        count++;
        N[i].elem = -1;   // until found in the tree
    }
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
        i++;   // the presence byte, which may be 0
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

// Order attributes by their html5lib name: "xlink href", "xml:base".
static i32 gal_attrcmp_(gal_doc *d, gal_attr const *x, gal_attr const *y)
{
    char const *xp = x->ns >= GAL_NS_XLINK ? gal_nsprefix_(x->ns) : "";
    char const *yp = y->ns >= GAL_NS_XLINK ? gal_nsprefix_(y->ns) : "";
    gal_str xs = gal_atom_name(d, x->name), ys = gal_atom_name(d, y->name);
    iz xl = 0, yl = 0;
    while (xp[xl]) xl++;
    while (yp[yl]) yl++;
    iz xn = xl + xs.len, yn = yl + ys.len;
    for (iz k = 0; k < xn && k < yn; k++) {
        u8 a = (u8)(k < xl ? xp[k] : xs.data[k - xl]);
        u8 b = (u8)(k < yl ? yp[k] : ys.data[k - yl]);
        if (a != b) return a < b ? -1 : 1;
    }
    return xn < yn ? -1 : xn > yn ? 1 : 0;
}

ptrdiff_t gal_dump_tree(gal_doc *d, char *buf, ptrdiff_t cap)
{
    gal_out o = {buf, cap < 0 ? 0 : cap, 0};
    if (!d) return 0;
    gal_node *N = d->nodes;
    i32 top = d->x ? d->x->fragment : 0;   // fragments: the root's children
    i32 c = N[top].first, depth = 0;
    while (c) {
        gal_node *n = &N[c];
        gal_outindent_(&o, depth);
        switch (n->type) {
        case GAL_DOCTYPE: {
            gal_outz_(&o, "<!DOCTYPE ");
            gal_outs_(&o, gal_atom_name(d, n->name));
            i32 hp, hs;
            gal_str pub = gal_doctype_public(d, c, &hp), sys = gal_doctype_system(d, c, &hs);
            if (pub.len || sys.len) {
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
        case GAL_PI:
            gal_outz_(&o, "<?"); gal_outs_(&o, gal_atom_name(d, n->name)); gal_outz_(&o, " ");
            gal_outs_(&o, n->text); gal_outz_(&o, ">\n");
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
                    if (gal_attrcmp_(d, &A[order[j-1]], &A[k]) <= 0) break;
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
            }
            break;
        }
        }
        if (n->first) {
            depth += n->flags & GAL_N_TEMPLATE ? 2 : 1;
            c = n->first;
            continue;
        }
        while (c && !N[c].next) {
            c = N[c].parent;
            if (c == top) { c = 0; break; }
            depth--;
            if (c && (N[c].flags & GAL_N_TEMPLATE)) depth--;
        }
        if (c) c = N[c].next;
    }
    return o.len;
}
// Named character references, generated by tools/gen_entities.py from
// vendor/entities.json (the WHATWG table). Sorted bytewise for binary
// search; names lack the leading '&'.
#define GAL_NENTITIES 2231
// The names, back to back (bytes, as C99 caps string literals at 4095).
static char const gal_entnames_[16641] = {
    65,69,108,105,103,65,69,108,105,103,59,65,77,80,65,77,80,59,65,97,
    99,117,116,101,65,97,99,117,116,101,59,65,98,114,101,118,101,59,65,99,
    105,114,99,65,99,105,114,99,59,65,99,121,59,65,102,114,59,65,103,114,
    97,118,101,65,103,114,97,118,101,59,65,108,112,104,97,59,65,109,97,99,
    114,59,65,110,100,59,65,111,103,111,110,59,65,111,112,102,59,65,112,112,
    108,121,70,117,110,99,116,105,111,110,59,65,114,105,110,103,65,114,105,110,
    103,59,65,115,99,114,59,65,115,115,105,103,110,59,65,116,105,108,100,101,
    65,116,105,108,100,101,59,65,117,109,108,65,117,109,108,59,66,97,99,107,
    115,108,97,115,104,59,66,97,114,118,59,66,97,114,119,101,100,59,66,99,
    121,59,66,101,99,97,117,115,101,59,66,101,114,110,111,117,108,108,105,115,
    59,66,101,116,97,59,66,102,114,59,66,111,112,102,59,66,114,101,118,101,
    59,66,115,99,114,59,66,117,109,112,101,113,59,67,72,99,121,59,67,79,
    80,89,67,79,80,89,59,67,97,99,117,116,101,59,67,97,112,59,67,97,
    112,105,116,97,108,68,105,102,102,101,114,101,110,116,105,97,108,68,59,67,
    97,121,108,101,121,115,59,67,99,97,114,111,110,59,67,99,101,100,105,108,
    67,99,101,100,105,108,59,67,99,105,114,99,59,67,99,111,110,105,110,116,
    59,67,100,111,116,59,67,101,100,105,108,108,97,59,67,101,110,116,101,114,
    68,111,116,59,67,102,114,59,67,104,105,59,67,105,114,99,108,101,68,111,
    116,59,67,105,114,99,108,101,77,105,110,117,115,59,67,105,114,99,108,101,
    80,108,117,115,59,67,105,114,99,108,101,84,105,109,101,115,59,67,108,111,
    99,107,119,105,115,101,67,111,110,116,111,117,114,73,110,116,101,103,114,97,
    108,59,67,108,111,115,101,67,117,114,108,121,68,111,117,98,108,101,81,117,
    111,116,101,59,67,108,111,115,101,67,117,114,108,121,81,117,111,116,101,59,
    67,111,108,111,110,59,67,111,108,111,110,101,59,67,111,110,103,114,117,101,
    110,116,59,67,111,110,105,110,116,59,67,111,110,116,111,117,114,73,110,116,
    101,103,114,97,108,59,67,111,112,102,59,67,111,112,114,111,100,117,99,116,
    59,67,111,117,110,116,101,114,67,108,111,99,107,119,105,115,101,67,111,110,
    116,111,117,114,73,110,116,101,103,114,97,108,59,67,114,111,115,115,59,67,
    115,99,114,59,67,117,112,59,67,117,112,67,97,112,59,68,68,59,68,68,
    111,116,114,97,104,100,59,68,74,99,121,59,68,83,99,121,59,68,90,99,
    121,59,68,97,103,103,101,114,59,68,97,114,114,59,68,97,115,104,118,59,
    68,99,97,114,111,110,59,68,99,121,59,68,101,108,59,68,101,108,116,97,
    59,68,102,114,59,68,105,97,99,114,105,116,105,99,97,108,65,99,117,116,
    101,59,68,105,97,99,114,105,116,105,99,97,108,68,111,116,59,68,105,97,
    99,114,105,116,105,99,97,108,68,111,117,98,108,101,65,99,117,116,101,59,
    68,105,97,99,114,105,116,105,99,97,108,71,114,97,118,101,59,68,105,97,
    99,114,105,116,105,99,97,108,84,105,108,100,101,59,68,105,97,109,111,110,
    100,59,68,105,102,102,101,114,101,110,116,105,97,108,68,59,68,111,112,102,
    59,68,111,116,59,68,111,116,68,111,116,59,68,111,116,69,113,117,97,108,
    59,68,111,117,98,108,101,67,111,110,116,111,117,114,73,110,116,101,103,114,
    97,108,59,68,111,117,98,108,101,68,111,116,59,68,111,117,98,108,101,68,
    111,119,110,65,114,114,111,119,59,68,111,117,98,108,101,76,101,102,116,65,
    114,114,111,119,59,68,111,117,98,108,101,76,101,102,116,82,105,103,104,116,
    65,114,114,111,119,59,68,111,117,98,108,101,76,101,102,116,84,101,101,59,
    68,111,117,98,108,101,76,111,110,103,76,101,102,116,65,114,114,111,119,59,
    68,111,117,98,108,101,76,111,110,103,76,101,102,116,82,105,103,104,116,65,
    114,114,111,119,59,68,111,117,98,108,101,76,111,110,103,82,105,103,104,116,
    65,114,114,111,119,59,68,111,117,98,108,101,82,105,103,104,116,65,114,114,
    111,119,59,68,111,117,98,108,101,82,105,103,104,116,84,101,101,59,68,111,
    117,98,108,101,85,112,65,114,114,111,119,59,68,111,117,98,108,101,85,112,
    68,111,119,110,65,114,114,111,119,59,68,111,117,98,108,101,86,101,114,116,
    105,99,97,108,66,97,114,59,68,111,119,110,65,114,114,111,119,59,68,111,
    119,110,65,114,114,111,119,66,97,114,59,68,111,119,110,65,114,114,111,119,
    85,112,65,114,114,111,119,59,68,111,119,110,66,114,101,118,101,59,68,111,
    119,110,76,101,102,116,82,105,103,104,116,86,101,99,116,111,114,59,68,111,
    119,110,76,101,102,116,84,101,101,86,101,99,116,111,114,59,68,111,119,110,
    76,101,102,116,86,101,99,116,111,114,59,68,111,119,110,76,101,102,116,86,
    101,99,116,111,114,66,97,114,59,68,111,119,110,82,105,103,104,116,84,101,
    101,86,101,99,116,111,114,59,68,111,119,110,82,105,103,104,116,86,101,99,
    116,111,114,59,68,111,119,110,82,105,103,104,116,86,101,99,116,111,114,66,
    97,114,59,68,111,119,110,84,101,101,59,68,111,119,110,84,101,101,65,114,
    114,111,119,59,68,111,119,110,97,114,114,111,119,59,68,115,99,114,59,68,
    115,116,114,111,107,59,69,78,71,59,69,84,72,69,84,72,59,69,97,99,
    117,116,101,69,97,99,117,116,101,59,69,99,97,114,111,110,59,69,99,105,
    114,99,69,99,105,114,99,59,69,99,121,59,69,100,111,116,59,69,102,114,
    59,69,103,114,97,118,101,69,103,114,97,118,101,59,69,108,101,109,101,110,
    116,59,69,109,97,99,114,59,69,109,112,116,121,83,109,97,108,108,83,113,
    117,97,114,101,59,69,109,112,116,121,86,101,114,121,83,109,97,108,108,83,
    113,117,97,114,101,59,69,111,103,111,110,59,69,111,112,102,59,69,112,115,
    105,108,111,110,59,69,113,117,97,108,59,69,113,117,97,108,84,105,108,100,
    101,59,69,113,117,105,108,105,98,114,105,117,109,59,69,115,99,114,59,69,
    115,105,109,59,69,116,97,59,69,117,109,108,69,117,109,108,59,69,120,105,
    115,116,115,59,69,120,112,111,110,101,110,116,105,97,108,69,59,70,99,121,
    59,70,102,114,59,70,105,108,108,101,100,83,109,97,108,108,83,113,117,97,
    114,101,59,70,105,108,108,101,100,86,101,114,121,83,109,97,108,108,83,113,
    117,97,114,101,59,70,111,112,102,59,70,111,114,65,108,108,59,70,111,117,
    114,105,101,114,116,114,102,59,70,115,99,114,59,71,74,99,121,59,71,84,
    71,84,59,71,97,109,109,97,59,71,97,109,109,97,100,59,71,98,114,101,
    118,101,59,71,99,101,100,105,108,59,71,99,105,114,99,59,71,99,121,59,
    71,100,111,116,59,71,102,114,59,71,103,59,71,111,112,102,59,71,114,101,
    97,116,101,114,69,113,117,97,108,59,71,114,101,97,116,101,114,69,113,117,
    97,108,76,101,115,115,59,71,114,101,97,116,101,114,70,117,108,108,69,113,
    117,97,108,59,71,114,101,97,116,101,114,71,114,101,97,116,101,114,59,71,
    114,101,97,116,101,114,76,101,115,115,59,71,114,101,97,116,101,114,83,108,
    97,110,116,69,113,117,97,108,59,71,114,101,97,116,101,114,84,105,108,100,
    101,59,71,115,99,114,59,71,116,59,72,65,82,68,99,121,59,72,97,99,
    101,107,59,72,97,116,59,72,99,105,114,99,59,72,102,114,59,72,105,108,
    98,101,114,116,83,112,97,99,101,59,72,111,112,102,59,72,111,114,105,122,
    111,110,116,97,108,76,105,110,101,59,72,115,99,114,59,72,115,116,114,111,
    107,59,72,117,109,112,68,111,119,110,72,117,109,112,59,72,117,109,112,69,
    113,117,97,108,59,73,69,99,121,59,73,74,108,105,103,59,73,79,99,121,
    59,73,97,99,117,116,101,73,97,99,117,116,101,59,73,99,105,114,99,73,
    99,105,114,99,59,73,99,121,59,73,100,111,116,59,73,102,114,59,73,103,
    114,97,118,101,73,103,114,97,118,101,59,73,109,59,73,109,97,99,114,59,
    73,109,97,103,105,110,97,114,121,73,59,73,109,112,108,105,101,115,59,73,
    110,116,59,73,110,116,101,103,114,97,108,59,73,110,116,101,114,115,101,99,
    116,105,111,110,59,73,110,118,105,115,105,98,108,101,67,111,109,109,97,59,
    73,110,118,105,115,105,98,108,101,84,105,109,101,115,59,73,111,103,111,110,
    59,73,111,112,102,59,73,111,116,97,59,73,115,99,114,59,73,116,105,108,
    100,101,59,73,117,107,99,121,59,73,117,109,108,73,117,109,108,59,74,99,
    105,114,99,59,74,99,121,59,74,102,114,59,74,111,112,102,59,74,115,99,
    114,59,74,115,101,114,99,121,59,74,117,107,99,121,59,75,72,99,121,59,
    75,74,99,121,59,75,97,112,112,97,59,75,99,101,100,105,108,59,75,99,
    121,59,75,102,114,59,75,111,112,102,59,75,115,99,114,59,76,74,99,121,
    59,76,84,76,84,59,76,97,99,117,116,101,59,76,97,109,98,100,97,59,
    76,97,110,103,59,76,97,112,108,97,99,101,116,114,102,59,76,97,114,114,
    59,76,99,97,114,111,110,59,76,99,101,100,105,108,59,76,99,121,59,76,
    101,102,116,65,110,103,108,101,66,114,97,99,107,101,116,59,76,101,102,116,
    65,114,114,111,119,59,76,101,102,116,65,114,114,111,119,66,97,114,59,76,
    101,102,116,65,114,114,111,119,82,105,103,104,116,65,114,114,111,119,59,76,
    101,102,116,67,101,105,108,105,110,103,59,76,101,102,116,68,111,117,98,108,
    101,66,114,97,99,107,101,116,59,76,101,102,116,68,111,119,110,84,101,101,
    86,101,99,116,111,114,59,76,101,102,116,68,111,119,110,86,101,99,116,111,
    114,59,76,101,102,116,68,111,119,110,86,101,99,116,111,114,66,97,114,59,
    76,101,102,116,70,108,111,111,114,59,76,101,102,116,82,105,103,104,116,65,
    114,114,111,119,59,76,101,102,116,82,105,103,104,116,86,101,99,116,111,114,
    59,76,101,102,116,84,101,101,59,76,101,102,116,84,101,101,65,114,114,111,
    119,59,76,101,102,116,84,101,101,86,101,99,116,111,114,59,76,101,102,116,
    84,114,105,97,110,103,108,101,59,76,101,102,116,84,114,105,97,110,103,108,
    101,66,97,114,59,76,101,102,116,84,114,105,97,110,103,108,101,69,113,117,
    97,108,59,76,101,102,116,85,112,68,111,119,110,86,101,99,116,111,114,59,
    76,101,102,116,85,112,84,101,101,86,101,99,116,111,114,59,76,101,102,116,
    85,112,86,101,99,116,111,114,59,76,101,102,116,85,112,86,101,99,116,111,
    114,66,97,114,59,76,101,102,116,86,101,99,116,111,114,59,76,101,102,116,
    86,101,99,116,111,114,66,97,114,59,76,101,102,116,97,114,114,111,119,59,
    76,101,102,116,114,105,103,104,116,97,114,114,111,119,59,76,101,115,115,69,
    113,117,97,108,71,114,101,97,116,101,114,59,76,101,115,115,70,117,108,108,
    69,113,117,97,108,59,76,101,115,115,71,114,101,97,116,101,114,59,76,101,
    115,115,76,101,115,115,59,76,101,115,115,83,108,97,110,116,69,113,117,97,
    108,59,76,101,115,115,84,105,108,100,101,59,76,102,114,59,76,108,59,76,
    108,101,102,116,97,114,114,111,119,59,76,109,105,100,111,116,59,76,111,110,
    103,76,101,102,116,65,114,114,111,119,59,76,111,110,103,76,101,102,116,82,
    105,103,104,116,65,114,114,111,119,59,76,111,110,103,82,105,103,104,116,65,
    114,114,111,119,59,76,111,110,103,108,101,102,116,97,114,114,111,119,59,76,
    111,110,103,108,101,102,116,114,105,103,104,116,97,114,114,111,119,59,76,111,
    110,103,114,105,103,104,116,97,114,114,111,119,59,76,111,112,102,59,76,111,
    119,101,114,76,101,102,116,65,114,114,111,119,59,76,111,119,101,114,82,105,
    103,104,116,65,114,114,111,119,59,76,115,99,114,59,76,115,104,59,76,115,
    116,114,111,107,59,76,116,59,77,97,112,59,77,99,121,59,77,101,100,105,
    117,109,83,112,97,99,101,59,77,101,108,108,105,110,116,114,102,59,77,102,
    114,59,77,105,110,117,115,80,108,117,115,59,77,111,112,102,59,77,115,99,
    114,59,77,117,59,78,74,99,121,59,78,97,99,117,116,101,59,78,99,97,
    114,111,110,59,78,99,101,100,105,108,59,78,99,121,59,78,101,103,97,116,
    105,118,101,77,101,100,105,117,109,83,112,97,99,101,59,78,101,103,97,116,
    105,118,101,84,104,105,99,107,83,112,97,99,101,59,78,101,103,97,116,105,
    118,101,84,104,105,110,83,112,97,99,101,59,78,101,103,97,116,105,118,101,
    86,101,114,121,84,104,105,110,83,112,97,99,101,59,78,101,115,116,101,100,
    71,114,101,97,116,101,114,71,114,101,97,116,101,114,59,78,101,115,116,101,
    100,76,101,115,115,76,101,115,115,59,78,101,119,76,105,110,101,59,78,102,
    114,59,78,111,66,114,101,97,107,59,78,111,110,66,114,101,97,107,105,110,
    103,83,112,97,99,101,59,78,111,112,102,59,78,111,116,59,78,111,116,67,
    111,110,103,114,117,101,110,116,59,78,111,116,67,117,112,67,97,112,59,78,
    111,116,68,111,117,98,108,101,86,101,114,116,105,99,97,108,66,97,114,59,
    78,111,116,69,108,101,109,101,110,116,59,78,111,116,69,113,117,97,108,59,
    78,111,116,69,113,117,97,108,84,105,108,100,101,59,78,111,116,69,120,105,
    115,116,115,59,78,111,116,71,114,101,97,116,101,114,59,78,111,116,71,114,
    101,97,116,101,114,69,113,117,97,108,59,78,111,116,71,114,101,97,116,101,
    114,70,117,108,108,69,113,117,97,108,59,78,111,116,71,114,101,97,116,101,
    114,71,114,101,97,116,101,114,59,78,111,116,71,114,101,97,116,101,114,76,
    101,115,115,59,78,111,116,71,114,101,97,116,101,114,83,108,97,110,116,69,
    113,117,97,108,59,78,111,116,71,114,101,97,116,101,114,84,105,108,100,101,
    59,78,111,116,72,117,109,112,68,111,119,110,72,117,109,112,59,78,111,116,
    72,117,109,112,69,113,117,97,108,59,78,111,116,76,101,102,116,84,114,105,
    97,110,103,108,101,59,78,111,116,76,101,102,116,84,114,105,97,110,103,108,
    101,66,97,114,59,78,111,116,76,101,102,116,84,114,105,97,110,103,108,101,
    69,113,117,97,108,59,78,111,116,76,101,115,115,59,78,111,116,76,101,115,
    115,69,113,117,97,108,59,78,111,116,76,101,115,115,71,114,101,97,116,101,
    114,59,78,111,116,76,101,115,115,76,101,115,115,59,78,111,116,76,101,115,
    115,83,108,97,110,116,69,113,117,97,108,59,78,111,116,76,101,115,115,84,
    105,108,100,101,59,78,111,116,78,101,115,116,101,100,71,114,101,97,116,101,
    114,71,114,101,97,116,101,114,59,78,111,116,78,101,115,116,101,100,76,101,
    115,115,76,101,115,115,59,78,111,116,80,114,101,99,101,100,101,115,59,78,
    111,116,80,114,101,99,101,100,101,115,69,113,117,97,108,59,78,111,116,80,
    114,101,99,101,100,101,115,83,108,97,110,116,69,113,117,97,108,59,78,111,
    116,82,101,118,101,114,115,101,69,108,101,109,101,110,116,59,78,111,116,82,
    105,103,104,116,84,114,105,97,110,103,108,101,59,78,111,116,82,105,103,104,
    116,84,114,105,97,110,103,108,101,66,97,114,59,78,111,116,82,105,103,104,
    116,84,114,105,97,110,103,108,101,69,113,117,97,108,59,78,111,116,83,113,
    117,97,114,101,83,117,98,115,101,116,59,78,111,116,83,113,117,97,114,101,
    83,117,98,115,101,116,69,113,117,97,108,59,78,111,116,83,113,117,97,114,
    101,83,117,112,101,114,115,101,116,59,78,111,116,83,113,117,97,114,101,83,
    117,112,101,114,115,101,116,69,113,117,97,108,59,78,111,116,83,117,98,115,
    101,116,59,78,111,116,83,117,98,115,101,116,69,113,117,97,108,59,78,111,
    116,83,117,99,99,101,101,100,115,59,78,111,116,83,117,99,99,101,101,100,
    115,69,113,117,97,108,59,78,111,116,83,117,99,99,101,101,100,115,83,108,
    97,110,116,69,113,117,97,108,59,78,111,116,83,117,99,99,101,101,100,115,
    84,105,108,100,101,59,78,111,116,83,117,112,101,114,115,101,116,59,78,111,
    116,83,117,112,101,114,115,101,116,69,113,117,97,108,59,78,111,116,84,105,
    108,100,101,59,78,111,116,84,105,108,100,101,69,113,117,97,108,59,78,111,
    116,84,105,108,100,101,70,117,108,108,69,113,117,97,108,59,78,111,116,84,
    105,108,100,101,84,105,108,100,101,59,78,111,116,86,101,114,116,105,99,97,
    108,66,97,114,59,78,115,99,114,59,78,116,105,108,100,101,78,116,105,108,
    100,101,59,78,117,59,79,69,108,105,103,59,79,97,99,117,116,101,79,97,
    99,117,116,101,59,79,99,105,114,99,79,99,105,114,99,59,79,99,121,59,
    79,100,98,108,97,99,59,79,102,114,59,79,103,114,97,118,101,79,103,114,
    97,118,101,59,79,109,97,99,114,59,79,109,101,103,97,59,79,109,105,99,
    114,111,110,59,79,111,112,102,59,79,112,101,110,67,117,114,108,121,68,111,
    117,98,108,101,81,117,111,116,101,59,79,112,101,110,67,117,114,108,121,81,
    117,111,116,101,59,79,114,59,79,115,99,114,59,79,115,108,97,115,104,79,
    115,108,97,115,104,59,79,116,105,108,100,101,79,116,105,108,100,101,59,79,
    116,105,109,101,115,59,79,117,109,108,79,117,109,108,59,79,118,101,114,66,
    97,114,59,79,118,101,114,66,114,97,99,101,59,79,118,101,114,66,114,97,
    99,107,101,116,59,79,118,101,114,80,97,114,101,110,116,104,101,115,105,115,
    59,80,97,114,116,105,97,108,68,59,80,99,121,59,80,102,114,59,80,104,
    105,59,80,105,59,80,108,117,115,77,105,110,117,115,59,80,111,105,110,99,
    97,114,101,112,108,97,110,101,59,80,111,112,102,59,80,114,59,80,114,101,
    99,101,100,101,115,59,80,114,101,99,101,100,101,115,69,113,117,97,108,59,
    80,114,101,99,101,100,101,115,83,108,97,110,116,69,113,117,97,108,59,80,
    114,101,99,101,100,101,115,84,105,108,100,101,59,80,114,105,109,101,59,80,
    114,111,100,117,99,116,59,80,114,111,112,111,114,116,105,111,110,59,80,114,
    111,112,111,114,116,105,111,110,97,108,59,80,115,99,114,59,80,115,105,59,
    81,85,79,84,81,85,79,84,59,81,102,114,59,81,111,112,102,59,81,115,
    99,114,59,82,66,97,114,114,59,82,69,71,82,69,71,59,82,97,99,117,
    116,101,59,82,97,110,103,59,82,97,114,114,59,82,97,114,114,116,108,59,
    82,99,97,114,111,110,59,82,99,101,100,105,108,59,82,99,121,59,82,101,
    59,82,101,118,101,114,115,101,69,108,101,109,101,110,116,59,82,101,118,101,
    114,115,101,69,113,117,105,108,105,98,114,105,117,109,59,82,101,118,101,114,
    115,101,85,112,69,113,117,105,108,105,98,114,105,117,109,59,82,102,114,59,
    82,104,111,59,82,105,103,104,116,65,110,103,108,101,66,114,97,99,107,101,
    116,59,82,105,103,104,116,65,114,114,111,119,59,82,105,103,104,116,65,114,
    114,111,119,66,97,114,59,82,105,103,104,116,65,114,114,111,119,76,101,102,
    116,65,114,114,111,119,59,82,105,103,104,116,67,101,105,108,105,110,103,59,
    82,105,103,104,116,68,111,117,98,108,101,66,114,97,99,107,101,116,59,82,
    105,103,104,116,68,111,119,110,84,101,101,86,101,99,116,111,114,59,82,105,
    103,104,116,68,111,119,110,86,101,99,116,111,114,59,82,105,103,104,116,68,
    111,119,110,86,101,99,116,111,114,66,97,114,59,82,105,103,104,116,70,108,
    111,111,114,59,82,105,103,104,116,84,101,101,59,82,105,103,104,116,84,101,
    101,65,114,114,111,119,59,82,105,103,104,116,84,101,101,86,101,99,116,111,
    114,59,82,105,103,104,116,84,114,105,97,110,103,108,101,59,82,105,103,104,
    116,84,114,105,97,110,103,108,101,66,97,114,59,82,105,103,104,116,84,114,
    105,97,110,103,108,101,69,113,117,97,108,59,82,105,103,104,116,85,112,68,
    111,119,110,86,101,99,116,111,114,59,82,105,103,104,116,85,112,84,101,101,
    86,101,99,116,111,114,59,82,105,103,104,116,85,112,86,101,99,116,111,114,
    59,82,105,103,104,116,85,112,86,101,99,116,111,114,66,97,114,59,82,105,
    103,104,116,86,101,99,116,111,114,59,82,105,103,104,116,86,101,99,116,111,
    114,66,97,114,59,82,105,103,104,116,97,114,114,111,119,59,82,111,112,102,
    59,82,111,117,110,100,73,109,112,108,105,101,115,59,82,114,105,103,104,116,
    97,114,114,111,119,59,82,115,99,114,59,82,115,104,59,82,117,108,101,68,
    101,108,97,121,101,100,59,83,72,67,72,99,121,59,83,72,99,121,59,83,
    79,70,84,99,121,59,83,97,99,117,116,101,59,83,99,59,83,99,97,114,
    111,110,59,83,99,101,100,105,108,59,83,99,105,114,99,59,83,99,121,59,
    83,102,114,59,83,104,111,114,116,68,111,119,110,65,114,114,111,119,59,83,
    104,111,114,116,76,101,102,116,65,114,114,111,119,59,83,104,111,114,116,82,
    105,103,104,116,65,114,114,111,119,59,83,104,111,114,116,85,112,65,114,114,
    111,119,59,83,105,103,109,97,59,83,109,97,108,108,67,105,114,99,108,101,
    59,83,111,112,102,59,83,113,114,116,59,83,113,117,97,114,101,59,83,113,
    117,97,114,101,73,110,116,101,114,115,101,99,116,105,111,110,59,83,113,117,
    97,114,101,83,117,98,115,101,116,59,83,113,117,97,114,101,83,117,98,115,
    101,116,69,113,117,97,108,59,83,113,117,97,114,101,83,117,112,101,114,115,
    101,116,59,83,113,117,97,114,101,83,117,112,101,114,115,101,116,69,113,117,
    97,108,59,83,113,117,97,114,101,85,110,105,111,110,59,83,115,99,114,59,
    83,116,97,114,59,83,117,98,59,83,117,98,115,101,116,59,83,117,98,115,
    101,116,69,113,117,97,108,59,83,117,99,99,101,101,100,115,59,83,117,99,
    99,101,101,100,115,69,113,117,97,108,59,83,117,99,99,101,101,100,115,83,
    108,97,110,116,69,113,117,97,108,59,83,117,99,99,101,101,100,115,84,105,
    108,100,101,59,83,117,99,104,84,104,97,116,59,83,117,109,59,83,117,112,
    59,83,117,112,101,114,115,101,116,59,83,117,112,101,114,115,101,116,69,113,
    117,97,108,59,83,117,112,115,101,116,59,84,72,79,82,78,84,72,79,82,
    78,59,84,82,65,68,69,59,84,83,72,99,121,59,84,83,99,121,59,84,
    97,98,59,84,97,117,59,84,99,97,114,111,110,59,84,99,101,100,105,108,
    59,84,99,121,59,84,102,114,59,84,104,101,114,101,102,111,114,101,59,84,
    104,101,116,97,59,84,104,105,99,107,83,112,97,99,101,59,84,104,105,110,
    83,112,97,99,101,59,84,105,108,100,101,59,84,105,108,100,101,69,113,117,
    97,108,59,84,105,108,100,101,70,117,108,108,69,113,117,97,108,59,84,105,
    108,100,101,84,105,108,100,101,59,84,111,112,102,59,84,114,105,112,108,101,
    68,111,116,59,84,115,99,114,59,84,115,116,114,111,107,59,85,97,99,117,
    116,101,85,97,99,117,116,101,59,85,97,114,114,59,85,97,114,114,111,99,
    105,114,59,85,98,114,99,121,59,85,98,114,101,118,101,59,85,99,105,114,
    99,85,99,105,114,99,59,85,99,121,59,85,100,98,108,97,99,59,85,102,
    114,59,85,103,114,97,118,101,85,103,114,97,118,101,59,85,109,97,99,114,
    59,85,110,100,101,114,66,97,114,59,85,110,100,101,114,66,114,97,99,101,
    59,85,110,100,101,114,66,114,97,99,107,101,116,59,85,110,100,101,114,80,
    97,114,101,110,116,104,101,115,105,115,59,85,110,105,111,110,59,85,110,105,
    111,110,80,108,117,115,59,85,111,103,111,110,59,85,111,112,102,59,85,112,
    65,114,114,111,119,59,85,112,65,114,114,111,119,66,97,114,59,85,112,65,
    114,114,111,119,68,111,119,110,65,114,114,111,119,59,85,112,68,111,119,110,
    65,114,114,111,119,59,85,112,69,113,117,105,108,105,98,114,105,117,109,59,
    85,112,84,101,101,59,85,112,84,101,101,65,114,114,111,119,59,85,112,97,
    114,114,111,119,59,85,112,100,111,119,110,97,114,114,111,119,59,85,112,112,
    101,114,76,101,102,116,65,114,114,111,119,59,85,112,112,101,114,82,105,103,
    104,116,65,114,114,111,119,59,85,112,115,105,59,85,112,115,105,108,111,110,
    59,85,114,105,110,103,59,85,115,99,114,59,85,116,105,108,100,101,59,85,
    117,109,108,85,117,109,108,59,86,68,97,115,104,59,86,98,97,114,59,86,
    99,121,59,86,100,97,115,104,59,86,100,97,115,104,108,59,86,101,101,59,
    86,101,114,98,97,114,59,86,101,114,116,59,86,101,114,116,105,99,97,108,
    66,97,114,59,86,101,114,116,105,99,97,108,76,105,110,101,59,86,101,114,
    116,105,99,97,108,83,101,112,97,114,97,116,111,114,59,86,101,114,116,105,
    99,97,108,84,105,108,100,101,59,86,101,114,121,84,104,105,110,83,112,97,
    99,101,59,86,102,114,59,86,111,112,102,59,86,115,99,114,59,86,118,100,
    97,115,104,59,87,99,105,114,99,59,87,101,100,103,101,59,87,102,114,59,
    87,111,112,102,59,87,115,99,114,59,88,102,114,59,88,105,59,88,111,112,
    102,59,88,115,99,114,59,89,65,99,121,59,89,73,99,121,59,89,85,99,
    121,59,89,97,99,117,116,101,89,97,99,117,116,101,59,89,99,105,114,99,
    59,89,99,121,59,89,102,114,59,89,111,112,102,59,89,115,99,114,59,89,
    117,109,108,59,90,72,99,121,59,90,97,99,117,116,101,59,90,99,97,114,
    111,110,59,90,99,121,59,90,100,111,116,59,90,101,114,111,87,105,100,116,
    104,83,112,97,99,101,59,90,101,116,97,59,90,102,114,59,90,111,112,102,
    59,90,115,99,114,59,97,97,99,117,116,101,97,97,99,117,116,101,59,97,
    98,114,101,118,101,59,97,99,59,97,99,69,59,97,99,100,59,97,99,105,
    114,99,97,99,105,114,99,59,97,99,117,116,101,97,99,117,116,101,59,97,
    99,121,59,97,101,108,105,103,97,101,108,105,103,59,97,102,59,97,102,114,
    59,97,103,114,97,118,101,97,103,114,97,118,101,59,97,108,101,102,115,121,
    109,59,97,108,101,112,104,59,97,108,112,104,97,59,97,109,97,99,114,59,
    97,109,97,108,103,59,97,109,112,97,109,112,59,97,110,100,59,97,110,100,
    97,110,100,59,97,110,100,100,59,97,110,100,115,108,111,112,101,59,97,110,
    100,118,59,97,110,103,59,97,110,103,101,59,97,110,103,108,101,59,97,110,
    103,109,115,100,59,97,110,103,109,115,100,97,97,59,97,110,103,109,115,100,
    97,98,59,97,110,103,109,115,100,97,99,59,97,110,103,109,115,100,97,100,
    59,97,110,103,109,115,100,97,101,59,97,110,103,109,115,100,97,102,59,97,
    110,103,109,115,100,97,103,59,97,110,103,109,115,100,97,104,59,97,110,103,
    114,116,59,97,110,103,114,116,118,98,59,97,110,103,114,116,118,98,100,59,
    97,110,103,115,112,104,59,97,110,103,115,116,59,97,110,103,122,97,114,114,
    59,97,111,103,111,110,59,97,111,112,102,59,97,112,59,97,112,69,59,97,
    112,97,99,105,114,59,97,112,101,59,97,112,105,100,59,97,112,111,115,59,
    97,112,112,114,111,120,59,97,112,112,114,111,120,101,113,59,97,114,105,110,
    103,97,114,105,110,103,59,97,115,99,114,59,97,115,116,59,97,115,121,109,
    112,59,97,115,121,109,112,101,113,59,97,116,105,108,100,101,97,116,105,108,
    100,101,59,97,117,109,108,97,117,109,108,59,97,119,99,111,110,105,110,116,
    59,97,119,105,110,116,59,98,78,111,116,59,98,97,99,107,99,111,110,103,
    59,98,97,99,107,101,112,115,105,108,111,110,59,98,97,99,107,112,114,105,
    109,101,59,98,97,99,107,115,105,109,59,98,97,99,107,115,105,109,101,113,
    59,98,97,114,118,101,101,59,98,97,114,119,101,100,59,98,97,114,119,101,
    100,103,101,59,98,98,114,107,59,98,98,114,107,116,98,114,107,59,98,99,
    111,110,103,59,98,99,121,59,98,100,113,117,111,59,98,101,99,97,117,115,
    59,98,101,99,97,117,115,101,59,98,101,109,112,116,121,118,59,98,101,112,
    115,105,59,98,101,114,110,111,117,59,98,101,116,97,59,98,101,116,104,59,
    98,101,116,119,101,101,110,59,98,102,114,59,98,105,103,99,97,112,59,98,
    105,103,99,105,114,99,59,98,105,103,99,117,112,59,98,105,103,111,100,111,
    116,59,98,105,103,111,112,108,117,115,59,98,105,103,111,116,105,109,101,115,
    59,98,105,103,115,113,99,117,112,59,98,105,103,115,116,97,114,59,98,105,
    103,116,114,105,97,110,103,108,101,100,111,119,110,59,98,105,103,116,114,105,
    97,110,103,108,101,117,112,59,98,105,103,117,112,108,117,115,59,98,105,103,
    118,101,101,59,98,105,103,119,101,100,103,101,59,98,107,97,114,111,119,59,
    98,108,97,99,107,108,111,122,101,110,103,101,59,98,108,97,99,107,115,113,
    117,97,114,101,59,98,108,97,99,107,116,114,105,97,110,103,108,101,59,98,
    108,97,99,107,116,114,105,97,110,103,108,101,100,111,119,110,59,98,108,97,
    99,107,116,114,105,97,110,103,108,101,108,101,102,116,59,98,108,97,99,107,
    116,114,105,97,110,103,108,101,114,105,103,104,116,59,98,108,97,110,107,59,
    98,108,107,49,50,59,98,108,107,49,52,59,98,108,107,51,52,59,98,108,
    111,99,107,59,98,110,101,59,98,110,101,113,117,105,118,59,98,110,111,116,
    59,98,111,112,102,59,98,111,116,59,98,111,116,116,111,109,59,98,111,119,
    116,105,101,59,98,111,120,68,76,59,98,111,120,68,82,59,98,111,120,68,
    108,59,98,111,120,68,114,59,98,111,120,72,59,98,111,120,72,68,59,98,
    111,120,72,85,59,98,111,120,72,100,59,98,111,120,72,117,59,98,111,120,
    85,76,59,98,111,120,85,82,59,98,111,120,85,108,59,98,111,120,85,114,
    59,98,111,120,86,59,98,111,120,86,72,59,98,111,120,86,76,59,98,111,
    120,86,82,59,98,111,120,86,104,59,98,111,120,86,108,59,98,111,120,86,
    114,59,98,111,120,98,111,120,59,98,111,120,100,76,59,98,111,120,100,82,
    59,98,111,120,100,108,59,98,111,120,100,114,59,98,111,120,104,59,98,111,
    120,104,68,59,98,111,120,104,85,59,98,111,120,104,100,59,98,111,120,104,
    117,59,98,111,120,109,105,110,117,115,59,98,111,120,112,108,117,115,59,98,
    111,120,116,105,109,101,115,59,98,111,120,117,76,59,98,111,120,117,82,59,
    98,111,120,117,108,59,98,111,120,117,114,59,98,111,120,118,59,98,111,120,
    118,72,59,98,111,120,118,76,59,98,111,120,118,82,59,98,111,120,118,104,
    59,98,111,120,118,108,59,98,111,120,118,114,59,98,112,114,105,109,101,59,
    98,114,101,118,101,59,98,114,118,98,97,114,98,114,118,98,97,114,59,98,
    115,99,114,59,98,115,101,109,105,59,98,115,105,109,59,98,115,105,109,101,
    59,98,115,111,108,59,98,115,111,108,98,59,98,115,111,108,104,115,117,98,
    59,98,117,108,108,59,98,117,108,108,101,116,59,98,117,109,112,59,98,117,
    109,112,69,59,98,117,109,112,101,59,98,117,109,112,101,113,59,99,97,99,
    117,116,101,59,99,97,112,59,99,97,112,97,110,100,59,99,97,112,98,114,
    99,117,112,59,99,97,112,99,97,112,59,99,97,112,99,117,112,59,99,97,
    112,100,111,116,59,99,97,112,115,59,99,97,114,101,116,59,99,97,114,111,
    110,59,99,99,97,112,115,59,99,99,97,114,111,110,59,99,99,101,100,105,
    108,99,99,101,100,105,108,59,99,99,105,114,99,59,99,99,117,112,115,59,
    99,99,117,112,115,115,109,59,99,100,111,116,59,99,101,100,105,108,99,101,
    100,105,108,59,99,101,109,112,116,121,118,59,99,101,110,116,99,101,110,116,
    59,99,101,110,116,101,114,100,111,116,59,99,102,114,59,99,104,99,121,59,
    99,104,101,99,107,59,99,104,101,99,107,109,97,114,107,59,99,104,105,59,
    99,105,114,59,99,105,114,69,59,99,105,114,99,59,99,105,114,99,101,113,
    59,99,105,114,99,108,101,97,114,114,111,119,108,101,102,116,59,99,105,114,
    99,108,101,97,114,114,111,119,114,105,103,104,116,59,99,105,114,99,108,101,
    100,82,59,99,105,114,99,108,101,100,83,59,99,105,114,99,108,101,100,97,
    115,116,59,99,105,114,99,108,101,100,99,105,114,99,59,99,105,114,99,108,
    101,100,100,97,115,104,59,99,105,114,101,59,99,105,114,102,110,105,110,116,
    59,99,105,114,109,105,100,59,99,105,114,115,99,105,114,59,99,108,117,98,
    115,59,99,108,117,98,115,117,105,116,59,99,111,108,111,110,59,99,111,108,
    111,110,101,59,99,111,108,111,110,101,113,59,99,111,109,109,97,59,99,111,
    109,109,97,116,59,99,111,109,112,59,99,111,109,112,102,110,59,99,111,109,
    112,108,101,109,101,110,116,59,99,111,109,112,108,101,120,101,115,59,99,111,
    110,103,59,99,111,110,103,100,111,116,59,99,111,110,105,110,116,59,99,111,
    112,102,59,99,111,112,114,111,100,59,99,111,112,121,99,111,112,121,59,99,
    111,112,121,115,114,59,99,114,97,114,114,59,99,114,111,115,115,59,99,115,
    99,114,59,99,115,117,98,59,99,115,117,98,101,59,99,115,117,112,59,99,
    115,117,112,101,59,99,116,100,111,116,59,99,117,100,97,114,114,108,59,99,
    117,100,97,114,114,114,59,99,117,101,112,114,59,99,117,101,115,99,59,99,
    117,108,97,114,114,59,99,117,108,97,114,114,112,59,99,117,112,59,99,117,
    112,98,114,99,97,112,59,99,117,112,99,97,112,59,99,117,112,99,117,112,
    59,99,117,112,100,111,116,59,99,117,112,111,114,59,99,117,112,115,59,99,
    117,114,97,114,114,59,99,117,114,97,114,114,109,59,99,117,114,108,121,101,
    113,112,114,101,99,59,99,117,114,108,121,101,113,115,117,99,99,59,99,117,
    114,108,121,118,101,101,59,99,117,114,108,121,119,101,100,103,101,59,99,117,
    114,114,101,110,99,117,114,114,101,110,59,99,117,114,118,101,97,114,114,111,
    119,108,101,102,116,59,99,117,114,118,101,97,114,114,111,119,114,105,103,104,
    116,59,99,117,118,101,101,59,99,117,119,101,100,59,99,119,99,111,110,105,
    110,116,59,99,119,105,110,116,59,99,121,108,99,116,121,59,100,65,114,114,
    59,100,72,97,114,59,100,97,103,103,101,114,59,100,97,108,101,116,104,59,
    100,97,114,114,59,100,97,115,104,59,100,97,115,104,118,59,100,98,107,97,
    114,111,119,59,100,98,108,97,99,59,100,99,97,114,111,110,59,100,99,121,
    59,100,100,59,100,100,97,103,103,101,114,59,100,100,97,114,114,59,100,100,
    111,116,115,101,113,59,100,101,103,100,101,103,59,100,101,108,116,97,59,100,
    101,109,112,116,121,118,59,100,102,105,115,104,116,59,100,102,114,59,100,104,
    97,114,108,59,100,104,97,114,114,59,100,105,97,109,59,100,105,97,109,111,
    110,100,59,100,105,97,109,111,110,100,115,117,105,116,59,100,105,97,109,115,
    59,100,105,101,59,100,105,103,97,109,109,97,59,100,105,115,105,110,59,100,
    105,118,59,100,105,118,105,100,101,100,105,118,105,100,101,59,100,105,118,105,
    100,101,111,110,116,105,109,101,115,59,100,105,118,111,110,120,59,100,106,99,
    121,59,100,108,99,111,114,110,59,100,108,99,114,111,112,59,100,111,108,108,
    97,114,59,100,111,112,102,59,100,111,116,59,100,111,116,101,113,59,100,111,
    116,101,113,100,111,116,59,100,111,116,109,105,110,117,115,59,100,111,116,112,
    108,117,115,59,100,111,116,115,113,117,97,114,101,59,100,111,117,98,108,101,
    98,97,114,119,101,100,103,101,59,100,111,119,110,97,114,114,111,119,59,100,
    111,119,110,100,111,119,110,97,114,114,111,119,115,59,100,111,119,110,104,97,
    114,112,111,111,110,108,101,102,116,59,100,111,119,110,104,97,114,112,111,111,
    110,114,105,103,104,116,59,100,114,98,107,97,114,111,119,59,100,114,99,111,
    114,110,59,100,114,99,114,111,112,59,100,115,99,114,59,100,115,99,121,59,
    100,115,111,108,59,100,115,116,114,111,107,59,100,116,100,111,116,59,100,116,
    114,105,59,100,116,114,105,102,59,100,117,97,114,114,59,100,117,104,97,114,
    59,100,119,97,110,103,108,101,59,100,122,99,121,59,100,122,105,103,114,97,
    114,114,59,101,68,68,111,116,59,101,68,111,116,59,101,97,99,117,116,101,
    101,97,99,117,116,101,59,101,97,115,116,101,114,59,101,99,97,114,111,110,
    59,101,99,105,114,59,101,99,105,114,99,101,99,105,114,99,59,101,99,111,
    108,111,110,59,101,99,121,59,101,100,111,116,59,101,101,59,101,102,68,111,
    116,59,101,102,114,59,101,103,59,101,103,114,97,118,101,101,103,114,97,118,
    101,59,101,103,115,59,101,103,115,100,111,116,59,101,108,59,101,108,105,110,
    116,101,114,115,59,101,108,108,59,101,108,115,59,101,108,115,100,111,116,59,
    101,109,97,99,114,59,101,109,112,116,121,59,101,109,112,116,121,115,101,116,
    59,101,109,112,116,121,118,59,101,109,115,112,49,51,59,101,109,115,112,49,
    52,59,101,109,115,112,59,101,110,103,59,101,110,115,112,59,101,111,103,111,
    110,59,101,111,112,102,59,101,112,97,114,59,101,112,97,114,115,108,59,101,
    112,108,117,115,59,101,112,115,105,59,101,112,115,105,108,111,110,59,101,112,
    115,105,118,59,101,113,99,105,114,99,59,101,113,99,111,108,111,110,59,101,
    113,115,105,109,59,101,113,115,108,97,110,116,103,116,114,59,101,113,115,108,
    97,110,116,108,101,115,115,59,101,113,117,97,108,115,59,101,113,117,101,115,
    116,59,101,113,117,105,118,59,101,113,117,105,118,68,68,59,101,113,118,112,
    97,114,115,108,59,101,114,68,111,116,59,101,114,97,114,114,59,101,115,99,
    114,59,101,115,100,111,116,59,101,115,105,109,59,101,116,97,59,101,116,104,
    101,116,104,59,101,117,109,108,101,117,109,108,59,101,117,114,111,59,101,120,
    99,108,59,101,120,105,115,116,59,101,120,112,101,99,116,97,116,105,111,110,
    59,101,120,112,111,110,101,110,116,105,97,108,101,59,102,97,108,108,105,110,
    103,100,111,116,115,101,113,59,102,99,121,59,102,101,109,97,108,101,59,102,
    102,105,108,105,103,59,102,102,108,105,103,59,102,102,108,108,105,103,59,102,
    102,114,59,102,105,108,105,103,59,102,106,108,105,103,59,102,108,97,116,59,
    102,108,108,105,103,59,102,108,116,110,115,59,102,110,111,102,59,102,111,112,
    102,59,102,111,114,97,108,108,59,102,111,114,107,59,102,111,114,107,118,59,
    102,112,97,114,116,105,110,116,59,102,114,97,99,49,50,102,114,97,99,49,
    50,59,102,114,97,99,49,51,59,102,114,97,99,49,52,102,114,97,99,49,
    52,59,102,114,97,99,49,53,59,102,114,97,99,49,54,59,102,114,97,99,
    49,56,59,102,114,97,99,50,51,59,102,114,97,99,50,53,59,102,114,97,
    99,51,52,102,114,97,99,51,52,59,102,114,97,99,51,53,59,102,114,97,
    99,51,56,59,102,114,97,99,52,53,59,102,114,97,99,53,54,59,102,114,
    97,99,53,56,59,102,114,97,99,55,56,59,102,114,97,115,108,59,102,114,
    111,119,110,59,102,115,99,114,59,103,69,59,103,69,108,59,103,97,99,117,
    116,101,59,103,97,109,109,97,59,103,97,109,109,97,100,59,103,97,112,59,
    103,98,114,101,118,101,59,103,99,105,114,99,59,103,99,121,59,103,100,111,
    116,59,103,101,59,103,101,108,59,103,101,113,59,103,101,113,113,59,103,101,
    113,115,108,97,110,116,59,103,101,115,59,103,101,115,99,99,59,103,101,115,
    100,111,116,59,103,101,115,100,111,116,111,59,103,101,115,100,111,116,111,108,
    59,103,101,115,108,59,103,101,115,108,101,115,59,103,102,114,59,103,103,59,
    103,103,103,59,103,105,109,101,108,59,103,106,99,121,59,103,108,59,103,108,
    69,59,103,108,97,59,103,108,106,59,103,110,69,59,103,110,97,112,59,103,
    110,97,112,112,114,111,120,59,103,110,101,59,103,110,101,113,59,103,110,101,
    113,113,59,103,110,115,105,109,59,103,111,112,102,59,103,114,97,118,101,59,
    103,115,99,114,59,103,115,105,109,59,103,115,105,109,101,59,103,115,105,109,
    108,59,103,116,103,116,59,103,116,99,99,59,103,116,99,105,114,59,103,116,
    100,111,116,59,103,116,108,80,97,114,59,103,116,113,117,101,115,116,59,103,
    116,114,97,112,112,114,111,120,59,103,116,114,97,114,114,59,103,116,114,100,
    111,116,59,103,116,114,101,113,108,101,115,115,59,103,116,114,101,113,113,108,
    101,115,115,59,103,116,114,108,101,115,115,59,103,116,114,115,105,109,59,103,
    118,101,114,116,110,101,113,113,59,103,118,110,69,59,104,65,114,114,59,104,
    97,105,114,115,112,59,104,97,108,102,59,104,97,109,105,108,116,59,104,97,
    114,100,99,121,59,104,97,114,114,59,104,97,114,114,99,105,114,59,104,97,
    114,114,119,59,104,98,97,114,59,104,99,105,114,99,59,104,101,97,114,116,
    115,59,104,101,97,114,116,115,117,105,116,59,104,101,108,108,105,112,59,104,
    101,114,99,111,110,59,104,102,114,59,104,107,115,101,97,114,111,119,59,104,
    107,115,119,97,114,111,119,59,104,111,97,114,114,59,104,111,109,116,104,116,
    59,104,111,111,107,108,101,102,116,97,114,114,111,119,59,104,111,111,107,114,
    105,103,104,116,97,114,114,111,119,59,104,111,112,102,59,104,111,114,98,97,
    114,59,104,115,99,114,59,104,115,108,97,115,104,59,104,115,116,114,111,107,
    59,104,121,98,117,108,108,59,104,121,112,104,101,110,59,105,97,99,117,116,
    101,105,97,99,117,116,101,59,105,99,59,105,99,105,114,99,105,99,105,114,
    99,59,105,99,121,59,105,101,99,121,59,105,101,120,99,108,105,101,120,99,
    108,59,105,102,102,59,105,102,114,59,105,103,114,97,118,101,105,103,114,97,
    118,101,59,105,105,59,105,105,105,105,110,116,59,105,105,105,110,116,59,105,
    105,110,102,105,110,59,105,105,111,116,97,59,105,106,108,105,103,59,105,109,
    97,99,114,59,105,109,97,103,101,59,105,109,97,103,108,105,110,101,59,105,
    109,97,103,112,97,114,116,59,105,109,97,116,104,59,105,109,111,102,59,105,
    109,112,101,100,59,105,110,59,105,110,99,97,114,101,59,105,110,102,105,110,
    59,105,110,102,105,110,116,105,101,59,105,110,111,100,111,116,59,105,110,116,
    59,105,110,116,99,97,108,59,105,110,116,101,103,101,114,115,59,105,110,116,
    101,114,99,97,108,59,105,110,116,108,97,114,104,107,59,105,110,116,112,114,
    111,100,59,105,111,99,121,59,105,111,103,111,110,59,105,111,112,102,59,105,
    111,116,97,59,105,112,114,111,100,59,105,113,117,101,115,116,105,113,117,101,
    115,116,59,105,115,99,114,59,105,115,105,110,59,105,115,105,110,69,59,105,
    115,105,110,100,111,116,59,105,115,105,110,115,59,105,115,105,110,115,118,59,
    105,115,105,110,118,59,105,116,59,105,116,105,108,100,101,59,105,117,107,99,
    121,59,105,117,109,108,105,117,109,108,59,106,99,105,114,99,59,106,99,121,
    59,106,102,114,59,106,109,97,116,104,59,106,111,112,102,59,106,115,99,114,
    59,106,115,101,114,99,121,59,106,117,107,99,121,59,107,97,112,112,97,59,
    107,97,112,112,97,118,59,107,99,101,100,105,108,59,107,99,121,59,107,102,
    114,59,107,103,114,101,101,110,59,107,104,99,121,59,107,106,99,121,59,107,
    111,112,102,59,107,115,99,114,59,108,65,97,114,114,59,108,65,114,114,59,
    108,65,116,97,105,108,59,108,66,97,114,114,59,108,69,59,108,69,103,59,
    108,72,97,114,59,108,97,99,117,116,101,59,108,97,101,109,112,116,121,118,
    59,108,97,103,114,97,110,59,108,97,109,98,100,97,59,108,97,110,103,59,
    108,97,110,103,100,59,108,97,110,103,108,101,59,108,97,112,59,108,97,113,
    117,111,108,97,113,117,111,59,108,97,114,114,59,108,97,114,114,98,59,108,
    97,114,114,98,102,115,59,108,97,114,114,102,115,59,108,97,114,114,104,107,
    59,108,97,114,114,108,112,59,108,97,114,114,112,108,59,108,97,114,114,115,
    105,109,59,108,97,114,114,116,108,59,108,97,116,59,108,97,116,97,105,108,
    59,108,97,116,101,59,108,97,116,101,115,59,108,98,97,114,114,59,108,98,
    98,114,107,59,108,98,114,97,99,101,59,108,98,114,97,99,107,59,108,98,
    114,107,101,59,108,98,114,107,115,108,100,59,108,98,114,107,115,108,117,59,
    108,99,97,114,111,110,59,108,99,101,100,105,108,59,108,99,101,105,108,59,
    108,99,117,98,59,108,99,121,59,108,100,99,97,59,108,100,113,117,111,59,
    108,100,113,117,111,114,59,108,100,114,100,104,97,114,59,108,100,114,117,115,
    104,97,114,59,108,100,115,104,59,108,101,59,108,101,102,116,97,114,114,111,
    119,59,108,101,102,116,97,114,114,111,119,116,97,105,108,59,108,101,102,116,
    104,97,114,112,111,111,110,100,111,119,110,59,108,101,102,116,104,97,114,112,
    111,111,110,117,112,59,108,101,102,116,108,101,102,116,97,114,114,111,119,115,
    59,108,101,102,116,114,105,103,104,116,97,114,114,111,119,59,108,101,102,116,
    114,105,103,104,116,97,114,114,111,119,115,59,108,101,102,116,114,105,103,104,
    116,104,97,114,112,111,111,110,115,59,108,101,102,116,114,105,103,104,116,115,
    113,117,105,103,97,114,114,111,119,59,108,101,102,116,116,104,114,101,101,116,
    105,109,101,115,59,108,101,103,59,108,101,113,59,108,101,113,113,59,108,101,
    113,115,108,97,110,116,59,108,101,115,59,108,101,115,99,99,59,108,101,115,
    100,111,116,59,108,101,115,100,111,116,111,59,108,101,115,100,111,116,111,114,
    59,108,101,115,103,59,108,101,115,103,101,115,59,108,101,115,115,97,112,112,
    114,111,120,59,108,101,115,115,100,111,116,59,108,101,115,115,101,113,103,116,
    114,59,108,101,115,115,101,113,113,103,116,114,59,108,101,115,115,103,116,114,
    59,108,101,115,115,115,105,109,59,108,102,105,115,104,116,59,108,102,108,111,
    111,114,59,108,102,114,59,108,103,59,108,103,69,59,108,104,97,114,100,59,
    108,104,97,114,117,59,108,104,97,114,117,108,59,108,104,98,108,107,59,108,
    106,99,121,59,108,108,59,108,108,97,114,114,59,108,108,99,111,114,110,101,
    114,59,108,108,104,97,114,100,59,108,108,116,114,105,59,108,109,105,100,111,
    116,59,108,109,111,117,115,116,59,108,109,111,117,115,116,97,99,104,101,59,
    108,110,69,59,108,110,97,112,59,108,110,97,112,112,114,111,120,59,108,110,
    101,59,108,110,101,113,59,108,110,101,113,113,59,108,110,115,105,109,59,108,
    111,97,110,103,59,108,111,97,114,114,59,108,111,98,114,107,59,108,111,110,
    103,108,101,102,116,97,114,114,111,119,59,108,111,110,103,108,101,102,116,114,
    105,103,104,116,97,114,114,111,119,59,108,111,110,103,109,97,112,115,116,111,
    59,108,111,110,103,114,105,103,104,116,97,114,114,111,119,59,108,111,111,112,
    97,114,114,111,119,108,101,102,116,59,108,111,111,112,97,114,114,111,119,114,
    105,103,104,116,59,108,111,112,97,114,59,108,111,112,102,59,108,111,112,108,
    117,115,59,108,111,116,105,109,101,115,59,108,111,119,97,115,116,59,108,111,
    119,98,97,114,59,108,111,122,59,108,111,122,101,110,103,101,59,108,111,122,
    102,59,108,112,97,114,59,108,112,97,114,108,116,59,108,114,97,114,114,59,
    108,114,99,111,114,110,101,114,59,108,114,104,97,114,59,108,114,104,97,114,
    100,59,108,114,109,59,108,114,116,114,105,59,108,115,97,113,117,111,59,108,
    115,99,114,59,108,115,104,59,108,115,105,109,59,108,115,105,109,101,59,108,
    115,105,109,103,59,108,115,113,98,59,108,115,113,117,111,59,108,115,113,117,
    111,114,59,108,115,116,114,111,107,59,108,116,108,116,59,108,116,99,99,59,
    108,116,99,105,114,59,108,116,100,111,116,59,108,116,104,114,101,101,59,108,
    116,105,109,101,115,59,108,116,108,97,114,114,59,108,116,113,117,101,115,116,
    59,108,116,114,80,97,114,59,108,116,114,105,59,108,116,114,105,101,59,108,
    116,114,105,102,59,108,117,114,100,115,104,97,114,59,108,117,114,117,104,97,
    114,59,108,118,101,114,116,110,101,113,113,59,108,118,110,69,59,109,68,68,
    111,116,59,109,97,99,114,109,97,99,114,59,109,97,108,101,59,109,97,108,
    116,59,109,97,108,116,101,115,101,59,109,97,112,59,109,97,112,115,116,111,
    59,109,97,112,115,116,111,100,111,119,110,59,109,97,112,115,116,111,108,101,
    102,116,59,109,97,112,115,116,111,117,112,59,109,97,114,107,101,114,59,109,
    99,111,109,109,97,59,109,99,121,59,109,100,97,115,104,59,109,101,97,115,
    117,114,101,100,97,110,103,108,101,59,109,102,114,59,109,104,111,59,109,105,
    99,114,111,109,105,99,114,111,59,109,105,100,59,109,105,100,97,115,116,59,
    109,105,100,99,105,114,59,109,105,100,100,111,116,109,105,100,100,111,116,59,
    109,105,110,117,115,59,109,105,110,117,115,98,59,109,105,110,117,115,100,59,
    109,105,110,117,115,100,117,59,109,108,99,112,59,109,108,100,114,59,109,110,
    112,108,117,115,59,109,111,100,101,108,115,59,109,111,112,102,59,109,112,59,
    109,115,99,114,59,109,115,116,112,111,115,59,109,117,59,109,117,108,116,105,
    109,97,112,59,109,117,109,97,112,59,110,71,103,59,110,71,116,59,110,71,
    116,118,59,110,76,101,102,116,97,114,114,111,119,59,110,76,101,102,116,114,
    105,103,104,116,97,114,114,111,119,59,110,76,108,59,110,76,116,59,110,76,
    116,118,59,110,82,105,103,104,116,97,114,114,111,119,59,110,86,68,97,115,
    104,59,110,86,100,97,115,104,59,110,97,98,108,97,59,110,97,99,117,116,
    101,59,110,97,110,103,59,110,97,112,59,110,97,112,69,59,110,97,112,105,
    100,59,110,97,112,111,115,59,110,97,112,112,114,111,120,59,110,97,116,117,
    114,59,110,97,116,117,114,97,108,59,110,97,116,117,114,97,108,115,59,110,
    98,115,112,110,98,115,112,59,110,98,117,109,112,59,110,98,117,109,112,101,
    59,110,99,97,112,59,110,99,97,114,111,110,59,110,99,101,100,105,108,59,
    110,99,111,110,103,59,110,99,111,110,103,100,111,116,59,110,99,117,112,59,
    110,99,121,59,110,100,97,115,104,59,110,101,59,110,101,65,114,114,59,110,
    101,97,114,104,107,59,110,101,97,114,114,59,110,101,97,114,114,111,119,59,
    110,101,100,111,116,59,110,101,113,117,105,118,59,110,101,115,101,97,114,59,
    110,101,115,105,109,59,110,101,120,105,115,116,59,110,101,120,105,115,116,115,
    59,110,102,114,59,110,103,69,59,110,103,101,59,110,103,101,113,59,110,103,
    101,113,113,59,110,103,101,113,115,108,97,110,116,59,110,103,101,115,59,110,
    103,115,105,109,59,110,103,116,59,110,103,116,114,59,110,104,65,114,114,59,
    110,104,97,114,114,59,110,104,112,97,114,59,110,105,59,110,105,115,59,110,
    105,115,100,59,110,105,118,59,110,106,99,121,59,110,108,65,114,114,59,110,
    108,69,59,110,108,97,114,114,59,110,108,100,114,59,110,108,101,59,110,108,
    101,102,116,97,114,114,111,119,59,110,108,101,102,116,114,105,103,104,116,97,
    114,114,111,119,59,110,108,101,113,59,110,108,101,113,113,59,110,108,101,113,
    115,108,97,110,116,59,110,108,101,115,59,110,108,101,115,115,59,110,108,115,
    105,109,59,110,108,116,59,110,108,116,114,105,59,110,108,116,114,105,101,59,
    110,109,105,100,59,110,111,112,102,59,110,111,116,110,111,116,59,110,111,116,
    105,110,59,110,111,116,105,110,69,59,110,111,116,105,110,100,111,116,59,110,
    111,116,105,110,118,97,59,110,111,116,105,110,118,98,59,110,111,116,105,110,
    118,99,59,110,111,116,110,105,59,110,111,116,110,105,118,97,59,110,111,116,
    110,105,118,98,59,110,111,116,110,105,118,99,59,110,112,97,114,59,110,112,
    97,114,97,108,108,101,108,59,110,112,97,114,115,108,59,110,112,97,114,116,
    59,110,112,111,108,105,110,116,59,110,112,114,59,110,112,114,99,117,101,59,
    110,112,114,101,59,110,112,114,101,99,59,110,112,114,101,99,101,113,59,110,
    114,65,114,114,59,110,114,97,114,114,59,110,114,97,114,114,99,59,110,114,
    97,114,114,119,59,110,114,105,103,104,116,97,114,114,111,119,59,110,114,116,
    114,105,59,110,114,116,114,105,101,59,110,115,99,59,110,115,99,99,117,101,
    59,110,115,99,101,59,110,115,99,114,59,110,115,104,111,114,116,109,105,100,
    59,110,115,104,111,114,116,112,97,114,97,108,108,101,108,59,110,115,105,109,
    59,110,115,105,109,101,59,110,115,105,109,101,113,59,110,115,109,105,100,59,
    110,115,112,97,114,59,110,115,113,115,117,98,101,59,110,115,113,115,117,112,
    101,59,110,115,117,98,59,110,115,117,98,69,59,110,115,117,98,101,59,110,
    115,117,98,115,101,116,59,110,115,117,98,115,101,116,101,113,59,110,115,117,
    98,115,101,116,101,113,113,59,110,115,117,99,99,59,110,115,117,99,99,101,
    113,59,110,115,117,112,59,110,115,117,112,69,59,110,115,117,112,101,59,110,
    115,117,112,115,101,116,59,110,115,117,112,115,101,116,101,113,59,110,115,117,
    112,115,101,116,101,113,113,59,110,116,103,108,59,110,116,105,108,100,101,110,
    116,105,108,100,101,59,110,116,108,103,59,110,116,114,105,97,110,103,108,101,
    108,101,102,116,59,110,116,114,105,97,110,103,108,101,108,101,102,116,101,113,
    59,110,116,114,105,97,110,103,108,101,114,105,103,104,116,59,110,116,114,105,
    97,110,103,108,101,114,105,103,104,116,101,113,59,110,117,59,110,117,109,59,
    110,117,109,101,114,111,59,110,117,109,115,112,59,110,118,68,97,115,104,59,
    110,118,72,97,114,114,59,110,118,97,112,59,110,118,100,97,115,104,59,110,
    118,103,101,59,110,118,103,116,59,110,118,105,110,102,105,110,59,110,118,108,
    65,114,114,59,110,118,108,101,59,110,118,108,116,59,110,118,108,116,114,105,
    101,59,110,118,114,65,114,114,59,110,118,114,116,114,105,101,59,110,118,115,
    105,109,59,110,119,65,114,114,59,110,119,97,114,104,107,59,110,119,97,114,
    114,59,110,119,97,114,114,111,119,59,110,119,110,101,97,114,59,111,83,59,
    111,97,99,117,116,101,111,97,99,117,116,101,59,111,97,115,116,59,111,99,
    105,114,59,111,99,105,114,99,111,99,105,114,99,59,111,99,121,59,111,100,
    97,115,104,59,111,100,98,108,97,99,59,111,100,105,118,59,111,100,111,116,
    59,111,100,115,111,108,100,59,111,101,108,105,103,59,111,102,99,105,114,59,
    111,102,114,59,111,103,111,110,59,111,103,114,97,118,101,111,103,114,97,118,
    101,59,111,103,116,59,111,104,98,97,114,59,111,104,109,59,111,105,110,116,
    59,111,108,97,114,114,59,111,108,99,105,114,59,111,108,99,114,111,115,115,
    59,111,108,105,110,101,59,111,108,116,59,111,109,97,99,114,59,111,109,101,
    103,97,59,111,109,105,99,114,111,110,59,111,109,105,100,59,111,109,105,110,
    117,115,59,111,111,112,102,59,111,112,97,114,59,111,112,101,114,112,59,111,
    112,108,117,115,59,111,114,59,111,114,97,114,114,59,111,114,100,59,111,114,
    100,101,114,59,111,114,100,101,114,111,102,59,111,114,100,102,111,114,100,102,
    59,111,114,100,109,111,114,100,109,59,111,114,105,103,111,102,59,111,114,111,
    114,59,111,114,115,108,111,112,101,59,111,114,118,59,111,115,99,114,59,111,
    115,108,97,115,104,111,115,108,97,115,104,59,111,115,111,108,59,111,116,105,
    108,100,101,111,116,105,108,100,101,59,111,116,105,109,101,115,59,111,116,105,
    109,101,115,97,115,59,111,117,109,108,111,117,109,108,59,111,118,98,97,114,
    59,112,97,114,59,112,97,114,97,112,97,114,97,59,112,97,114,97,108,108,
    101,108,59,112,97,114,115,105,109,59,112,97,114,115,108,59,112,97,114,116,
    59,112,99,121,59,112,101,114,99,110,116,59,112,101,114,105,111,100,59,112,
    101,114,109,105,108,59,112,101,114,112,59,112,101,114,116,101,110,107,59,112,
    102,114,59,112,104,105,59,112,104,105,118,59,112,104,109,109,97,116,59,112,
    104,111,110,101,59,112,105,59,112,105,116,99,104,102,111,114,107,59,112,105,
    118,59,112,108,97,110,99,107,59,112,108,97,110,99,107,104,59,112,108,97,
    110,107,118,59,112,108,117,115,59,112,108,117,115,97,99,105,114,59,112,108,
    117,115,98,59,112,108,117,115,99,105,114,59,112,108,117,115,100,111,59,112,
    108,117,115,100,117,59,112,108,117,115,101,59,112,108,117,115,109,110,112,108,
    117,115,109,110,59,112,108,117,115,115,105,109,59,112,108,117,115,116,119,111,
    59,112,109,59,112,111,105,110,116,105,110,116,59,112,111,112,102,59,112,111,
    117,110,100,112,111,117,110,100,59,112,114,59,112,114,69,59,112,114,97,112,
    59,112,114,99,117,101,59,112,114,101,59,112,114,101,99,59,112,114,101,99,
    97,112,112,114,111,120,59,112,114,101,99,99,117,114,108,121,101,113,59,112,
    114,101,99,101,113,59,112,114,101,99,110,97,112,112,114,111,120,59,112,114,
    101,99,110,101,113,113,59,112,114,101,99,110,115,105,109,59,112,114,101,99,
    115,105,109,59,112,114,105,109,101,59,112,114,105,109,101,115,59,112,114,110,
    69,59,112,114,110,97,112,59,112,114,110,115,105,109,59,112,114,111,100,59,
    112,114,111,102,97,108,97,114,59,112,114,111,102,108,105,110,101,59,112,114,
    111,102,115,117,114,102,59,112,114,111,112,59,112,114,111,112,116,111,59,112,
    114,115,105,109,59,112,114,117,114,101,108,59,112,115,99,114,59,112,115,105,
    59,112,117,110,99,115,112,59,113,102,114,59,113,105,110,116,59,113,111,112,
    102,59,113,112,114,105,109,101,59,113,115,99,114,59,113,117,97,116,101,114,
    110,105,111,110,115,59,113,117,97,116,105,110,116,59,113,117,101,115,116,59,
    113,117,101,115,116,101,113,59,113,117,111,116,113,117,111,116,59,114,65,97,
    114,114,59,114,65,114,114,59,114,65,116,97,105,108,59,114,66,97,114,114,
    59,114,72,97,114,59,114,97,99,101,59,114,97,99,117,116,101,59,114,97,
    100,105,99,59,114,97,101,109,112,116,121,118,59,114,97,110,103,59,114,97,
    110,103,100,59,114,97,110,103,101,59,114,97,110,103,108,101,59,114,97,113,
    117,111,114,97,113,117,111,59,114,97,114,114,59,114,97,114,114,97,112,59,
    114,97,114,114,98,59,114,97,114,114,98,102,115,59,114,97,114,114,99,59,
    114,97,114,114,102,115,59,114,97,114,114,104,107,59,114,97,114,114,108,112,
    59,114,97,114,114,112,108,59,114,97,114,114,115,105,109,59,114,97,114,114,
    116,108,59,114,97,114,114,119,59,114,97,116,97,105,108,59,114,97,116,105,
    111,59,114,97,116,105,111,110,97,108,115,59,114,98,97,114,114,59,114,98,
    98,114,107,59,114,98,114,97,99,101,59,114,98,114,97,99,107,59,114,98,
    114,107,101,59,114,98,114,107,115,108,100,59,114,98,114,107,115,108,117,59,
    114,99,97,114,111,110,59,114,99,101,100,105,108,59,114,99,101,105,108,59,
    114,99,117,98,59,114,99,121,59,114,100,99,97,59,114,100,108,100,104,97,
    114,59,114,100,113,117,111,59,114,100,113,117,111,114,59,114,100,115,104,59,
    114,101,97,108,59,114,101,97,108,105,110,101,59,114,101,97,108,112,97,114,
    116,59,114,101,97,108,115,59,114,101,99,116,59,114,101,103,114,101,103,59,
    114,102,105,115,104,116,59,114,102,108,111,111,114,59,114,102,114,59,114,104,
    97,114,100,59,114,104,97,114,117,59,114,104,97,114,117,108,59,114,104,111,
    59,114,104,111,118,59,114,105,103,104,116,97,114,114,111,119,59,114,105,103,
    104,116,97,114,114,111,119,116,97,105,108,59,114,105,103,104,116,104,97,114,
    112,111,111,110,100,111,119,110,59,114,105,103,104,116,104,97,114,112,111,111,
    110,117,112,59,114,105,103,104,116,108,101,102,116,97,114,114,111,119,115,59,
    114,105,103,104,116,108,101,102,116,104,97,114,112,111,111,110,115,59,114,105,
    103,104,116,114,105,103,104,116,97,114,114,111,119,115,59,114,105,103,104,116,
    115,113,117,105,103,97,114,114,111,119,59,114,105,103,104,116,116,104,114,101,
    101,116,105,109,101,115,59,114,105,110,103,59,114,105,115,105,110,103,100,111,
    116,115,101,113,59,114,108,97,114,114,59,114,108,104,97,114,59,114,108,109,
    59,114,109,111,117,115,116,59,114,109,111,117,115,116,97,99,104,101,59,114,
    110,109,105,100,59,114,111,97,110,103,59,114,111,97,114,114,59,114,111,98,
    114,107,59,114,111,112,97,114,59,114,111,112,102,59,114,111,112,108,117,115,
    59,114,111,116,105,109,101,115,59,114,112,97,114,59,114,112,97,114,103,116,
    59,114,112,112,111,108,105,110,116,59,114,114,97,114,114,59,114,115,97,113,
    117,111,59,114,115,99,114,59,114,115,104,59,114,115,113,98,59,114,115,113,
    117,111,59,114,115,113,117,111,114,59,114,116,104,114,101,101,59,114,116,105,
    109,101,115,59,114,116,114,105,59,114,116,114,105,101,59,114,116,114,105,102,
    59,114,116,114,105,108,116,114,105,59,114,117,108,117,104,97,114,59,114,120,
    59,115,97,99,117,116,101,59,115,98,113,117,111,59,115,99,59,115,99,69,
    59,115,99,97,112,59,115,99,97,114,111,110,59,115,99,99,117,101,59,115,
    99,101,59,115,99,101,100,105,108,59,115,99,105,114,99,59,115,99,110,69,
    59,115,99,110,97,112,59,115,99,110,115,105,109,59,115,99,112,111,108,105,
    110,116,59,115,99,115,105,109,59,115,99,121,59,115,100,111,116,59,115,100,
    111,116,98,59,115,100,111,116,101,59,115,101,65,114,114,59,115,101,97,114,
    104,107,59,115,101,97,114,114,59,115,101,97,114,114,111,119,59,115,101,99,
    116,115,101,99,116,59,115,101,109,105,59,115,101,115,119,97,114,59,115,101,
    116,109,105,110,117,115,59,115,101,116,109,110,59,115,101,120,116,59,115,102,
    114,59,115,102,114,111,119,110,59,115,104,97,114,112,59,115,104,99,104,99,
    121,59,115,104,99,121,59,115,104,111,114,116,109,105,100,59,115,104,111,114,
    116,112,97,114,97,108,108,101,108,59,115,104,121,115,104,121,59,115,105,103,
    109,97,59,115,105,103,109,97,102,59,115,105,103,109,97,118,59,115,105,109,
    59,115,105,109,100,111,116,59,115,105,109,101,59,115,105,109,101,113,59,115,
    105,109,103,59,115,105,109,103,69,59,115,105,109,108,59,115,105,109,108,69,
    59,115,105,109,110,101,59,115,105,109,112,108,117,115,59,115,105,109,114,97,
    114,114,59,115,108,97,114,114,59,115,109,97,108,108,115,101,116,109,105,110,
    117,115,59,115,109,97,115,104,112,59,115,109,101,112,97,114,115,108,59,115,
    109,105,100,59,115,109,105,108,101,59,115,109,116,59,115,109,116,101,59,115,
    109,116,101,115,59,115,111,102,116,99,121,59,115,111,108,59,115,111,108,98,
    59,115,111,108,98,97,114,59,115,111,112,102,59,115,112,97,100,101,115,59,
    115,112,97,100,101,115,117,105,116,59,115,112,97,114,59,115,113,99,97,112,
    59,115,113,99,97,112,115,59,115,113,99,117,112,59,115,113,99,117,112,115,
    59,115,113,115,117,98,59,115,113,115,117,98,101,59,115,113,115,117,98,115,
    101,116,59,115,113,115,117,98,115,101,116,101,113,59,115,113,115,117,112,59,
    115,113,115,117,112,101,59,115,113,115,117,112,115,101,116,59,115,113,115,117,
    112,115,101,116,101,113,59,115,113,117,59,115,113,117,97,114,101,59,115,113,
    117,97,114,102,59,115,113,117,102,59,115,114,97,114,114,59,115,115,99,114,
    59,115,115,101,116,109,110,59,115,115,109,105,108,101,59,115,115,116,97,114,
    102,59,115,116,97,114,59,115,116,97,114,102,59,115,116,114,97,105,103,104,
    116,101,112,115,105,108,111,110,59,115,116,114,97,105,103,104,116,112,104,105,
    59,115,116,114,110,115,59,115,117,98,59,115,117,98,69,59,115,117,98,100,
    111,116,59,115,117,98,101,59,115,117,98,101,100,111,116,59,115,117,98,109,
    117,108,116,59,115,117,98,110,69,59,115,117,98,110,101,59,115,117,98,112,
    108,117,115,59,115,117,98,114,97,114,114,59,115,117,98,115,101,116,59,115,
    117,98,115,101,116,101,113,59,115,117,98,115,101,116,101,113,113,59,115,117,
    98,115,101,116,110,101,113,59,115,117,98,115,101,116,110,101,113,113,59,115,
    117,98,115,105,109,59,115,117,98,115,117,98,59,115,117,98,115,117,112,59,
    115,117,99,99,59,115,117,99,99,97,112,112,114,111,120,59,115,117,99,99,
    99,117,114,108,121,101,113,59,115,117,99,99,101,113,59,115,117,99,99,110,
    97,112,112,114,111,120,59,115,117,99,99,110,101,113,113,59,115,117,99,99,
    110,115,105,109,59,115,117,99,99,115,105,109,59,115,117,109,59,115,117,110,
    103,59,115,117,112,49,115,117,112,49,59,115,117,112,50,115,117,112,50,59,
    115,117,112,51,115,117,112,51,59,115,117,112,59,115,117,112,69,59,115,117,
    112,100,111,116,59,115,117,112,100,115,117,98,59,115,117,112,101,59,115,117,
    112,101,100,111,116,59,115,117,112,104,115,111,108,59,115,117,112,104,115,117,
    98,59,115,117,112,108,97,114,114,59,115,117,112,109,117,108,116,59,115,117,
    112,110,69,59,115,117,112,110,101,59,115,117,112,112,108,117,115,59,115,117,
    112,115,101,116,59,115,117,112,115,101,116,101,113,59,115,117,112,115,101,116,
    101,113,113,59,115,117,112,115,101,116,110,101,113,59,115,117,112,115,101,116,
    110,101,113,113,59,115,117,112,115,105,109,59,115,117,112,115,117,98,59,115,
    117,112,115,117,112,59,115,119,65,114,114,59,115,119,97,114,104,107,59,115,
    119,97,114,114,59,115,119,97,114,114,111,119,59,115,119,110,119,97,114,59,
    115,122,108,105,103,115,122,108,105,103,59,116,97,114,103,101,116,59,116,97,
    117,59,116,98,114,107,59,116,99,97,114,111,110,59,116,99,101,100,105,108,
    59,116,99,121,59,116,100,111,116,59,116,101,108,114,101,99,59,116,102,114,
    59,116,104,101,114,101,52,59,116,104,101,114,101,102,111,114,101,59,116,104,
    101,116,97,59,116,104,101,116,97,115,121,109,59,116,104,101,116,97,118,59,
    116,104,105,99,107,97,112,112,114,111,120,59,116,104,105,99,107,115,105,109,
    59,116,104,105,110,115,112,59,116,104,107,97,112,59,116,104,107,115,105,109,
    59,116,104,111,114,110,116,104,111,114,110,59,116,105,108,100,101,59,116,105,
    109,101,115,116,105,109,101,115,59,116,105,109,101,115,98,59,116,105,109,101,
    115,98,97,114,59,116,105,109,101,115,100,59,116,105,110,116,59,116,111,101,
    97,59,116,111,112,59,116,111,112,98,111,116,59,116,111,112,99,105,114,59,
    116,111,112,102,59,116,111,112,102,111,114,107,59,116,111,115,97,59,116,112,
    114,105,109,101,59,116,114,97,100,101,59,116,114,105,97,110,103,108,101,59,
    116,114,105,97,110,103,108,101,100,111,119,110,59,116,114,105,97,110,103,108,
    101,108,101,102,116,59,116,114,105,97,110,103,108,101,108,101,102,116,101,113,
    59,116,114,105,97,110,103,108,101,113,59,116,114,105,97,110,103,108,101,114,
    105,103,104,116,59,116,114,105,97,110,103,108,101,114,105,103,104,116,101,113,
    59,116,114,105,100,111,116,59,116,114,105,101,59,116,114,105,109,105,110,117,
    115,59,116,114,105,112,108,117,115,59,116,114,105,115,98,59,116,114,105,116,
    105,109,101,59,116,114,112,101,122,105,117,109,59,116,115,99,114,59,116,115,
    99,121,59,116,115,104,99,121,59,116,115,116,114,111,107,59,116,119,105,120,
    116,59,116,119,111,104,101,97,100,108,101,102,116,97,114,114,111,119,59,116,
    119,111,104,101,97,100,114,105,103,104,116,97,114,114,111,119,59,117,65,114,
    114,59,117,72,97,114,59,117,97,99,117,116,101,117,97,99,117,116,101,59,
    117,97,114,114,59,117,98,114,99,121,59,117,98,114,101,118,101,59,117,99,
    105,114,99,117,99,105,114,99,59,117,99,121,59,117,100,97,114,114,59,117,
    100,98,108,97,99,59,117,100,104,97,114,59,117,102,105,115,104,116,59,117,
    102,114,59,117,103,114,97,118,101,117,103,114,97,118,101,59,117,104,97,114,
    108,59,117,104,97,114,114,59,117,104,98,108,107,59,117,108,99,111,114,110,
    59,117,108,99,111,114,110,101,114,59,117,108,99,114,111,112,59,117,108,116,
    114,105,59,117,109,97,99,114,59,117,109,108,117,109,108,59,117,111,103,111,
    110,59,117,111,112,102,59,117,112,97,114,114,111,119,59,117,112,100,111,119,
    110,97,114,114,111,119,59,117,112,104,97,114,112,111,111,110,108,101,102,116,
    59,117,112,104,97,114,112,111,111,110,114,105,103,104,116,59,117,112,108,117,
    115,59,117,112,115,105,59,117,112,115,105,104,59,117,112,115,105,108,111,110,
    59,117,112,117,112,97,114,114,111,119,115,59,117,114,99,111,114,110,59,117,
    114,99,111,114,110,101,114,59,117,114,99,114,111,112,59,117,114,105,110,103,
    59,117,114,116,114,105,59,117,115,99,114,59,117,116,100,111,116,59,117,116,
    105,108,100,101,59,117,116,114,105,59,117,116,114,105,102,59,117,117,97,114,
    114,59,117,117,109,108,117,117,109,108,59,117,119,97,110,103,108,101,59,118,
    65,114,114,59,118,66,97,114,59,118,66,97,114,118,59,118,68,97,115,104,
    59,118,97,110,103,114,116,59,118,97,114,101,112,115,105,108,111,110,59,118,
    97,114,107,97,112,112,97,59,118,97,114,110,111,116,104,105,110,103,59,118,
    97,114,112,104,105,59,118,97,114,112,105,59,118,97,114,112,114,111,112,116,
    111,59,118,97,114,114,59,118,97,114,114,104,111,59,118,97,114,115,105,103,
    109,97,59,118,97,114,115,117,98,115,101,116,110,101,113,59,118,97,114,115,
    117,98,115,101,116,110,101,113,113,59,118,97,114,115,117,112,115,101,116,110,
    101,113,59,118,97,114,115,117,112,115,101,116,110,101,113,113,59,118,97,114,
    116,104,101,116,97,59,118,97,114,116,114,105,97,110,103,108,101,108,101,102,
    116,59,118,97,114,116,114,105,97,110,103,108,101,114,105,103,104,116,59,118,
    99,121,59,118,100,97,115,104,59,118,101,101,59,118,101,101,98,97,114,59,
    118,101,101,101,113,59,118,101,108,108,105,112,59,118,101,114,98,97,114,59,
    118,101,114,116,59,118,102,114,59,118,108,116,114,105,59,118,110,115,117,98,
    59,118,110,115,117,112,59,118,111,112,102,59,118,112,114,111,112,59,118,114,
    116,114,105,59,118,115,99,114,59,118,115,117,98,110,69,59,118,115,117,98,
    110,101,59,118,115,117,112,110,69,59,118,115,117,112,110,101,59,118,122,105,
    103,122,97,103,59,119,99,105,114,99,59,119,101,100,98,97,114,59,119,101,
    100,103,101,59,119,101,100,103,101,113,59,119,101,105,101,114,112,59,119,102,
    114,59,119,111,112,102,59,119,112,59,119,114,59,119,114,101,97,116,104,59,
    119,115,99,114,59,120,99,97,112,59,120,99,105,114,99,59,120,99,117,112,
    59,120,100,116,114,105,59,120,102,114,59,120,104,65,114,114,59,120,104,97,
    114,114,59,120,105,59,120,108,65,114,114,59,120,108,97,114,114,59,120,109,
    97,112,59,120,110,105,115,59,120,111,100,111,116,59,120,111,112,102,59,120,
    111,112,108,117,115,59,120,111,116,105,109,101,59,120,114,65,114,114,59,120,
    114,97,114,114,59,120,115,99,114,59,120,115,113,99,117,112,59,120,117,112,
    108,117,115,59,120,117,116,114,105,59,120,118,101,101,59,120,119,101,100,103,
    101,59,121,97,99,117,116,101,121,97,99,117,116,101,59,121,97,99,121,59,
    121,99,105,114,99,59,121,99,121,59,121,101,110,121,101,110,59,121,102,114,
    59,121,105,99,121,59,121,111,112,102,59,121,115,99,114,59,121,117,99,121,
    59,121,117,109,108,121,117,109,108,59,122,97,99,117,116,101,59,122,99,97,
    114,111,110,59,122,99,121,59,122,100,111,116,59,122,101,101,116,114,102,59,
    122,101,116,97,59,122,102,114,59,122,104,99,121,59,122,105,103,114,97,114,
    114,59,122,111,112,102,59,122,115,99,114,59,122,119,106,59,122,119,110,106,
    59,
};
static uint16_t const gal_entoff_[GAL_NENTITIES] = {
    0, 5, 11, 14, 18, 24, 31, 38, 43, 49, 53, 57,
    63, 70, 76, 82, 86, 92, 97, 111, 116, 122, 127, 134,
    140, 147, 151, 156, 166, 171, 178, 182, 190, 201, 206, 210,
    215, 221, 226, 233, 238, 242, 247, 254, 258, 279, 287, 294,
    300, 307, 313, 321, 326, 334, 344, 348, 352, 362, 374, 385,
    397, 422, 444, 460, 466, 473, 483, 490, 506, 511, 521, 553,
    559, 564, 568, 575, 578, 587, 592, 597, 602, 609, 614, 620,
    627, 631, 635, 641, 645, 662, 677, 700, 717, 734, 742, 756,
    761, 765, 772, 781, 803, 813, 829, 845, 866, 880, 900, 925,
    946, 963, 978, 992, 1010, 1028, 1038, 1051, 1068, 1078, 1098, 1116,
    1131, 1149, 1168, 1184, 1203, 1211, 1224, 1234, 1239, 1246, 1250, 1253,
    1257, 1263, 1270, 1277, 1282, 1288, 1292, 1297, 1301, 1307, 1314, 1322,
    1328, 1345, 1366, 1372, 1377, 1385, 1391, 1402, 1414, 1419, 1424, 1428,
    1432, 1437, 1444, 1457, 1461, 1465, 1483, 1505, 1510, 1517, 1528, 1533,
    1538, 1540, 1543, 1549, 1556, 1563, 1570, 1576, 1580, 1585, 1589, 1592,
    1597, 1610, 1627, 1644, 1659, 1671, 1689, 1702, 1707, 1710, 1717, 1723,
    1727, 1733, 1737, 1750, 1755, 1770, 1775, 1782, 1795, 1805, 1810, 1816,
    1821, 1827, 1834, 1839, 1845, 1849, 1854, 1858, 1864, 1871, 1874, 1880,
    1891, 1899, 1903, 1912, 1925, 1940, 1955, 1961, 1966, 1971, 1976, 1983,
    1989, 1993, 1998, 2004, 2008, 2012, 2017, 2022, 2029, 2035, 2040, 2045,
    2051, 2058, 2062, 2066, 2071, 2076, 2081, 2083, 2086, 2093, 2100, 2105,
    2116, 2121, 2128, 2135, 2139, 2156, 2166, 2179, 2199, 2211, 2229, 2247,
    2262, 2280, 2290, 2305, 2321, 2329, 2342, 2356, 2369, 2385, 2403, 2420,
    2436, 2449, 2465, 2476, 2490, 2500, 2515, 2532, 2546, 2558, 2567, 2582,
    2592, 2596, 2599, 2610, 2617, 2631, 2650, 2665, 2679, 2698, 2713, 2718,
    2733, 2749, 2754, 2758, 2765, 2768, 2772, 2776, 2788, 2798, 2802, 2812,
    2817, 2822, 2825, 2830, 2837, 2844, 2851, 2855, 2875, 2894, 2912, 2934,
    2955, 2970, 2978, 2982, 2990, 3007, 3012, 3016, 3029, 3039, 3060, 3071,
    3080, 3094, 3104, 3115, 3131, 3151, 3169, 3184, 3205, 3221, 3237, 3250,
    3266, 3285, 3306, 3314, 3327, 3342, 3354, 3372, 3385, 3409, 3427, 3439,
    3456, 3478, 3496, 3513, 3533, 3555, 3571, 3592, 3610, 3633, 3643, 3658,
    3670, 3687, 3709, 3726, 3738, 3755, 3764, 3778, 3796, 3810, 3825, 3830,
    3836, 3843, 3846, 3852, 3858, 3865, 3870, 3876, 3880, 3887, 3891, 3897,
    3904, 3910, 3916, 3924, 3929, 3950, 3965, 3968, 3973, 3979, 3986, 3992,
    3999, 4006, 4010, 4015, 4023, 4033, 4045, 4061, 4070, 4074, 4078, 4082,
    4085, 4095, 4109, 4114, 4117, 4126, 4140, 4159, 4173, 4179, 4187, 4198,
    4211, 4216, 4220, 4224, 4229, 4233, 4238, 4243, 4249, 4252, 4256, 4263,
    4268, 4273, 4280, 4287, 4294, 4298, 4301, 4316, 4335, 4356, 4360, 4364,
    4382, 4393, 4407, 4427, 4440, 4459, 4478, 4494, 4513, 4524, 4533, 4547,
    4562, 4576, 4593, 4612, 4630, 4647, 4661, 4678, 4690, 4705, 4716, 4721,
    4734, 4746, 4751, 4755, 4767, 4774, 4779, 4786, 4793, 4796, 4803, 4810,
    4816, 4820, 4824, 4839, 4854, 4870, 4883, 4889, 4901, 4906, 4911, 4918,
    4937, 4950, 4968, 4983, 5003, 5015, 5020, 5025, 5029, 5036, 5048, 5057,
    5071, 5090, 5104, 5113, 5117, 5121, 5130, 5144, 5151, 5156, 5162, 5168,
    5174, 5179, 5183, 5187, 5194, 5201, 5205, 5209, 5219, 5225, 5236, 5246,
    5252, 5263, 5278, 5289, 5294, 5304, 5309, 5316, 5322, 5329, 5334, 5343,
    5349, 5356, 5361, 5367, 5371, 5378, 5382, 5388, 5395, 5401, 5410, 5421,
    5434, 5451, 5457, 5467, 5473, 5478, 5486, 5497, 5514, 5526, 5540, 5546,
    5557, 5565, 5577, 5592, 5608, 5613, 5621, 5627, 5632, 5639, 5643, 5648,
    5654, 5659, 5663, 5669, 5676, 5680, 5687, 5692, 5704, 5717, 5735, 5749,
    5763, 5767, 5772, 5777, 5784, 5790, 5796, 5800, 5805, 5810, 5814, 5817,
    5822, 5827, 5832, 5837, 5842, 5848, 5855, 5861, 5865, 5869, 5874, 5879,
    5884, 5889, 5896, 5903, 5907, 5912, 5927, 5932, 5936, 5941, 5946, 5952,
    5959, 5966, 5969, 5973, 5977, 5982, 5988, 5993, 5999, 6003, 6008, 6014,
    6017, 6021, 6027, 6034, 6042, 6048, 6054, 6060, 6066, 6069, 6073, 6077,
    6084, 6089, 6098, 6103, 6107, 6112, 6118, 6125, 6134, 6143, 6152, 6161,
    6170, 6179, 6188, 6197, 6203, 6211, 6220, 6227, 6233, 6241, 6247, 6252,
    6255, 6259, 6266, 6270, 6275, 6280, 6287, 6296, 6301, 6307, 6312, 6316,
    6322, 6330, 6336, 6343, 6347, 6352, 6361, 6367, 6372, 6381, 6393, 6403,
    6411, 6421, 6428, 6435, 6444, 6449, 6458, 6464, 6468, 6474, 6481, 6489,
    6497, 6503, 6510, 6515, 6520, 6528, 6532, 6539, 6547, 6554, 6562, 6571,
    6581, 6590, 6598, 6614, 6628, 6637, 6644, 6653, 6660, 6673, 6685, 6699,
    6717, 6735, 6754, 6760, 6766, 6772, 6778, 6784, 6788, 6796, 6801, 6806,
    6810, 6817, 6824, 6830, 6836, 6842, 6848, 6853, 6859, 6865, 6871, 6877,
    6883, 6889, 6895, 6901, 6906, 6912, 6918, 6924, 6930, 6936, 6942, 6949,
    6955, 6961, 6967, 6973, 6978, 6984, 6990, 6996, 7002, 7011, 7019, 7028,
    7034, 7040, 7046, 7052, 7057, 7063, 7069, 7075, 7081, 7087, 7093, 7100,
    7106, 7112, 7119, 7124, 7130, 7135, 7141, 7146, 7152, 7161, 7166, 7173,
    7178, 7184, 7190, 7197, 7204, 7208, 7215, 7224, 7231, 7238, 7245, 7250,
    7256, 7262, 7268, 7275, 7281, 7288, 7294, 7300, 7308, 7313, 7318, 7324,
    7332, 7336, 7341, 7351, 7355, 7360, 7366, 7376, 7380, 7384, 7389, 7394,
    7401, 7417, 7434, 7443, 7452, 7463, 7475, 7487, 7492, 7501, 7508, 7516,
    7522, 7531, 7537, 7544, 7552, 7558, 7565, 7570, 7577, 7588, 7598, 7603,
    7611, 7618, 7623, 7630, 7634, 7639, 7646, 7652, 7658, 7663, 7668, 7674,
    7679, 7685, 7691, 7699, 7707, 7713, 7719, 7726, 7734, 7738, 7747, 7754,
    7761, 7768, 7774, 7779, 7786, 7794, 7806, 7818, 7827, 7838, 7844, 7851,
    7866, 7882, 7888, 7894, 7903, 7909, 7916, 7921, 7926, 7933, 7940, 7945,
    7950, 7956, 7964, 7970, 7977, 7981, 7984, 7992, 7998, 8006, 8009, 8013,
    8019, 8027, 8034, 8038, 8044, 8050, 8055, 8063, 8075, 8081, 8085, 8093,
    8099, 8103, 8109, 8116, 8130, 8137, 8142, 8149, 8156, 8163, 8168, 8172,
    8178, 8187, 8196, 8204, 8214, 8229, 8239, 8254, 8270, 8287, 8296, 8303,
    8310, 8315, 8320, 8325, 8332, 8338, 8343, 8349, 8355, 8361, 8369, 8374,
    8383, 8389, 8394, 8400, 8407, 8414, 8421, 8426, 8431, 8437, 8444, 8448,
    8453, 8456, 8462, 8466, 8469, 8475, 8482, 8486, 8493, 8496, 8505, 8509,
    8513, 8520, 8526, 8532, 8541, 8548, 8555, 8562, 8567, 8571, 8576, 8582,
    8587, 8592, 8599, 8605, 8610, 8618, 8624, 8631, 8639, 8645, 8656, 8668,
    8675, 8682, 8688, 8696, 8705, 8711, 8717, 8722, 8728, 8733, 8737, 8740,
    8744, 8748, 8753, 8758, 8763, 8769, 8781, 8794, 8808, 8812, 8819, 8826,
    8832, 8839, 8843, 8849, 8855, 8860, 8866, 8872, 8877, 8882, 8889, 8894,
    8900, 8909, 8915, 8922, 8929, 8935, 8942, 8949, 8956, 8963, 8970, 8977,
    8983, 8990, 8997, 9004, 9011, 9018, 9025, 9032, 9038, 9044, 9049, 9052,
    9056, 9063, 9069, 9076, 9080, 9087, 9093, 9097, 9102, 9105, 9109, 9113,
    9118, 9127, 9131, 9137, 9144, 9152, 9161, 9166, 9173, 9177, 9180, 9184,
    9190, 9195, 9198, 9202, 9206, 9210, 9214, 9219, 9228, 9232, 9237, 9243,
    9249, 9254, 9260, 9265, 9270, 9276, 9282, 9284, 9287, 9292, 9298, 9304,
    9311, 9319, 9329, 9336, 9343, 9353, 9364, 9372, 9379, 9389, 9394, 9399,
    9406, 9411, 9418, 9425, 9430, 9438, 9444, 9449, 9455, 9462, 9472, 9479,
    9486, 9490, 9499, 9508, 9514, 9521, 9535, 9550, 9555, 9562, 9567, 9574,
    9581, 9588, 9595, 9601, 9608, 9611, 9616, 9622, 9626, 9631, 9636, 9642,
    9646, 9650, 9656, 9663, 9666, 9673, 9679, 9686, 9692, 9698, 9704, 9710,
    9719, 9728, 9734, 9739, 9745, 9748, 9755, 9761, 9770, 9777, 9781, 9788,
    9797, 9806, 9815, 9823, 9828, 9834, 9839, 9844, 9850, 9856, 9863, 9868,
    9873, 9879, 9887, 9893, 9900, 9906, 9909, 9916, 9922, 9926, 9931, 9937,
    9941, 9945, 9951, 9956, 9961, 9968, 9974, 9980, 9987, 9994, 9998, 10002,
    10009, 10014, 10019, 10024, 10029, 10035, 10040, 10047, 10053, 10056, 10060, 10065,
    10072, 10081, 10088, 10095, 10100, 10106, 10113, 10117, 10122, 10128, 10133, 10139,
    10147, 10154, 10161, 10168, 10175, 10183, 10190, 10194, 10201, 10206, 10212, 10218,
    10224, 10231, 10238, 10244, 10252, 10260, 10267, 10274, 10280, 10285, 10289, 10294,
    10300, 10307, 10315, 10324, 10329, 10332, 10342, 10356, 10372, 10386, 10401, 10416,
    10432, 10450, 10470, 10485, 10489, 10493, 10498, 10507, 10511, 10517, 10524, 10532,
    10541, 10546, 10553, 10564, 10572, 10582, 10593, 10601, 10609, 10616, 10623, 10627,
    10630, 10634, 10640, 10646, 10653, 10659, 10664, 10667, 10673, 10682, 10689, 10695,
    10702, 10709, 10720, 10724, 10729, 10738, 10742, 10747, 10753, 10759, 10765, 10771,
    10777, 10791, 10810, 10821, 10836, 10850, 10865, 10871, 10876, 10883, 10891, 10898,
    10905, 10909, 10917, 10922, 10927, 10934, 10940, 10949, 10955, 10962, 10966, 10972,
    10979, 10984, 10988, 10993, 10999, 11005, 11010, 11016, 11023, 11030, 11032, 11035,
    11040, 11046, 11052, 11059, 11066, 11073, 11081, 11088, 11093, 11099, 11105, 11114,
    11122, 11132, 11137, 11143, 11147, 11152, 11157, 11162, 11170, 11174, 11181, 11192,
    11203, 11212, 11219, 11226, 11230, 11236, 11250, 11254, 11258, 11263, 11269, 11273,
    11280, 11287, 11293, 11300, 11306, 11313, 11320, 11328, 11333, 11338, 11345, 11352,
    11357, 11360, 11365, 11372, 11375, 11384, 11390, 11394, 11398, 11403, 11414, 11430,
    11434, 11438, 11443, 11455, 11462, 11469, 11475, 11482, 11487, 11491, 11496, 11502,
    11508, 11516, 11522, 11530, 11539, 11543, 11548, 11554, 11561, 11566, 11573, 11580,
    11586, 11595, 11600, 11604, 11610, 11613, 11619, 11626, 11632, 11640, 11646, 11653,
    11660, 11666, 11673, 11681, 11685, 11689, 11693, 11698, 11704, 11714, 11719, 11725,
    11729, 11734, 11740, 11746, 11752, 11755, 11759, 11764, 11768, 11773, 11779, 11783,
    11789, 11794, 11798, 11809, 11825, 11830, 11836, 11846, 11851, 11857, 11863, 11867,
    11873, 11880, 11885, 11890, 11893, 11897, 11903, 11910, 11919, 11927, 11935, 11943,
    11949, 11957, 11965, 11973, 11978, 11988, 11995, 12001, 12009, 12013, 12020, 12025,
    12031, 12039, 12045, 12051, 12058, 12065, 12077, 12083, 12090, 12094, 12101, 12106,
    12111, 12121, 12136, 12141, 12147, 12154, 12160, 12166, 12174, 12182, 12187, 12193,
    12199, 12207, 12217, 12228, 12234, 12242, 12247, 12253, 12259, 12267, 12277, 12288,
    12293, 12299, 12306, 12311, 12325, 12341, 12356, 12373, 12376, 12380, 12387, 12393,
    12400, 12407, 12412, 12419, 12424, 12429, 12437, 12444, 12449, 12454, 12462, 12469,
    12477, 12483, 12489, 12496, 12502, 12510, 12517, 12520, 12526, 12533, 12538, 12543,
    12548, 12554, 12558, 12564, 12571, 12576, 12581, 12588, 12594, 12600, 12604, 12609,
    12615, 12622, 12626, 12632, 12636, 12641, 12647, 12653, 12661, 12667, 12671, 12677,
    12683, 12691, 12696, 12703, 12708, 12713, 12719, 12725, 12728, 12734, 12738, 12744,
    12752, 12756, 12761, 12765, 12770, 12777, 12782, 12790, 12794, 12799, 12805, 12812,
    12817, 12823, 12830, 12837, 12846, 12850, 12855, 12861, 12865, 12869, 12874, 12883,
    12890, 12896, 12901, 12905, 12912, 12919, 12926, 12931, 12939, 12943, 12947, 12952,
    12959, 12965, 12968, 12978, 12982, 12989, 12997, 13004, 13009, 13018, 13024, 13032,
    13039, 13046, 13052, 13058, 13065, 13073, 13081, 13084, 13093, 13098, 13103, 13109,
    13112, 13116, 13121, 13127, 13131, 13136, 13147, 13159, 13166, 13178, 13187, 13196,
    13204, 13210, 13217, 13222, 13228, 13235, 13240, 13249, 13258, 13267, 13272, 13279,
    13285, 13292, 13297, 13301, 13308, 13312, 13317, 13322, 13329, 13334, 13346, 13354,
    13360, 13368, 13372, 13377, 13383, 13388, 13395, 13401, 13406, 13411, 13418, 13424,
    13433, 13438, 13444, 13450, 13457, 13462, 13468, 13473, 13480, 13486, 13494, 13500,
    13507, 13514, 13521, 13528, 13536, 13543, 13549, 13556, 13562, 13572, 13578, 13584,
    13591, 13598, 13604, 13612, 13620, 13627, 13634, 13640, 13645, 13649, 13654, 13662,
    13668, 13675, 13680, 13685, 13693, 13702, 13708, 13713, 13716, 13720, 13727, 13734,
    13738, 13744, 13750, 13757, 13761, 13766, 13777, 13792, 13809, 13824, 13840, 13858,
    13875, 13891, 13907, 13912, 13925, 13931, 13937, 13941, 13948, 13959, 13965, 13971,
    13977, 13983, 13989, 13994, 14001, 14009, 14014, 14021, 14030, 14036, 14043, 14048,
    14052, 14057, 14063, 14070, 14077, 14084, 14089, 14095, 14101, 14110, 14118, 14121,
    14128, 14134, 14137, 14141, 14146, 14153, 14159, 14163, 14170, 14176, 14181, 14187,
    14194, 14203, 14209, 14213, 14218, 14224, 14230, 14236, 14243, 14249, 14257, 14261,
    14266, 14271, 14278, 14287, 14293, 14298, 14302, 14309, 14315, 14322, 14327, 14336,
    14350, 14353, 14357, 14363, 14370, 14377, 14381, 14388, 14393, 14399, 14404, 14410,
    14415, 14421, 14427, 14435, 14443, 14449, 14463, 14470, 14479, 14484, 14490, 14494,
    14499, 14505, 14512, 14516, 14521, 14528, 14533, 14540, 14550, 14555, 14561, 14568,
    14574, 14581, 14587, 14594, 14603, 14614, 14620, 14627, 14636, 14647, 14651, 14658,
    14665, 14670, 14676, 14681, 14688, 14695, 14702, 14707, 14713, 14729, 14741, 14747,
    14751, 14756, 14763, 14768, 14776, 14784, 14790, 14796, 14804, 14812, 14819, 14828,
    14838, 14848, 14859, 14866, 14873, 14880, 14885, 14896, 14908, 14915, 14927, 14936,
    14945, 14953, 14957, 14962, 14966, 14971, 14975, 14980, 14984, 14989, 14993, 14998,
    15005, 15013, 15018, 15026, 15034, 15042, 15050, 15058, 15064, 15070, 15078, 15085,
    15094, 15104, 15114, 15125, 15132, 15139, 15146, 15152, 15159, 15165, 15173, 15180,
    15185, 15191, 15198, 15202, 15207, 15214, 15221, 15225, 15230, 15237, 15241, 15248,
    15258, 15264, 15273, 15280, 15292, 15301, 15308, 15314, 15321, 15326, 15332, 15338,
    15343, 15349, 15356, 15365, 15372, 15377, 15382, 15386, 15393, 15400, 15405, 15413,
    15418, 15425, 15431, 15440, 15453, 15466, 15481, 15491, 15505, 15521, 15528, 15533,
    15542, 15550, 15556, 15564, 15573, 15578, 15583, 15589, 15596, 15602, 15619, 15637,
    15642, 15647, 15653, 15660, 15665, 15671, 15678, 15683, 15689, 15693, 15699, 15706,
    15712, 15719, 15723, 15729, 15736, 15742, 15748, 15754, 15761, 15770, 15777, 15783,
    15789, 15792, 15796, 15802, 15807, 15815, 15827, 15841, 15856, 15862, 15867, 15873,
    15881, 15892, 15899, 15908, 15915, 15921, 15927, 15932, 15938, 15945, 15950, 15956,
    15962, 15966, 15971, 15979, 15984, 15989, 15995, 16001, 16008, 16019, 16028, 16039,
    16046, 16052, 16062, 16067, 16074, 16083, 16096, 16110, 16123, 16137, 16146, 16162,
    16179, 16183, 16189, 16193, 16200, 16206, 16213, 16220, 16225, 16229, 16235, 16241,
    16247, 16252, 16258, 16264, 16269, 16276, 16283, 16290, 16297, 16305, 16311, 16318,
    16324, 16331, 16338, 16342, 16347, 16350, 16353, 16360, 16365, 16370, 16376, 16381,
    16387, 16391, 16397, 16403, 16406, 16412, 16418, 16423, 16428, 16434, 16439, 16446,
    16453, 16459, 16465, 16470, 16477, 16484, 16490, 16495, 16502, 16508, 16515, 16520,
    16526, 16530, 16533, 16537, 16541, 16546, 16551, 16556, 16561, 16565, 16570, 16577,
    16584, 16588, 16593, 16600, 16605, 16609, 16614, 16622, 16627, 16632, 16636,
};
static uint8_t const gal_entlen_[GAL_NENTITIES] = {
    5, 6, 3, 4, 6, 7, 7, 5, 6, 4, 4, 6, 7, 6, 6, 4, 6, 5, 14, 5,
    6, 5, 7, 6, 7, 4, 5, 10, 5, 7, 4, 8, 11, 5, 4, 5, 6, 5, 7, 5,
    4, 5, 7, 4, 21, 8, 7, 6, 7, 6, 8, 5, 8, 10, 4, 4, 10, 12, 11, 12,
    25, 22, 16, 6, 7, 10, 7, 16, 5, 10, 32, 6, 5, 4, 7, 3, 9, 5, 5, 5,
    7, 5, 6, 7, 4, 4, 6, 4, 17, 15, 23, 17, 17, 8, 14, 5, 4, 7, 9, 22,
    10, 16, 16, 21, 14, 20, 25, 21, 17, 15, 14, 18, 18, 10, 13, 17, 10, 20, 18, 15,
    18, 19, 16, 19, 8, 13, 10, 5, 7, 4, 3, 4, 6, 7, 7, 5, 6, 4, 5, 4,
    6, 7, 8, 6, 17, 21, 6, 5, 8, 6, 11, 12, 5, 5, 4, 4, 5, 7, 13, 4,
    4, 18, 22, 5, 7, 11, 5, 5, 2, 3, 6, 7, 7, 7, 6, 4, 5, 4, 3, 5,
    13, 17, 17, 15, 12, 18, 13, 5, 3, 7, 6, 4, 6, 4, 13, 5, 15, 5, 7, 13,
    10, 5, 6, 5, 6, 7, 5, 6, 4, 5, 4, 6, 7, 3, 6, 11, 8, 4, 9, 13,
    15, 15, 6, 5, 5, 5, 7, 6, 4, 5, 6, 4, 4, 5, 5, 7, 6, 5, 5, 6,
    7, 4, 4, 5, 5, 5, 2, 3, 7, 7, 5, 11, 5, 7, 7, 4, 17, 10, 13, 20,
    12, 18, 18, 15, 18, 10, 15, 16, 8, 13, 14, 13, 16, 18, 17, 16, 13, 16, 11, 14,
    10, 15, 17, 14, 12, 9, 15, 10, 4, 3, 11, 7, 14, 19, 15, 14, 19, 15, 5, 15,
    16, 5, 4, 7, 3, 4, 4, 12, 10, 4, 10, 5, 5, 3, 5, 7, 7, 7, 4, 20,
    19, 18, 22, 21, 15, 8, 4, 8, 17, 5, 4, 13, 10, 21, 11, 9, 14, 10, 11, 16,
    20, 18, 15, 21, 16, 16, 13, 16, 19, 21, 8, 13, 15, 12, 18, 13, 24, 18, 12, 17,
    22, 18, 17, 20, 22, 16, 21, 18, 23, 10, 15, 12, 17, 22, 17, 12, 17, 9, 14, 18,
    14, 15, 5, 6, 7, 3, 6, 6, 7, 5, 6, 4, 7, 4, 6, 7, 6, 6, 8, 5,
    21, 15, 3, 5, 6, 7, 6, 7, 7, 4, 5, 8, 10, 12, 16, 9, 4, 4, 4, 3,
    10, 14, 5, 3, 9, 14, 19, 14, 6, 8, 11, 13, 5, 4, 4, 5, 4, 5, 5, 6,
    3, 4, 7, 5, 5, 7, 7, 7, 4, 3, 15, 19, 21, 4, 4, 18, 11, 14, 20, 13,
    19, 19, 16, 19, 11, 9, 14, 15, 14, 17, 19, 18, 17, 14, 17, 12, 15, 11, 5, 13,
    12, 5, 4, 12, 7, 5, 7, 7, 3, 7, 7, 6, 4, 4, 15, 15, 16, 13, 6, 12,
    5, 5, 7, 19, 13, 18, 15, 20, 12, 5, 5, 4, 7, 12, 9, 14, 19, 14, 9, 4,
    4, 9, 14, 7, 5, 6, 6, 6, 5, 4, 4, 7, 7, 4, 4, 10, 6, 11, 10, 6,
    11, 15, 11, 5, 10, 5, 7, 6, 7, 5, 9, 6, 7, 5, 6, 4, 7, 4, 6, 7,
    6, 9, 11, 13, 17, 6, 10, 6, 5, 8, 11, 17, 12, 14, 6, 11, 8, 12, 15, 16,
    5, 8, 6, 5, 7, 4, 5, 6, 5, 4, 6, 7, 4, 7, 5, 12, 13, 18, 14, 14,
    4, 5, 5, 7, 6, 6, 4, 5, 5, 4, 3, 5, 5, 5, 5, 5, 6, 7, 6, 4,
    4, 5, 5, 5, 5, 7, 7, 4, 5, 15, 5, 4, 5, 5, 6, 7, 7, 3, 4, 4,
    5, 6, 5, 6, 4, 5, 6, 3, 4, 6, 7, 8, 6, 6, 6, 6, 3, 4, 4, 7,
    5, 9, 5, 4, 5, 6, 7, 9, 9, 9, 9, 9, 9, 9, 9, 6, 8, 9, 7, 6,
    8, 6, 5, 3, 4, 7, 4, 5, 5, 7, 9, 5, 6, 5, 4, 6, 8, 6, 7, 4,
    5, 9, 6, 5, 9, 12, 10, 8, 10, 7, 7, 9, 5, 9, 6, 4, 6, 7, 8, 8,
    6, 7, 5, 5, 8, 4, 7, 8, 7, 8, 9, 10, 9, 8, 16, 14, 9, 7, 9, 7,
    13, 12, 14, 18, 18, 19, 6, 6, 6, 6, 6, 4, 8, 5, 5, 4, 7, 7, 6, 6,
    6, 6, 5, 6, 6, 6, 6, 6, 6, 6, 6, 5, 6, 6, 6, 6, 6, 6, 7, 6,
    6, 6, 6, 5, 6, 6, 6, 6, 9, 8, 9, 6, 6, 6, 6, 5, 6, 6, 6, 6,
    6, 6, 7, 6, 6, 7, 5, 6, 5, 6, 5, 6, 9, 5, 7, 5, 6, 6, 7, 7,
    4, 7, 9, 7, 7, 7, 5, 6, 6, 6, 7, 6, 7, 6, 6, 8, 5, 5, 6, 8,
    4, 5, 10, 4, 5, 6, 10, 4, 4, 5, 5, 7, 16, 17, 9, 9, 11, 12, 12, 5,
    9, 7, 8, 6, 9, 6, 7, 8, 6, 7, 5, 7, 11, 10, 5, 8, 7, 5, 7, 4,
    5, 7, 6, 6, 5, 5, 6, 5, 6, 6, 8, 8, 6, 6, 7, 8, 4, 9, 7, 7,
    7, 6, 5, 7, 8, 12, 12, 9, 11, 6, 7, 15, 16, 6, 6, 9, 6, 7, 5, 5,
    7, 7, 5, 5, 6, 8, 6, 7, 4, 3, 8, 6, 8, 3, 4, 6, 8, 7, 4, 6,
    6, 5, 8, 12, 6, 4, 8, 6, 4, 6, 7, 14, 7, 5, 7, 7, 7, 5, 4, 6,
    9, 9, 8, 10, 15, 10, 15, 16, 17, 9, 7, 7, 5, 5, 5, 7, 6, 5, 6, 6,
    6, 8, 5, 9, 6, 5, 6, 7, 7, 7, 5, 5, 6, 7, 4, 5, 3, 6, 4, 3,
    6, 7, 4, 7, 3, 9, 4, 4, 7, 6, 6, 9, 7, 7, 7, 5, 4, 5, 6, 5,
    5, 7, 6, 5, 8, 6, 7, 8, 6, 11, 12, 7, 7, 6, 8, 9, 6, 6, 5, 6,
    5, 4, 3, 4, 4, 5, 5, 5, 6, 12, 13, 14, 4, 7, 7, 6, 7, 4, 6, 6,
    5, 6, 6, 5, 5, 7, 5, 6, 9, 6, 7, 7, 6, 7, 7, 7, 7, 7, 7, 6,
    7, 7, 7, 7, 7, 7, 7, 6, 6, 5, 3, 4, 7, 6, 7, 4, 7, 6, 4, 5,
    3, 4, 4, 5, 9, 4, 6, 7, 8, 9, 5, 7, 4, 3, 4, 6, 5, 3, 4, 4,
    4, 4, 5, 9, 4, 5, 6, 6, 5, 6, 5, 5, 6, 6, 2, 3, 5, 6, 6, 7,
    8, 10, 7, 7, 10, 11, 8, 7, 10, 5, 5, 7, 5, 7, 7, 5, 8, 6, 5, 6,
    7, 10, 7, 7, 4, 9, 9, 6, 7, 14, 15, 5, 7, 5, 7, 7, 7, 7, 6, 7,
    3, 5, 6, 4, 5, 5, 6, 4, 4, 6, 7, 3, 7, 6, 7, 6, 6, 6, 6, 9,
    9, 6, 5, 6, 3, 7, 6, 9, 7, 4, 7, 9, 9, 9, 8, 5, 6, 5, 5, 6,
    6, 7, 5, 5, 6, 8, 6, 7, 6, 3, 7, 6, 4, 5, 6, 4, 4, 6, 5, 5,
    7, 6, 6, 7, 7, 4, 4, 7, 5, 5, 5, 5, 6, 5, 7, 6, 3, 4, 5, 7,
    9, 7, 7, 5, 6, 7, 4, 5, 6, 5, 6, 8, 7, 7, 7, 7, 8, 7, 4, 7,
    5, 6, 6, 6, 7, 7, 6, 8, 8, 7, 7, 6, 5, 4, 5, 6, 7, 8, 9, 5,
    3, 10, 14, 16, 14, 15, 15, 16, 18, 20, 15, 4, 4, 5, 9, 4, 6, 7, 8, 9,
    5, 7, 11, 8, 10, 11, 8, 8, 7, 7, 4, 3, 4, 6, 6, 7, 6, 5, 3, 6,
    9, 7, 6, 7, 7, 11, 4, 5, 9, 4, 5, 6, 6, 6, 6, 6, 14, 19, 11, 15,
    14, 15, 6, 5, 7, 8, 7, 7, 4, 8, 5, 5, 7, 6, 9, 6, 7, 4, 6, 7,
    5, 4, 5, 6, 6, 5, 6, 7, 7, 2, 3, 5, 6, 6, 7, 7, 7, 8, 7, 5,
    6, 6, 9, 8, 10, 5, 6, 4, 5, 5, 5, 8, 4, 7, 11, 11, 9, 7, 7, 4,
    6, 14, 4, 4, 5, 6, 4, 7, 7, 6, 7, 6, 7, 7, 8, 5, 5, 7, 7, 5,
    3, 5, 7, 3, 9, 6, 4, 4, 5, 11, 16, 4, 4, 5, 12, 7, 7, 6, 7, 5,
    4, 5, 6, 6, 8, 6, 8, 9, 4, 5, 6, 7, 5, 7, 7, 6, 9, 5, 4, 6,
    3, 6, 7, 6, 8, 6, 7, 7, 6, 7, 8, 4, 4, 4, 5, 6, 10, 5, 6, 4,
    5, 6, 6, 6, 3, 4, 5, 4, 5, 6, 4, 6, 5, 4, 11, 16, 5, 6, 10, 5,
    6, 6, 4, 6, 7, 5, 5, 3, 4, 6, 7, 9, 8, 8, 8, 6, 8, 8, 8, 5,
    10, 7, 6, 8, 4, 7, 5, 6, 8, 6, 6, 7, 7, 12, 6, 7, 4, 7, 5, 5,
    10, 15, 5, 6, 7, 6, 6, 8, 8, 5, 6, 6, 8, 10, 11, 6, 8, 5, 6, 6,
    8, 10, 11, 5, 6, 7, 5, 14, 16, 15, 17, 3, 4, 7, 6, 7, 7, 5, 7, 5,
    5, 8, 7, 5, 5, 8, 7, 8, 6, 6, 7, 6, 8, 7, 3, 6, 7, 5, 5, 5,
    6, 4, 6, 7, 5, 5, 7, 6, 6, 4, 5, 6, 7, 4, 6, 4, 5, 6, 6, 8,
    6, 4, 6, 6, 8, 5, 7, 5, 5, 6, 6, 3, 6, 4, 6, 8, 4, 5, 4, 5,
    7, 5, 8, 4, 5, 6, 7, 5, 6, 7, 7, 9, 4, 5, 6, 4, 4, 5, 9, 7,
    6, 5, 4, 7, 7, 7, 5, 8, 4, 4, 5, 7, 6, 3, 10, 4, 7, 8, 7, 5,
    9, 6, 8, 7, 7, 6, 6, 7, 8, 8, 3, 9, 5, 5, 6, 3, 4, 5, 6, 4,
    5, 11, 12, 7, 12, 9, 9, 8, 6, 7, 5, 6, 7, 5, 9, 9, 9, 5, 7, 6,
    7, 5, 4, 7, 4, 5, 5, 7, 5, 12, 8, 6, 8, 4, 5, 6, 5, 7, 6, 5,
    5, 7, 6, 9, 5, 6, 6, 7, 5, 6, 5, 7, 6, 8, 6, 7, 7, 7, 7, 8,
    7, 6, 7, 6, 10, 6, 6, 7, 7, 6, 8, 8, 7, 7, 6, 5, 4, 5, 8, 6,
    7, 5, 5, 8, 9, 6, 5, 3, 4, 7, 7, 4, 6, 6, 7, 4, 5, 11, 15, 17,
    15, 16, 18, 17, 16, 16, 5, 13, 6, 6, 4, 7, 11, 6, 6, 6, 6, 6, 5, 7,
    8, 5, 7, 9, 6, 7, 5, 4, 5, 6, 7, 7, 7, 5, 6, 6, 9, 8, 3, 7,
    6, 3, 4, 5, 7, 6, 4, 7, 6, 5, 6, 7, 9, 6, 4, 5, 6, 6, 6, 7,
    6, 8, 4, 5, 5, 7, 9, 6, 5, 4, 7, 6, 7, 5, 9, 14, 3, 4, 6, 7,
    7, 4, 7, 5, 6, 5, 6, 5, 6, 6, 8, 8, 6, 14, 7, 9, 5, 6, 4, 5,
    6, 7, 4, 5, 7, 5, 7, 10, 5, 6, 7, 6, 7, 6, 7, 9, 11, 6, 7, 9,
    11, 4, 7, 7, 5, 6, 5, 7, 7, 7, 5, 6, 16, 12, 6, 4, 5, 7, 5, 8,
    8, 6, 6, 8, 8, 7, 9, 10, 10, 11, 7, 7, 7, 5, 11, 12, 7, 12, 9, 9,
    8, 4, 5, 4, 5, 4, 5, 4, 5, 4, 5, 7, 8, 5, 8, 8, 8, 8, 8, 6,
    6, 8, 7, 9, 10, 10, 11, 7, 7, 7, 6, 7, 6, 8, 7, 5, 6, 7, 4, 5,
    7, 7, 4, 5, 7, 4, 7, 10, 6, 9, 7, 12, 9, 7, 6, 7, 5, 6, 6, 5,
    6, 7, 9, 7, 5, 5, 4, 7, 7, 5, 8, 5, 7, 6, 9, 13, 13, 15, 10, 14,
    16, 7, 5, 9, 8, 6, 8, 9, 5, 5, 6, 7, 6, 17, 18, 5, 5, 6, 7, 5,
    6, 7, 5, 6, 4, 6, 7, 6, 7, 4, 6, 7, 6, 6, 6, 7, 9, 7, 6, 6,
    3, 4, 6, 5, 8, 12, 14, 15, 6, 5, 6, 8, 11, 7, 9, 7, 6, 6, 5, 6,
    7, 5, 6, 6, 4, 5, 8, 5, 5, 6, 6, 7, 11, 9, 11, 7, 6, 10, 5, 7,
    9, 13, 14, 13, 14, 9, 16, 17, 4, 6, 4, 7, 6, 7, 7, 5, 4, 6, 6, 6,
    5, 6, 6, 5, 7, 7, 7, 7, 8, 6, 7, 6, 7, 7, 4, 5, 3, 3, 7, 5,
    5, 6, 5, 6, 4, 6, 6, 3, 6, 6, 5, 5, 6, 5, 7, 7, 6, 6, 5, 7,
    7, 6, 5, 7, 6, 7, 5, 6, 4, 3, 4, 4, 5, 5, 5, 5, 4, 5, 7, 7,
    4, 5, 7, 5, 4, 5, 8, 5, 5, 4, 5,
};
// First code point, and the second (0 for none).
static uint32_t const gal_entcp_[GAL_NENTITIES] = {
    0xc6, 0xc6, 0x26, 0x26, 0xc1, 0xc1, 0x102, 0xc2, 0xc2, 0x410,
    0x1d504, 0xc0, 0xc0, 0x391, 0x100, 0x2a53, 0x104, 0x1d538, 0x2061, 0xc5,
    0xc5, 0x1d49c, 0x2254, 0xc3, 0xc3, 0xc4, 0xc4, 0x2216, 0x2ae7, 0x2306,
    0x411, 0x2235, 0x212c, 0x392, 0x1d505, 0x1d539, 0x2d8, 0x212c, 0x224e, 0x427,
    0xa9, 0xa9, 0x106, 0x22d2, 0x2145, 0x212d, 0x10c, 0xc7, 0xc7, 0x108,
    0x2230, 0x10a, 0xb8, 0xb7, 0x212d, 0x3a7, 0x2299, 0x2296, 0x2295, 0x2297,
    0x2232, 0x201d, 0x2019, 0x2237, 0x2a74, 0x2261, 0x222f, 0x222e, 0x2102, 0x2210,
    0x2233, 0x2a2f, 0x1d49e, 0x22d3, 0x224d, 0x2145, 0x2911, 0x402, 0x405, 0x40f,
    0x2021, 0x21a1, 0x2ae4, 0x10e, 0x414, 0x2207, 0x394, 0x1d507, 0xb4, 0x2d9,
    0x2dd, 0x60, 0x2dc, 0x22c4, 0x2146, 0x1d53b, 0xa8, 0x20dc, 0x2250, 0x222f,
    0xa8, 0x21d3, 0x21d0, 0x21d4, 0x2ae4, 0x27f8, 0x27fa, 0x27f9, 0x21d2, 0x22a8,
    0x21d1, 0x21d5, 0x2225, 0x2193, 0x2913, 0x21f5, 0x311, 0x2950, 0x295e, 0x21bd,
    0x2956, 0x295f, 0x21c1, 0x2957, 0x22a4, 0x21a7, 0x21d3, 0x1d49f, 0x110, 0x14a,
    0xd0, 0xd0, 0xc9, 0xc9, 0x11a, 0xca, 0xca, 0x42d, 0x116, 0x1d508,
    0xc8, 0xc8, 0x2208, 0x112, 0x25fb, 0x25ab, 0x118, 0x1d53c, 0x395, 0x2a75,
    0x2242, 0x21cc, 0x2130, 0x2a73, 0x397, 0xcb, 0xcb, 0x2203, 0x2147, 0x424,
    0x1d509, 0x25fc, 0x25aa, 0x1d53d, 0x2200, 0x2131, 0x2131, 0x403, 0x3e, 0x3e,
    0x393, 0x3dc, 0x11e, 0x122, 0x11c, 0x413, 0x120, 0x1d50a, 0x22d9, 0x1d53e,
    0x2265, 0x22db, 0x2267, 0x2aa2, 0x2277, 0x2a7e, 0x2273, 0x1d4a2, 0x226b, 0x42a,
    0x2c7, 0x5e, 0x124, 0x210c, 0x210b, 0x210d, 0x2500, 0x210b, 0x126, 0x224e,
    0x224f, 0x415, 0x132, 0x401, 0xcd, 0xcd, 0xce, 0xce, 0x418, 0x130,
    0x2111, 0xcc, 0xcc, 0x2111, 0x12a, 0x2148, 0x21d2, 0x222c, 0x222b, 0x22c2,
    0x2063, 0x2062, 0x12e, 0x1d540, 0x399, 0x2110, 0x128, 0x406, 0xcf, 0xcf,
    0x134, 0x419, 0x1d50d, 0x1d541, 0x1d4a5, 0x408, 0x404, 0x425, 0x40c, 0x39a,
    0x136, 0x41a, 0x1d50e, 0x1d542, 0x1d4a6, 0x409, 0x3c, 0x3c, 0x139, 0x39b,
    0x27ea, 0x2112, 0x219e, 0x13d, 0x13b, 0x41b, 0x27e8, 0x2190, 0x21e4, 0x21c6,
    0x2308, 0x27e6, 0x2961, 0x21c3, 0x2959, 0x230a, 0x2194, 0x294e, 0x22a3, 0x21a4,
    0x295a, 0x22b2, 0x29cf, 0x22b4, 0x2951, 0x2960, 0x21bf, 0x2958, 0x21bc, 0x2952,
    0x21d0, 0x21d4, 0x22da, 0x2266, 0x2276, 0x2aa1, 0x2a7d, 0x2272, 0x1d50f, 0x22d8,
    0x21da, 0x13f, 0x27f5, 0x27f7, 0x27f6, 0x27f8, 0x27fa, 0x27f9, 0x1d543, 0x2199,
    0x2198, 0x2112, 0x21b0, 0x141, 0x226a, 0x2905, 0x41c, 0x205f, 0x2133, 0x1d510,
    0x2213, 0x1d544, 0x2133, 0x39c, 0x40a, 0x143, 0x147, 0x145, 0x41d, 0x200b,
    0x200b, 0x200b, 0x200b, 0x226b, 0x226a, 0xa, 0x1d511, 0x2060, 0xa0, 0x2115,
    0x2aec, 0x2262, 0x226d, 0x2226, 0x2209, 0x2260, 0x2242, 0x2204, 0x226f, 0x2271,
    0x2267, 0x226b, 0x2279, 0x2a7e, 0x2275, 0x224e, 0x224f, 0x22ea, 0x29cf, 0x22ec,
    0x226e, 0x2270, 0x2278, 0x226a, 0x2a7d, 0x2274, 0x2aa2, 0x2aa1, 0x2280, 0x2aaf,
    0x22e0, 0x220c, 0x22eb, 0x29d0, 0x22ed, 0x228f, 0x22e2, 0x2290, 0x22e3, 0x2282,
    0x2288, 0x2281, 0x2ab0, 0x22e1, 0x227f, 0x2283, 0x2289, 0x2241, 0x2244, 0x2247,
    0x2249, 0x2224, 0x1d4a9, 0xd1, 0xd1, 0x39d, 0x152, 0xd3, 0xd3, 0xd4,
    0xd4, 0x41e, 0x150, 0x1d512, 0xd2, 0xd2, 0x14c, 0x3a9, 0x39f, 0x1d546,
    0x201c, 0x2018, 0x2a54, 0x1d4aa, 0xd8, 0xd8, 0xd5, 0xd5, 0x2a37, 0xd6,
    0xd6, 0x203e, 0x23de, 0x23b4, 0x23dc, 0x2202, 0x41f, 0x1d513, 0x3a6, 0x3a0,
    0xb1, 0x210c, 0x2119, 0x2abb, 0x227a, 0x2aaf, 0x227c, 0x227e, 0x2033, 0x220f,
    0x2237, 0x221d, 0x1d4ab, 0x3a8, 0x22, 0x22, 0x1d514, 0x211a, 0x1d4ac, 0x2910,
    0xae, 0xae, 0x154, 0x27eb, 0x21a0, 0x2916, 0x158, 0x156, 0x420, 0x211c,
    0x220b, 0x21cb, 0x296f, 0x211c, 0x3a1, 0x27e9, 0x2192, 0x21e5, 0x21c4, 0x2309,
    0x27e7, 0x295d, 0x21c2, 0x2955, 0x230b, 0x22a2, 0x21a6, 0x295b, 0x22b3, 0x29d0,
    0x22b5, 0x294f, 0x295c, 0x21be, 0x2954, 0x21c0, 0x2953, 0x21d2, 0x211d, 0x2970,
    0x21db, 0x211b, 0x21b1, 0x29f4, 0x429, 0x428, 0x42c, 0x15a, 0x2abc, 0x160,
    0x15e, 0x15c, 0x421, 0x1d516, 0x2193, 0x2190, 0x2192, 0x2191, 0x3a3, 0x2218,
    0x1d54a, 0x221a, 0x25a1, 0x2293, 0x228f, 0x2291, 0x2290, 0x2292, 0x2294, 0x1d4ae,
    0x22c6, 0x22d0, 0x22d0, 0x2286, 0x227b, 0x2ab0, 0x227d, 0x227f, 0x220b, 0x2211,
    0x22d1, 0x2283, 0x2287, 0x22d1, 0xde, 0xde, 0x2122, 0x40b, 0x426, 0x9,
    0x3a4, 0x164, 0x162, 0x422, 0x1d517, 0x2234, 0x398, 0x205f, 0x2009, 0x223c,
    0x2243, 0x2245, 0x2248, 0x1d54b, 0x20db, 0x1d4af, 0x166, 0xda, 0xda, 0x219f,
    0x2949, 0x40e, 0x16c, 0xdb, 0xdb, 0x423, 0x170, 0x1d518, 0xd9, 0xd9,
    0x16a, 0x5f, 0x23df, 0x23b5, 0x23dd, 0x22c3, 0x228e, 0x172, 0x1d54c, 0x2191,
    0x2912, 0x21c5, 0x2195, 0x296e, 0x22a5, 0x21a5, 0x21d1, 0x21d5, 0x2196, 0x2197,
    0x3d2, 0x3a5, 0x16e, 0x1d4b0, 0x168, 0xdc, 0xdc, 0x22ab, 0x2aeb, 0x412,
    0x22a9, 0x2ae6, 0x22c1, 0x2016, 0x2016, 0x2223, 0x7c, 0x2758, 0x2240, 0x200a,
    0x1d519, 0x1d54d, 0x1d4b1, 0x22aa, 0x174, 0x22c0, 0x1d51a, 0x1d54e, 0x1d4b2, 0x1d51b,
    0x39e, 0x1d54f, 0x1d4b3, 0x42f, 0x407, 0x42e, 0xdd, 0xdd, 0x176, 0x42b,
    0x1d51c, 0x1d550, 0x1d4b4, 0x178, 0x416, 0x179, 0x17d, 0x417, 0x17b, 0x200b,
    0x396, 0x2128, 0x2124, 0x1d4b5, 0xe1, 0xe1, 0x103, 0x223e, 0x223e, 0x223f,
    0xe2, 0xe2, 0xb4, 0xb4, 0x430, 0xe6, 0xe6, 0x2061, 0x1d51e, 0xe0,
    0xe0, 0x2135, 0x2135, 0x3b1, 0x101, 0x2a3f, 0x26, 0x26, 0x2227, 0x2a55,
    0x2a5c, 0x2a58, 0x2a5a, 0x2220, 0x29a4, 0x2220, 0x2221, 0x29a8, 0x29a9, 0x29aa,
    0x29ab, 0x29ac, 0x29ad, 0x29ae, 0x29af, 0x221f, 0x22be, 0x299d, 0x2222, 0xc5,
    0x237c, 0x105, 0x1d552, 0x2248, 0x2a70, 0x2a6f, 0x224a, 0x224b, 0x27, 0x2248,
    0x224a, 0xe5, 0xe5, 0x1d4b6, 0x2a, 0x2248, 0x224d, 0xe3, 0xe3, 0xe4,
    0xe4, 0x2233, 0x2a11, 0x2aed, 0x224c, 0x3f6, 0x2035, 0x223d, 0x22cd, 0x22bd,
    0x2305, 0x2305, 0x23b5, 0x23b6, 0x224c, 0x431, 0x201e, 0x2235, 0x2235, 0x29b0,
    0x3f6, 0x212c, 0x3b2, 0x2136, 0x226c, 0x1d51f, 0x22c2, 0x25ef, 0x22c3, 0x2a00,
    0x2a01, 0x2a02, 0x2a06, 0x2605, 0x25bd, 0x25b3, 0x2a04, 0x22c1, 0x22c0, 0x290d,
    0x29eb, 0x25aa, 0x25b4, 0x25be, 0x25c2, 0x25b8, 0x2423, 0x2592, 0x2591, 0x2593,
    0x2588, 0x3d, 0x2261, 0x2310, 0x1d553, 0x22a5, 0x22a5, 0x22c8, 0x2557, 0x2554,
    0x2556, 0x2553, 0x2550, 0x2566, 0x2569, 0x2564, 0x2567, 0x255d, 0x255a, 0x255c,
    0x2559, 0x2551, 0x256c, 0x2563, 0x2560, 0x256b, 0x2562, 0x255f, 0x29c9, 0x2555,
    0x2552, 0x2510, 0x250c, 0x2500, 0x2565, 0x2568, 0x252c, 0x2534, 0x229f, 0x229e,
    0x22a0, 0x255b, 0x2558, 0x2518, 0x2514, 0x2502, 0x256a, 0x2561, 0x255e, 0x253c,
    0x2524, 0x251c, 0x2035, 0x2d8, 0xa6, 0xa6, 0x1d4b7, 0x204f, 0x223d, 0x22cd,
    0x5c, 0x29c5, 0x27c8, 0x2022, 0x2022, 0x224e, 0x2aae, 0x224f, 0x224f, 0x107,
    0x2229, 0x2a44, 0x2a49, 0x2a4b, 0x2a47, 0x2a40, 0x2229, 0x2041, 0x2c7, 0x2a4d,
    0x10d, 0xe7, 0xe7, 0x109, 0x2a4c, 0x2a50, 0x10b, 0xb8, 0xb8, 0x29b2,
    0xa2, 0xa2, 0xb7, 0x1d520, 0x447, 0x2713, 0x2713, 0x3c7, 0x25cb, 0x29c3,
    0x2c6, 0x2257, 0x21ba, 0x21bb, 0xae, 0x24c8, 0x229b, 0x229a, 0x229d, 0x2257,
    0x2a10, 0x2aef, 0x29c2, 0x2663, 0x2663, 0x3a, 0x2254, 0x2254, 0x2c, 0x40,
    0x2201, 0x2218, 0x2201, 0x2102, 0x2245, 0x2a6d, 0x222e, 0x1d554, 0x2210, 0xa9,
    0xa9, 0x2117, 0x21b5, 0x2717, 0x1d4b8, 0x2acf, 0x2ad1, 0x2ad0, 0x2ad2, 0x22ef,
    0x2938, 0x2935, 0x22de, 0x22df, 0x21b6, 0x293d, 0x222a, 0x2a48, 0x2a46, 0x2a4a,
    0x228d, 0x2a45, 0x222a, 0x21b7, 0x293c, 0x22de, 0x22df, 0x22ce, 0x22cf, 0xa4,
    0xa4, 0x21b6, 0x21b7, 0x22ce, 0x22cf, 0x2232, 0x2231, 0x232d, 0x21d3, 0x2965,
    0x2020, 0x2138, 0x2193, 0x2010, 0x22a3, 0x290f, 0x2dd, 0x10f, 0x434, 0x2146,
    0x2021, 0x21ca, 0x2a77, 0xb0, 0xb0, 0x3b4, 0x29b1, 0x297f, 0x1d521, 0x21c3,
    0x21c2, 0x22c4, 0x22c4, 0x2666, 0x2666, 0xa8, 0x3dd, 0x22f2, 0xf7, 0xf7,
    0xf7, 0x22c7, 0x22c7, 0x452, 0x231e, 0x230d, 0x24, 0x1d555, 0x2d9, 0x2250,
    0x2251, 0x2238, 0x2214, 0x22a1, 0x2306, 0x2193, 0x21ca, 0x21c3, 0x21c2, 0x2910,
    0x231f, 0x230c, 0x1d4b9, 0x455, 0x29f6, 0x111, 0x22f1, 0x25bf, 0x25be, 0x21f5,
    0x296f, 0x29a6, 0x45f, 0x27ff, 0x2a77, 0x2251, 0xe9, 0xe9, 0x2a6e, 0x11b,
    0x2256, 0xea, 0xea, 0x2255, 0x44d, 0x117, 0x2147, 0x2252, 0x1d522, 0x2a9a,
    0xe8, 0xe8, 0x2a96, 0x2a98, 0x2a99, 0x23e7, 0x2113, 0x2a95, 0x2a97, 0x113,
    0x2205, 0x2205, 0x2205, 0x2004, 0x2005, 0x2003, 0x14b, 0x2002, 0x119, 0x1d556,
    0x22d5, 0x29e3, 0x2a71, 0x3b5, 0x3b5, 0x3f5, 0x2256, 0x2255, 0x2242, 0x2a96,
    0x2a95, 0x3d, 0x225f, 0x2261, 0x2a78, 0x29e5, 0x2253, 0x2971, 0x212f, 0x2250,
    0x2242, 0x3b7, 0xf0, 0xf0, 0xeb, 0xeb, 0x20ac, 0x21, 0x2203, 0x2130,
    0x2147, 0x2252, 0x444, 0x2640, 0xfb03, 0xfb00, 0xfb04, 0x1d523, 0xfb01, 0x66,
    0x266d, 0xfb02, 0x25b1, 0x192, 0x1d557, 0x2200, 0x22d4, 0x2ad9, 0x2a0d, 0xbd,
    0xbd, 0x2153, 0xbc, 0xbc, 0x2155, 0x2159, 0x215b, 0x2154, 0x2156, 0xbe,
    0xbe, 0x2157, 0x215c, 0x2158, 0x215a, 0x215d, 0x215e, 0x2044, 0x2322, 0x1d4bb,
    0x2267, 0x2a8c, 0x1f5, 0x3b3, 0x3dd, 0x2a86, 0x11f, 0x11d, 0x433, 0x121,
    0x2265, 0x22db, 0x2265, 0x2267, 0x2a7e, 0x2a7e, 0x2aa9, 0x2a80, 0x2a82, 0x2a84,
    0x22db, 0x2a94, 0x1d524, 0x226b, 0x22d9, 0x2137, 0x453, 0x2277, 0x2a92, 0x2aa5,
    0x2aa4, 0x2269, 0x2a8a, 0x2a8a, 0x2a88, 0x2a88, 0x2269, 0x22e7, 0x1d558, 0x60,
    0x210a, 0x2273, 0x2a8e, 0x2a90, 0x3e, 0x3e, 0x2aa7, 0x2a7a, 0x22d7, 0x2995,
    0x2a7c, 0x2a86, 0x2978, 0x22d7, 0x22db, 0x2a8c, 0x2277, 0x2273, 0x2269, 0x2269,
    0x21d4, 0x200a, 0xbd, 0x210b, 0x44a, 0x2194, 0x2948, 0x21ad, 0x210f, 0x125,
    0x2665, 0x2665, 0x2026, 0x22b9, 0x1d525, 0x2925, 0x2926, 0x21ff, 0x223b, 0x21a9,
    0x21aa, 0x1d559, 0x2015, 0x1d4bd, 0x210f, 0x127, 0x2043, 0x2010, 0xed, 0xed,
    0x2063, 0xee, 0xee, 0x438, 0x435, 0xa1, 0xa1, 0x21d4, 0x1d526, 0xec,
    0xec, 0x2148, 0x2a0c, 0x222d, 0x29dc, 0x2129, 0x133, 0x12b, 0x2111, 0x2110,
    0x2111, 0x131, 0x22b7, 0x1b5, 0x2208, 0x2105, 0x221e, 0x29dd, 0x131, 0x222b,
    0x22ba, 0x2124, 0x22ba, 0x2a17, 0x2a3c, 0x451, 0x12f, 0x1d55a, 0x3b9, 0x2a3c,
    0xbf, 0xbf, 0x1d4be, 0x2208, 0x22f9, 0x22f5, 0x22f4, 0x22f3, 0x2208, 0x2062,
    0x129, 0x456, 0xef, 0xef, 0x135, 0x439, 0x1d527, 0x237, 0x1d55b, 0x1d4bf,
    0x458, 0x454, 0x3ba, 0x3f0, 0x137, 0x43a, 0x1d528, 0x138, 0x445, 0x45c,
    0x1d55c, 0x1d4c0, 0x21da, 0x21d0, 0x291b, 0x290e, 0x2266, 0x2a8b, 0x2962, 0x13a,
    0x29b4, 0x2112, 0x3bb, 0x27e8, 0x2991, 0x27e8, 0x2a85, 0xab, 0xab, 0x2190,
    0x21e4, 0x291f, 0x291d, 0x21a9, 0x21ab, 0x2939, 0x2973, 0x21a2, 0x2aab, 0x2919,
    0x2aad, 0x2aad, 0x290c, 0x2772, 0x7b, 0x5b, 0x298b, 0x298f, 0x298d, 0x13e,
    0x13c, 0x2308, 0x7b, 0x43b, 0x2936, 0x201c, 0x201e, 0x2967, 0x294b, 0x21b2,
    0x2264, 0x2190, 0x21a2, 0x21bd, 0x21bc, 0x21c7, 0x2194, 0x21c6, 0x21cb, 0x21ad,
    0x22cb, 0x22da, 0x2264, 0x2266, 0x2a7d, 0x2a7d, 0x2aa8, 0x2a7f, 0x2a81, 0x2a83,
    0x22da, 0x2a93, 0x2a85, 0x22d6, 0x22da, 0x2a8b, 0x2276, 0x2272, 0x297c, 0x230a,
    0x1d529, 0x2276, 0x2a91, 0x21bd, 0x21bc, 0x296a, 0x2584, 0x459, 0x226a, 0x21c7,
    0x231e, 0x296b, 0x25fa, 0x140, 0x23b0, 0x23b0, 0x2268, 0x2a89, 0x2a89, 0x2a87,
    0x2a87, 0x2268, 0x22e6, 0x27ec, 0x21fd, 0x27e6, 0x27f5, 0x27f7, 0x27fc, 0x27f6,
    0x21ab, 0x21ac, 0x2985, 0x1d55d, 0x2a2d, 0x2a34, 0x2217, 0x5f, 0x25ca, 0x25ca,
    0x29eb, 0x28, 0x2993, 0x21c6, 0x231f, 0x21cb, 0x296d, 0x200e, 0x22bf, 0x2039,
    0x1d4c1, 0x21b0, 0x2272, 0x2a8d, 0x2a8f, 0x5b, 0x2018, 0x201a, 0x142, 0x3c,
    0x3c, 0x2aa6, 0x2a79, 0x22d6, 0x22cb, 0x22c9, 0x2976, 0x2a7b, 0x2996, 0x25c3,
    0x22b4, 0x25c2, 0x294a, 0x2966, 0x2268, 0x2268, 0x223a, 0xaf, 0xaf, 0x2642,
    0x2720, 0x2720, 0x21a6, 0x21a6, 0x21a7, 0x21a4, 0x21a5, 0x25ae, 0x2a29, 0x43c,
    0x2014, 0x2221, 0x1d52a, 0x2127, 0xb5, 0xb5, 0x2223, 0x2a, 0x2af0, 0xb7,
    0xb7, 0x2212, 0x229f, 0x2238, 0x2a2a, 0x2adb, 0x2026, 0x2213, 0x22a7, 0x1d55e,
    0x2213, 0x1d4c2, 0x223e, 0x3bc, 0x22b8, 0x22b8, 0x22d9, 0x226b, 0x226b, 0x21cd,
    0x21ce, 0x22d8, 0x226a, 0x226a, 0x21cf, 0x22af, 0x22ae, 0x2207, 0x144, 0x2220,
    0x2249, 0x2a70, 0x224b, 0x149, 0x2249, 0x266e, 0x266e, 0x2115, 0xa0, 0xa0,
    0x224e, 0x224f, 0x2a43, 0x148, 0x146, 0x2247, 0x2a6d, 0x2a42, 0x43d, 0x2013,
    0x2260, 0x21d7, 0x2924, 0x2197, 0x2197, 0x2250, 0x2262, 0x2928, 0x2242, 0x2204,
    0x2204, 0x1d52b, 0x2267, 0x2271, 0x2271, 0x2267, 0x2a7e, 0x2a7e, 0x2275, 0x226f,
    0x226f, 0x21ce, 0x21ae, 0x2af2, 0x220b, 0x22fc, 0x22fa, 0x220b, 0x45a, 0x21cd,
    0x2266, 0x219a, 0x2025, 0x2270, 0x219a, 0x21ae, 0x2270, 0x2266, 0x2a7d, 0x2a7d,
    0x226e, 0x2274, 0x226e, 0x22ea, 0x22ec, 0x2224, 0x1d55f, 0xac, 0xac, 0x2209,
    0x22f9, 0x22f5, 0x2209, 0x22f7, 0x22f6, 0x220c, 0x220c, 0x22fe, 0x22fd, 0x2226,
    0x2226, 0x2afd, 0x2202, 0x2a14, 0x2280, 0x22e0, 0x2aaf, 0x2280, 0x2aaf, 0x21cf,
    0x219b, 0x2933, 0x219d, 0x219b, 0x22eb, 0x22ed, 0x2281, 0x22e1, 0x2ab0, 0x1d4c3,
    0x2224, 0x2226, 0x2241, 0x2244, 0x2244, 0x2224, 0x2226, 0x22e2, 0x22e3, 0x2284,
    0x2ac5, 0x2288, 0x2282, 0x2288, 0x2ac5, 0x2281, 0x2ab0, 0x2285, 0x2ac6, 0x2289,
    0x2283, 0x2289, 0x2ac6, 0x2279, 0xf1, 0xf1, 0x2278, 0x22ea, 0x22ec, 0x22eb,
    0x22ed, 0x3bd, 0x23, 0x2116, 0x2007, 0x22ad, 0x2904, 0x224d, 0x22ac, 0x2265,
    0x3e, 0x29de, 0x2902, 0x2264, 0x3c, 0x22b4, 0x2903, 0x22b5, 0x223c, 0x21d6,
    0x2923, 0x2196, 0x2196, 0x2927, 0x24c8, 0xf3, 0xf3, 0x229b, 0x229a, 0xf4,
    0xf4, 0x43e, 0x229d, 0x151, 0x2a38, 0x2299, 0x29bc, 0x153, 0x29bf, 0x1d52c,
    0x2db, 0xf2, 0xf2, 0x29c1, 0x29b5, 0x3a9, 0x222e, 0x21ba, 0x29be, 0x29bb,
    0x203e, 0x29c0, 0x14d, 0x3c9, 0x3bf, 0x29b6, 0x2296, 0x1d560, 0x29b7, 0x29b9,
    0x2295, 0x2228, 0x21bb, 0x2a5d, 0x2134, 0x2134, 0xaa, 0xaa, 0xba, 0xba,
    0x22b6, 0x2a56, 0x2a57, 0x2a5b, 0x2134, 0xf8, 0xf8, 0x2298, 0xf5, 0xf5,
    0x2297, 0x2a36, 0xf6, 0xf6, 0x233d, 0x2225, 0xb6, 0xb6, 0x2225, 0x2af3,
    0x2afd, 0x2202, 0x43f, 0x25, 0x2e, 0x2030, 0x22a5, 0x2031, 0x1d52d, 0x3c6,
    0x3d5, 0x2133, 0x260e, 0x3c0, 0x22d4, 0x3d6, 0x210f, 0x210e, 0x210f, 0x2b,
    0x2a23, 0x229e, 0x2a22, 0x2214, 0x2a25, 0x2a72, 0xb1, 0xb1, 0x2a26, 0x2a27,
    0xb1, 0x2a15, 0x1d561, 0xa3, 0xa3, 0x227a, 0x2ab3, 0x2ab7, 0x227c, 0x2aaf,
    0x227a, 0x2ab7, 0x227c, 0x2aaf, 0x2ab9, 0x2ab5, 0x22e8, 0x227e, 0x2032, 0x2119,
    0x2ab5, 0x2ab9, 0x22e8, 0x220f, 0x232e, 0x2312, 0x2313, 0x221d, 0x221d, 0x227e,
    0x22b0, 0x1d4c5, 0x3c8, 0x2008, 0x1d52e, 0x2a0c, 0x1d562, 0x2057, 0x1d4c6, 0x210d,
    0x2a16, 0x3f, 0x225f, 0x22, 0x22, 0x21db, 0x21d2, 0x291c, 0x290f, 0x2964,
    0x223d, 0x155, 0x221a, 0x29b3, 0x27e9, 0x2992, 0x29a5, 0x27e9, 0xbb, 0xbb,
    0x2192, 0x2975, 0x21e5, 0x2920, 0x2933, 0x291e, 0x21aa, 0x21ac, 0x2945, 0x2974,
    0x21a3, 0x219d, 0x291a, 0x2236, 0x211a, 0x290d, 0x2773, 0x7d, 0x5d, 0x298c,
    0x298e, 0x2990, 0x159, 0x157, 0x2309, 0x7d, 0x440, 0x2937, 0x2969, 0x201d,
    0x201d, 0x21b3, 0x211c, 0x211b, 0x211c, 0x211d, 0x25ad, 0xae, 0xae, 0x297d,
    0x230b, 0x1d52f, 0x21c1, 0x21c0, 0x296c, 0x3c1, 0x3f1, 0x2192, 0x21a3, 0x21c1,
    0x21c0, 0x21c4, 0x21cc, 0x21c9, 0x219d, 0x22cc, 0x2da, 0x2253, 0x21c4, 0x21cc,
    0x200f, 0x23b1, 0x23b1, 0x2aee, 0x27ed, 0x21fe, 0x27e7, 0x2986, 0x1d563, 0x2a2e,
    0x2a35, 0x29, 0x2994, 0x2a12, 0x21c9, 0x203a, 0x1d4c7, 0x21b1, 0x5d, 0x2019,
    0x2019, 0x22cc, 0x22ca, 0x25b9, 0x22b5, 0x25b8, 0x29ce, 0x2968, 0x211e, 0x15b,
    0x201a, 0x227b, 0x2ab4, 0x2ab8, 0x161, 0x227d, 0x2ab0, 0x15f, 0x15d, 0x2ab6,
    0x2aba, 0x22e9, 0x2a13, 0x227f, 0x441, 0x22c5, 0x22a1, 0x2a66, 0x21d8, 0x2925,
    0x2198, 0x2198, 0xa7, 0xa7, 0x3b, 0x2929, 0x2216, 0x2216, 0x2736, 0x1d530,
    0x2322, 0x266f, 0x449, 0x448, 0x2223, 0x2225, 0xad, 0xad, 0x3c3, 0x3c2,
    0x3c2, 0x223c, 0x2a6a, 0x2243, 0x2243, 0x2a9e, 0x2aa0, 0x2a9d, 0x2a9f, 0x2246,
    0x2a24, 0x2972, 0x2190, 0x2216, 0x2a33, 0x29e4, 0x2223, 0x2323, 0x2aaa, 0x2aac,
    0x2aac, 0x44c, 0x2f, 0x29c4, 0x233f, 0x1d564, 0x2660, 0x2660, 0x2225, 0x2293,
    0x2293, 0x2294, 0x2294, 0x228f, 0x2291, 0x228f, 0x2291, 0x2290, 0x2292, 0x2290,
    0x2292, 0x25a1, 0x25a1, 0x25aa, 0x25aa, 0x2192, 0x1d4c8, 0x2216, 0x2323, 0x22c6,
    0x2606, 0x2605, 0x3f5, 0x3d5, 0xaf, 0x2282, 0x2ac5, 0x2abd, 0x2286, 0x2ac3,
    0x2ac1, 0x2acb, 0x228a, 0x2abf, 0x2979, 0x2282, 0x2286, 0x2ac5, 0x228a, 0x2acb,
    0x2ac7, 0x2ad5, 0x2ad3, 0x227b, 0x2ab8, 0x227d, 0x2ab0, 0x2aba, 0x2ab6, 0x22e9,
    0x227f, 0x2211, 0x266a, 0xb9, 0xb9, 0xb2, 0xb2, 0xb3, 0xb3, 0x2283,
    0x2ac6, 0x2abe, 0x2ad8, 0x2287, 0x2ac4, 0x27c9, 0x2ad7, 0x297b, 0x2ac2, 0x2acc,
    0x228b, 0x2ac0, 0x2283, 0x2287, 0x2ac6, 0x228b, 0x2acc, 0x2ac8, 0x2ad4, 0x2ad6,
    0x21d9, 0x2926, 0x2199, 0x2199, 0x292a, 0xdf, 0xdf, 0x2316, 0x3c4, 0x23b4,
    0x165, 0x163, 0x442, 0x20db, 0x2315, 0x1d531, 0x2234, 0x2234, 0x3b8, 0x3d1,
    0x3d1, 0x2248, 0x223c, 0x2009, 0x2248, 0x223c, 0xfe, 0xfe, 0x2dc, 0xd7,
    0xd7, 0x22a0, 0x2a31, 0x2a30, 0x222d, 0x2928, 0x22a4, 0x2336, 0x2af1, 0x1d565,
    0x2ada, 0x2929, 0x2034, 0x2122, 0x25b5, 0x25bf, 0x25c3, 0x22b4, 0x225c, 0x25b9,
    0x22b5, 0x25ec, 0x225c, 0x2a3a, 0x2a39, 0x29cd, 0x2a3b, 0x23e2, 0x1d4c9, 0x446,
    0x45b, 0x167, 0x226c, 0x219e, 0x21a0, 0x21d1, 0x2963, 0xfa, 0xfa, 0x2191,
    0x45e, 0x16d, 0xfb, 0xfb, 0x443, 0x21c5, 0x171, 0x296e, 0x297e, 0x1d532,
    0xf9, 0xf9, 0x21bf, 0x21be, 0x2580, 0x231c, 0x231c, 0x230f, 0x25f8, 0x16b,
    0xa8, 0xa8, 0x173, 0x1d566, 0x2191, 0x2195, 0x21bf, 0x21be, 0x228e, 0x3c5,
    0x3d2, 0x3c5, 0x21c8, 0x231d, 0x231d, 0x230e, 0x16f, 0x25f9, 0x1d4ca, 0x22f0,
    0x169, 0x25b5, 0x25b4, 0x21c8, 0xfc, 0xfc, 0x29a7, 0x21d5, 0x2ae8, 0x2ae9,
    0x22a8, 0x299c, 0x3f5, 0x3f0, 0x2205, 0x3d5, 0x3d6, 0x221d, 0x2195, 0x3f1,
    0x3c2, 0x228a, 0x2acb, 0x228b, 0x2acc, 0x3d1, 0x22b2, 0x22b3, 0x432, 0x22a2,
    0x2228, 0x22bb, 0x225a, 0x22ee, 0x7c, 0x7c, 0x1d533, 0x22b2, 0x2282, 0x2283,
    0x1d567, 0x221d, 0x22b3, 0x1d4cb, 0x2acb, 0x228a, 0x2acc, 0x228b, 0x299a, 0x175,
    0x2a5f, 0x2227, 0x2259, 0x2118, 0x1d534, 0x1d568, 0x2118, 0x2240, 0x2240, 0x1d4cc,
    0x22c2, 0x25ef, 0x22c3, 0x25bd, 0x1d535, 0x27fa, 0x27f7, 0x3be, 0x27f8, 0x27f5,
    0x27fc, 0x22fb, 0x2a00, 0x1d569, 0x2a01, 0x2a02, 0x27f9, 0x27f6, 0x1d4cd, 0x2a06,
    0x2a04, 0x25b3, 0x22c1, 0x22c0, 0xfd, 0xfd, 0x44f, 0x177, 0x44b, 0xa5,
    0xa5, 0x1d536, 0x457, 0x1d56a, 0x1d4ce, 0x44e, 0xff, 0xff, 0x17a, 0x17e,
    0x437, 0x17c, 0x2128, 0x3b6, 0x1d537, 0x436, 0x21dd, 0x1d56b, 0x1d4cf, 0x200d,
    0x200c,
};
static uint16_t const gal_entcp2_[GAL_NENTITIES] = {
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x338, 0x0, 0x0, 0x0,
    0x338, 0x338, 0x0, 0x338, 0x0, 0x338, 0x338, 0x0, 0x338, 0x0,
    0x0, 0x0, 0x0, 0x338, 0x338, 0x0, 0x338, 0x338, 0x0, 0x338,
    0x0, 0x0, 0x0, 0x338, 0x0, 0x338, 0x0, 0x338, 0x0, 0x20d2,
    0x0, 0x0, 0x338, 0x0, 0x338, 0x20d2, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x200a, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x333, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x20e5, 0x20e5, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0xfe00, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0xfe00, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x6a,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0xfe00, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0xfe00, 0xfe00,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0xfe00, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0xfe00, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0xfe00, 0xfe00, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x338, 0x20d2, 0x338, 0x0,
    0x0, 0x338, 0x20d2, 0x338, 0x0, 0x0, 0x0, 0x0, 0x0, 0x20d2,
    0x0, 0x338, 0x338, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x338, 0x338, 0x0, 0x0, 0x0, 0x0, 0x338, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x338, 0x0, 0x0, 0x338, 0x0,
    0x0, 0x0, 0x338, 0x0, 0x0, 0x338, 0x338, 0x338, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x338, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x338, 0x338, 0x338,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x338, 0x338, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x20e5, 0x338, 0x0, 0x0, 0x0, 0x338, 0x0, 0x338, 0x0,
    0x0, 0x338, 0x338, 0x0, 0x0, 0x0, 0x0, 0x0, 0x338, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x338, 0x0, 0x20d2, 0x0, 0x338, 0x0, 0x338, 0x0, 0x338, 0x0,
    0x20d2, 0x0, 0x338, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x20d2, 0x0, 0x20d2,
    0x20d2, 0x0, 0x0, 0x20d2, 0x20d2, 0x20d2, 0x0, 0x20d2, 0x20d2, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x331, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0xfe00, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0xfe00, 0x0, 0xfe00, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0xfe00, 0xfe00, 0xfe00, 0xfe00, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x20d2, 0x20d2,
    0x0, 0x0, 0x0, 0x0, 0xfe00, 0xfe00, 0xfe00, 0xfe00, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0, 0x0,
    0x0,
};
#define GAL_ENT_MAXLEN 32     // longest name, ';' included
#define GAL_ENT_LEGACYLEN 6   // longest name without ';'
// ----------------------------------------------------------------------
// HTML
// ----------------------------------------------------------------------
//
// The WHATWG HTML parser (the living standard as of late 2026): the
// tokenizer and every insertion mode of tree construction, without
// scripting. Choices the standard leaves open, or that differ from it:
//
//   - Processing instructions (<?target data?>) are tokenized as the
//     current standard says, and become GAL_PI nodes; "xml" and
//     "xml-stylesheet" targets still become comments.
//   - The customizable select: a select's first selectedcontent element
//     gets a copy of the selected option's contents, as the option
//     insertion steps would leave it, computed once after parsing.
//   - Limits (see GAL_MAX_DEPTH, GAL_MAX_ATTRS, GAL_MAX_NODES): the stack of
//     open elements and the list of active formatting elements are
//     bounded, so every walk over them is bounded, and the cost of a
//     token is constant past the limits; parsing is linear in the input.
//   - No encoding sniffing: input is UTF-8 (a byte order mark is skipped).
//
// ----------------------------------------------------------------------
// HTML: input preprocessing
// ----------------------------------------------------------------------

// The tokenizer works on bytes. After preprocessing the input is valid
// UTF-8 with no CR, so every byte the state machine looks at specially is
// ASCII and every other byte (of a multibyte sequence) is "anything else"
// in every state: copying bytes one by one copies code points intact.

// Normalize the input: skip a byte order mark (when decoding bytes), turn CR LF and CR into LF,
// and invalid UTF-8 into U+FFFD. Returns the input itself when it needs
// no change (the common case: one scan, no copy).
static gal_str gal_hprep_(gal_t *t, gal_str in, b32 bom)
{
    u8 const *s = (u8 const *)in.data;
    iz n = in.len, i = 0;
    if (bom && n >= 3 && s[0] == 0xef && s[1] == 0xbb && s[2] == 0xbf) { s += 3; n -= 3; }
    gal_str r = {(char const *)s, n};
    b32 clean = 1;
    while (i < n) {
        // eight ASCII bytes at a time when none is a CR or non-ASCII
        while (i + 8 <= n) {
            u64 w = 0;
            for (i32 k = 0; k < 8; k++) w |= (u64)s[i+k] << (8*k);
            u64 cr = w ^ 0x0d0d0d0d0d0d0d0dull;
            u64 zero = (cr - 0x0101010101010101ull) & ~cr & 0x8080808080808080ull;
            if ((w & 0x8080808080808080ull) || zero) break;
            i += 8;
        }
        if (i >= n) break;
        u8 c = s[i];
        if (c < 0x80) {
            if (c == '\r') { clean = 0; break; }
            i++;
            continue;
        }
        iz j = i;
        i32 cp = gal_utf8_(s, n, &j);
        if (cp == 0xfffd && !(j - i == 3 && s[i] == 0xef && s[i+1] == 0xbf && s[i+2] == 0xbd)) {
            clean = 0;
            break;
        }
        i = j;
    }
    if (clean) return r;
    // Worst case growth: each invalid byte becomes 3 bytes.
    if (n > PTRDIFF_MAX/3) gal_oom_(t);
    char *o = NEWRAW(t, n*3 + 1, char);
    iz k = 0;
    gal_cpy_(o, s, i);
    k = i;
    while (i < n) {
        u8 c = s[i];
        if (c < 0x80) {
            if (c == '\r') {
                o[k++] = '\n';
                i++;
                if (i < n && s[i] == '\n') i++;
                continue;
            }
            o[k++] = (char)c;
            i++;
            continue;
        }
        iz j = i;
        i32 cp = gal_utf8_(s, n, &j);
        k += gal_utf8enc_(cp, o + k);
        i = j;
    }
    r.data = o;
    r.len = k;
    return r;
}

// ----------------------------------------------------------------------
// HTML: tokenizer
// ----------------------------------------------------------------------

enum {
    GAL_TS_DATA, GAL_TS_RCDATA, GAL_TS_RAWTEXT, GAL_TS_SCRIPT, GAL_TS_PLAINTEXT,
    GAL_TS_CDATA,
    GAL_TS_TAGOPEN, GAL_TS_ENDTAGOPEN, GAL_TS_TAGNAME,
    GAL_TS_RCDATALT, GAL_TS_RCDATAENDOPEN, GAL_TS_RCDATAENDNAME,
    GAL_TS_RAWTEXTLT, GAL_TS_RAWTEXTENDOPEN, GAL_TS_RAWTEXTENDNAME,
    GAL_TS_SCRIPTLT, GAL_TS_SCRIPTENDOPEN, GAL_TS_SCRIPTENDNAME,
    GAL_TS_ESCSTART, GAL_TS_ESCSTARTDASH, GAL_TS_ESC, GAL_TS_ESCDASH,
    GAL_TS_ESCDASHDASH, GAL_TS_ESCLT, GAL_TS_ESCENDOPEN, GAL_TS_ESCENDNAME,
    GAL_TS_DESCSTART, GAL_TS_DESC, GAL_TS_DESCDASH, GAL_TS_DESCDASHDASH,
    GAL_TS_DESCLT, GAL_TS_DESCEND,
    GAL_TS_BEFOREATTRNAME, GAL_TS_ATTRNAME, GAL_TS_AFTERATTRNAME,
    GAL_TS_BEFOREATTRVALUE, GAL_TS_ATTRVALUEDQ, GAL_TS_ATTRVALUESQ,
    GAL_TS_ATTRVALUEUQ, GAL_TS_AFTERATTRVALUEQ, GAL_TS_SELFCLOSING,
    GAL_TS_BOGUSCOMMENT, GAL_TS_MARKUPOPEN, GAL_TS_COMMENTSTART,
    GAL_TS_COMMENTSTARTDASH, GAL_TS_COMMENT, GAL_TS_COMMENTLT,
    GAL_TS_COMMENTLTBANG, GAL_TS_COMMENTLTBANGDASH, GAL_TS_COMMENTLTBANGDASHDASH,
    GAL_TS_COMMENTENDDASH, GAL_TS_COMMENTEND, GAL_TS_COMMENTENDBANG,
    GAL_TS_DOCTYPE, GAL_TS_BEFOREDOCTYPENAME, GAL_TS_DOCTYPENAME,
    GAL_TS_AFTERDOCTYPENAME, GAL_TS_AFTERDOCTYPEPUBKW, GAL_TS_BEFOREDOCTYPEPUB,
    GAL_TS_DOCTYPEPUBDQ, GAL_TS_DOCTYPEPUBSQ, GAL_TS_AFTERDOCTYPEPUB,
    GAL_TS_BETWEENDOCTYPEIDS, GAL_TS_AFTERDOCTYPESYSKW, GAL_TS_BEFOREDOCTYPESYS,
    GAL_TS_DOCTYPESYSDQ, GAL_TS_DOCTYPESYSSQ, GAL_TS_AFTERDOCTYPESYS,
    GAL_TS_BOGUSDOCTYPE,
    GAL_TS_CDATABRACKET, GAL_TS_CDATAEND,
    GAL_TS_PIOPEN, GAL_TS_PITARGET, GAL_TS_AFTERPITARGET, GAL_TS_PIDATA,
    GAL_TS_PIQUESTION,
};

// An attribute of the token being built: offsets into the token buffer.
typedef struct {
    i32 name, namelen, value, valuelen;
    b32 drop;   // a duplicate, or past GAL_MAX_ATTRS
} gal_tattr;

typedef struct gal_tok gal_tok;
struct gal_tok {
    gal_t    *t;
    u8 const *s;
    iz        n, i;
    i32       state;
    b32       foreign;     // set by the tree builder: CDATA sections allowed
    i32       nerrors;
    gal_doc  *doc;         // for diagnostics (may be null in tests)
    // Characters to emit: a slice of the input [cs, cs+cl) and/or the
    // buffer cb. A slice is moved into cb before anything is appended.
    iz        cs, cl;
    gal_buf   cb;
    // The token being built.
    i32       type;
    gal_buf   name;        // tag name, doctype name, PI target
    gal_buf   tb;          // attribute names and values; comment, PI data; doctype ids
    gal_tattr *attrs;
    i32       nattrs, cattrs;
    b32       selfclosing;
    b32       quirks, hasname, haspub, hassys;
    i32       pub, publen, sys, syslen;   // doctype ids in tb
    gal_buf   tmp;         // the spec's temporary buffer
    gal_buf   last;        // name of the last start tag emitted
    i32       pending;     // a finished non-character token waiting behind characters
};

#define GAL_TEOF (-1)

static void gal_terr_(gal_tok *tk, char const *what)
{
    tk->nerrors++;
    if (tk->t->cx->host.diag && !tk->t->worker) {
        gal_str m = {what, 0};
        while (what[m.len]) m.len++;
        gal_diag_(tk->t, GAL_D_HTML, m, S(""), tk->i);
    }
}

// Characters out.
static void gal_tflushslice_(gal_tok *tk)
{
    if (!tk->cl) return;
    gal_bput_(tk->t, &tk->cb, (char const *)tk->s + tk->cs, tk->cl);
    tk->cl = 0;
}
static void gal_tslice_(gal_tok *tk, iz start, iz len)
{
    if (len <= 0) return;
    if (!tk->cb.len) {
        if (!tk->cl) { tk->cs = start; tk->cl = len; return; }
        if (tk->cs + tk->cl == start) { tk->cl += len; return; }
    }
    gal_tflushslice_(tk);
    gal_bput_(tk->t, &tk->cb, (char const *)tk->s + start, len);
}
static void gal_tchars_(gal_tok *tk, char const *p, iz n)
{
    gal_tflushslice_(tk);
    gal_bput_(tk->t, &tk->cb, p, n);
}
static void gal_tchar_(gal_tok *tk, char c) { gal_tchars_(tk, &c, 1); }
#define GAL_FFFD "\xef\xbf\xbd"
static b32 gal_thaschars_(gal_tok *tk) { return tk->cl || tk->cb.len; }

static void gal_tnewtag_(gal_tok *tk, i32 type)
{
    tk->type = type;
    tk->name.len = 0;
    tk->tb.len = 0;
    tk->nattrs = 0;
    tk->selfclosing = 0;
}

static void gal_tnewcomment_(gal_tok *tk)
{
    tk->type = GAL_TK_COMMENT;
    tk->tb.len = 0;
}

static void gal_tnewdoctype_(gal_tok *tk)
{
    tk->type = GAL_TK_DOCTYPE;
    tk->name.len = 0;
    tk->tb.len = 0;
    tk->quirks = tk->hasname = tk->haspub = tk->hassys = 0;
    tk->pub = tk->publen = tk->sys = tk->syslen = 0;
}

static void gal_tnewattr_(gal_tok *tk)
{
    gal_tattr *a = PUSH(tk->t, tk->attrs, tk->nattrs, tk->cattrs);
    a->name = tk->tb.len;
    a->namelen = 0;
    a->value = tk->tb.len;
    a->valuelen = 0;
    a->drop = tk->nattrs > GAL_MAX_ATTRS;
}

// Leaving the attribute name state: drop duplicates.
static void gal_tattrdone_(gal_tok *tk)
{
    gal_tattr *a = &tk->attrs[tk->nattrs-1];
    a->namelen = tk->tb.len - a->name;
    a->value = tk->tb.len;
    if (a->drop) return;
    gal_str nm = {tk->tb.data + a->name, a->namelen};
    for (i32 k = 0; k < tk->nattrs-1; k++) {
        gal_tattr *b = &tk->attrs[k];
        if (b->drop) continue;
        gal_str bn = {tk->tb.data + b->name, b->namelen};
        if (gal_streq_(nm, bn)) {
            a->drop = 1;
            gal_terr_(tk, "duplicate-attribute");
            return;
        }
    }
}

static void gal_tattrvalend_(gal_tok *tk)
{
    gal_tattr *a = &tk->attrs[tk->nattrs-1];
    a->valuelen = tk->tb.len - a->value;
}

// Finish a tag: end tags with attributes or the self-closing flag are
// errors; a start tag becomes the "last start tag".
static void gal_temittag_(gal_tok *tk)
{
    if (tk->nattrs) gal_tattrvalend_(tk);
    if (tk->type == GAL_TK_START) {
        tk->last.len = 0;
        gal_bput_(tk->t, &tk->last, tk->name.data, tk->name.len);
    } else {
        if (tk->nattrs) gal_terr_(tk, "end-tag-with-attributes");
        if (tk->selfclosing) gal_terr_(tk, "end-tag-with-trailing-solidus");
    }
    tk->state = GAL_TS_DATA;
}

static b32 gal_tappropriate_(gal_tok *tk)
{
    return tk->last.len && tk->last.len == tk->name.len &&
           gal_streq_((gal_str){tk->last.data, tk->last.len}, (gal_str){tk->name.data, tk->name.len});
}

// Named reference lookup: the entry whose name is exactly s, or -1.
static i32 gal_entfind_(u8 const *s, iz n)
{
    i32 lo = 0, hi = GAL_NENTITIES - 1;
    while (lo <= hi) {
        i32 mid = (lo + hi) / 2;
        u8 const *e = (u8 const *)gal_entnames_ + gal_entoff_[mid];
        iz el = gal_entlen_[mid], k = 0;
        i32 cmp = 0;
        for (; k < n && k < el; k++) {
            if (s[k] != e[k]) { cmp = s[k] < e[k] ? -1 : 1; break; }
        }
        if (!cmp) cmp = n < el ? -1 : n > el ? 1 : 0;
        if (!cmp) return mid;
        if (cmp < 0) hi = mid - 1; else lo = mid + 1;
    }
    return -1;
}

static b32 gal_isalnum_(i32 c) { return gal_isdigit_(c) || gal_isalpha_(c); }

// Numeric references to C1 controls: the windows-1252 code points.
static u16 const gal_c1map_[32] = {
    0x20ac, 0x81, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021,
    0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8d, 0x017d, 0x8f,
    0x90, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
    0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0x9d, 0x017e, 0x0178,
};

// A character reference: the '&' was just consumed. The result goes to
// the current attribute's value (inattr) or out as characters. The
// state machine's character reference states collapse into this one
// function, since none of them can be interrupted.
static void gal_tcharref_(gal_tok *tk, b32 inattr)
{
    u8 const *s = tk->s;
    iz n = tk->i < tk->n ? tk->n : tk->i, i = tk->i, amp = i - 1;
    char out[8];
    i32 nout = 0;
    if (i < n && gal_isalnum_(s[i])) {
        iz L = 0;
        while (i + L < n && gal_isalnum_(s[i+L])) L++;
        i32 e = -1;
        iz flen = 0;
        if (L + 1 <= GAL_ENT_MAXLEN && i + L < n && s[i+L] == ';') {
            e = gal_entfind_(s + i, L + 1);
            if (e >= 0) flen = L + 1;
        }
        if (e < 0) {
            for (iz k = GAL_MIN(L, GAL_ENT_LEGACYLEN); k >= 1 && e < 0; k--) {
                e = gal_entfind_(s + i, k);
                if (e >= 0) flen = k;
            }
        }
        if (e >= 0) {
            b32 semi = s[i + flen - 1] == ';';
            if (inattr && !semi && i + flen < n && (s[i+flen] == '=' || gal_isalnum_(s[i+flen]))) {
                // historical: left as written
                gal_bput_(tk->t, &tk->tb, (char const *)s + amp, flen + 1);
                tk->i = i + flen;
                return;
            }
            if (!semi) gal_terr_(tk, "missing-semicolon-after-character-reference");
            nout = gal_utf8enc_((i32)gal_entcp_[e], out);
            if (gal_entcp2_[e]) nout += gal_utf8enc_(gal_entcp2_[e], out + nout);
            tk->i = i + flen;
        } else {
            // ambiguous ampersand: '&' and the alphanumerics stay as written
            if (i + L < n && s[i+L] == ';') gal_terr_(tk, "unknown-named-character-reference");
            if (inattr) gal_bput_(tk->t, &tk->tb, (char const *)s + amp, L + 1);
            else gal_tslice_(tk, amp, L + 1);
            tk->i = i + L;
            return;
        }
    } else if (i < n && s[i] == '#') {
        iz j = i + 1;
        b32 hex = j < n && (s[j] == 'x' || s[j] == 'X');
        if (hex) j++;
        iz d0 = j;
        i64 code = 0;
        while (j < n && (hex ? gal_ishex_(s[j]) : gal_isdigit_(s[j]))) {
            code = code * (hex ? 16 : 10) + gal_hexval_(s[j]);
            if (code > 0x110000) code = 0x110000;   // saturate: still out of range
            j++;
        }
        if (j == d0) {
            gal_terr_(tk, "absence-of-digits-in-numeric-character-reference");
            if (inattr) gal_bput_(tk->t, &tk->tb, (char const *)s + amp, j - amp);
            else gal_tslice_(tk, amp, j - amp);
            tk->i = j;
            return;
        }
        if (j < n && s[j] == ';') j++;
        else gal_terr_(tk, "missing-semicolon-after-character-reference");
        tk->i = j;
        i32 cp = (i32)code;
        if (cp == 0) { gal_terr_(tk, "null-character-reference"); cp = 0xfffd; }
        else if (cp > 0x10ffff) { gal_terr_(tk, "character-reference-outside-unicode-range"); cp = 0xfffd; }
        else if (cp >= 0xd800 && cp <= 0xdfff) { gal_terr_(tk, "surrogate-character-reference"); cp = 0xfffd; }
        else {
            if ((cp >= 0xfdd0 && cp <= 0xfdef) || (cp & 0xfffe) == 0xfffe)
                gal_terr_(tk, "noncharacter-character-reference");
            if (cp == 0x0d || ((cp < 0x20 || (cp >= 0x7f && cp < 0xa0)) && !gal_isspace_(cp))) {
                gal_terr_(tk, "control-character-reference");
                if (cp >= 0x80 && cp < 0xa0) cp = gal_c1map_[cp - 0x80];
            }
        }
        nout = gal_utf8enc_(cp, out);
    } else {
        if (inattr) gal_bputc_(tk->t, &tk->tb, '&');
        else gal_tslice_(tk, amp, 1);
        return;
    }
    if (inattr) gal_bput_(tk->t, &tk->tb, out, nout);
    else gal_tchars_(tk, out, nout);
}

// Case-insensitive match of an ASCII word at the input position.
static b32 gal_tlookahead_(gal_tok *tk, char const *w, b32 icase)
{
    iz k = 0;
    for (; w[k]; k++) {
        if (tk->i + k >= tk->n) return 0;
        u8 c = tk->s[tk->i + k];
        if (icase ? gal_lower_(c) != (u8)w[k] : c != (u8)w[k]) return 0;
    }
    return 1;
}

// Runs the state machine until a token is complete; returns its type.
// Characters are returned as soon as the machine reaches a '<' that may
// start markup (or the end), so the tree builder sees them before it
// sees the tag and can change the tokenizer's state in between.
static i32 gal_tnext_(gal_tok *tk)
{
    u8 const *s = tk->s;
    iz n = tk->n;
    tk->cl = 0;
    tk->cb.len = 0;
    if (tk->pending) {
        i32 ty = tk->pending;
        tk->pending = 0;
        tk->type = ty;
        return ty;
    }
#define C (tk->i < n ? (i32)s[tk->i] : GAL_TEOF)
#define EMIT(ty) do { \
        if (gal_thaschars_(tk)) { tk->pending = (ty); return GAL_TK_CHARS; } \
        return (ty); \
    } while (0)
#define EMITEOF() do { \
        tk->type = GAL_TK_EOF; \
        tk->state = GAL_TS_DATA; \
        if (gal_thaschars_(tk)) return GAL_TK_CHARS; \
        return GAL_TK_EOF; \
    } while (0)
    for (;;) {
        i32 c = C;
        switch (tk->state) {
        case GAL_TS_DATA: {
            iz j = tk->i;
            while (j < n && s[j] != '<' && s[j] != '&') j++;
            if (j > tk->i) {
                for (iz k = tk->i; k < j; k++) if (!s[k]) gal_terr_(tk, "unexpected-null-character");
                gal_tslice_(tk, tk->i, j - tk->i);
                tk->i = j;
            }
            c = C;
            if (c == '&') { tk->i++; gal_tcharref_(tk, 0); break; }
            if (c == '<') {
                if (gal_thaschars_(tk)) return GAL_TK_CHARS;
                tk->i++;
                tk->state = GAL_TS_TAGOPEN;
                break;
            }
            EMITEOF();
        }
        case GAL_TS_RCDATA:
        case GAL_TS_RAWTEXT:
        case GAL_TS_SCRIPT:
        case GAL_TS_PLAINTEXT: {
            i32 st = tk->state;
            iz j = tk->i;
            if (st == GAL_TS_RCDATA) while (j < n && s[j] != '<' && s[j] != '&' && s[j]) j++;
            else if (st == GAL_TS_PLAINTEXT) while (j < n && s[j]) j++;
            else while (j < n && s[j] != '<' && s[j]) j++;
            gal_tslice_(tk, tk->i, j - tk->i);
            tk->i = j;
            c = C;
            if (c == GAL_TEOF) EMITEOF();
            tk->i++;
            if (c == 0) {
                gal_terr_(tk, "unexpected-null-character");
                gal_tchars_(tk, GAL_FFFD, 3);
            } else if (c == '&') {
                gal_tcharref_(tk, 0);
            } else {   // '<'
                if (gal_thaschars_(tk)) { tk->i--; return GAL_TK_CHARS; }
                tk->state = st == GAL_TS_RCDATA ? GAL_TS_RCDATALT :
                            st == GAL_TS_RAWTEXT ? GAL_TS_RAWTEXTLT : GAL_TS_SCRIPTLT;
            }
            break;
        }
        case GAL_TS_TAGOPEN:
            if (c == '!') { tk->i++; tk->state = GAL_TS_MARKUPOPEN; }
            else if (c == '/') { tk->i++; tk->state = GAL_TS_ENDTAGOPEN; }
            else if (c != GAL_TEOF && gal_isalpha_(c)) { gal_tnewtag_(tk, GAL_TK_START); tk->state = GAL_TS_TAGNAME; }
            else if (c == '?') { tk->i++; tk->tmp.len = 0; tk->state = GAL_TS_PIOPEN; }
            else if (c == GAL_TEOF) { gal_terr_(tk, "eof-before-tag-name"); gal_tchar_(tk, '<'); EMITEOF(); }
            else { gal_terr_(tk, "invalid-first-character-of-tag-name"); gal_tchar_(tk, '<'); tk->state = GAL_TS_DATA; }
            break;
        case GAL_TS_ENDTAGOPEN:
            if (c != GAL_TEOF && gal_isalpha_(c)) { gal_tnewtag_(tk, GAL_TK_END); tk->state = GAL_TS_TAGNAME; }
            else if (c == '>') { tk->i++; gal_terr_(tk, "missing-end-tag-name"); tk->state = GAL_TS_DATA; }
            else if (c == GAL_TEOF) { gal_terr_(tk, "eof-before-tag-name"); gal_tchars_(tk, "</", 2); EMITEOF(); }
            else { gal_terr_(tk, "invalid-first-character-of-tag-name"); gal_tnewcomment_(tk); tk->state = GAL_TS_BOGUSCOMMENT; }
            break;
        case GAL_TS_TAGNAME: {
            // bulk: copy ordinary bytes, lowering ASCII capitals
            iz j = tk->i;
            while (j < n) {
                u8 b = s[j];
                if (b == '\t' || b == '\n' || b == '\f' || b == ' ' || b == '/' || b == '>' || !b) break;
                j++;
            }
            if (j > tk->i) {
                GROW(tk->t, tk->name.data, tk->name.cap, tk->name.len + (j - tk->i));
                for (iz k = tk->i; k < j; k++) tk->name.data[tk->name.len++] = (char)gal_lower_(s[k]);
                tk->i = j;
            }
            c = C;
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-tag"); EMITEOF(); }
            tk->i++;
            if (gal_isspace_(c)) tk->state = GAL_TS_BEFOREATTRNAME;
            else if (c == '/') tk->state = GAL_TS_SELFCLOSING;
            else if (c == '>') { gal_temittag_(tk); EMIT(tk->type); }
            else { gal_terr_(tk, "unexpected-null-character"); gal_bput_(tk->t, &tk->name, GAL_FFFD, 3); }
            break;
        }
        case GAL_TS_RCDATALT:
        case GAL_TS_RAWTEXTLT:
            if (c == '/') {
                tk->i++;
                tk->tmp.len = 0;
                tk->state = tk->state == GAL_TS_RCDATALT ? GAL_TS_RCDATAENDOPEN : GAL_TS_RAWTEXTENDOPEN;
            } else {
                gal_tchar_(tk, '<');
                tk->state = tk->state == GAL_TS_RCDATALT ? GAL_TS_RCDATA : GAL_TS_RAWTEXT;
            }
            break;
        case GAL_TS_RCDATAENDOPEN:
        case GAL_TS_RAWTEXTENDOPEN:
        case GAL_TS_SCRIPTENDOPEN:
        case GAL_TS_ESCENDOPEN: {
            i32 st = tk->state;
            if (c != GAL_TEOF && gal_isalpha_(c)) {
                gal_tnewtag_(tk, GAL_TK_END);
                tk->state = st + 1;   // the matching end tag name state
            } else {
                gal_tchars_(tk, "</", 2);
                tk->state = st == GAL_TS_RCDATAENDOPEN ? GAL_TS_RCDATA :
                            st == GAL_TS_RAWTEXTENDOPEN ? GAL_TS_RAWTEXT :
                            st == GAL_TS_SCRIPTENDOPEN ? GAL_TS_SCRIPT : GAL_TS_ESC;
            }
            break;
        }
        case GAL_TS_RCDATAENDNAME:
        case GAL_TS_RAWTEXTENDNAME:
        case GAL_TS_SCRIPTENDNAME:
        case GAL_TS_ESCENDNAME: {
            i32 st = tk->state;
            if (c != GAL_TEOF && gal_isalpha_(c)) {
                tk->i++;
                gal_bputc_(tk->t, &tk->name, (char)gal_lower_((u8)c));
                gal_bputc_(tk->t, &tk->tmp, (char)c);
                break;
            }
            if (gal_tappropriate_(tk) && (gal_isspace_(c) || c == '/' || c == '>')) {
                tk->i++;
                if (c == '>') { gal_temittag_(tk); EMIT(GAL_TK_END); }
                tk->state = c == '/' ? GAL_TS_SELFCLOSING : GAL_TS_BEFOREATTRNAME;
                break;
            }
            gal_tchars_(tk, "</", 2);
            gal_tchars_(tk, tk->tmp.data, tk->tmp.len);
            tk->state = st == GAL_TS_RCDATAENDNAME ? GAL_TS_RCDATA :
                        st == GAL_TS_RAWTEXTENDNAME ? GAL_TS_RAWTEXT :
                        st == GAL_TS_SCRIPTENDNAME ? GAL_TS_SCRIPT : GAL_TS_ESC;
            break;
        }
        case GAL_TS_SCRIPTLT:
            if (c == '/') { tk->i++; tk->tmp.len = 0; tk->state = GAL_TS_SCRIPTENDOPEN; }
            else if (c == '!') { tk->i++; tk->state = GAL_TS_ESCSTART; gal_tchars_(tk, "<!", 2); }
            else { gal_tchar_(tk, '<'); tk->state = GAL_TS_SCRIPT; }
            break;
        case GAL_TS_ESCSTART:
        case GAL_TS_ESCSTARTDASH:
            if (c == '-') {
                tk->i++;
                gal_tchar_(tk, '-');
                tk->state = tk->state == GAL_TS_ESCSTART ? GAL_TS_ESCSTARTDASH : GAL_TS_ESCDASHDASH;
            } else {
                tk->state = GAL_TS_SCRIPT;
            }
            break;
        case GAL_TS_ESC:
        case GAL_TS_ESCDASH:
        case GAL_TS_ESCDASHDASH: {
            i32 st = tk->state;
            if (st == GAL_TS_ESC) {
                iz j = tk->i;
                while (j < n && s[j] != '-' && s[j] != '<' && s[j]) j++;
                gal_tslice_(tk, tk->i, j - tk->i);
                tk->i = j;
                c = C;
            }
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-script-html-comment-like-text"); EMITEOF(); }
            if (c == '<') {
                if (gal_thaschars_(tk)) return GAL_TK_CHARS;
                tk->i++;
                tk->state = GAL_TS_ESCLT;
                break;
            }
            tk->i++;
            if (c == '-') {
                gal_tchar_(tk, '-');
                tk->state = st == GAL_TS_ESC ? GAL_TS_ESCDASH : GAL_TS_ESCDASHDASH;
            } else if (c == '>' && st == GAL_TS_ESCDASHDASH) {
                gal_tchar_(tk, '>');
                tk->state = GAL_TS_SCRIPT;
            } else if (c == 0) {
                gal_terr_(tk, "unexpected-null-character");
                gal_tchars_(tk, GAL_FFFD, 3);
                tk->state = GAL_TS_ESC;
            } else {
                gal_tslice_(tk, tk->i - 1, 1);
                tk->state = GAL_TS_ESC;
            }
            break;
        }
        case GAL_TS_ESCLT:
            if (c == '/') { tk->i++; tk->tmp.len = 0; tk->state = GAL_TS_ESCENDOPEN; }
            else if (c != GAL_TEOF && gal_isalpha_(c)) { tk->tmp.len = 0; gal_tchar_(tk, '<'); tk->state = GAL_TS_DESCSTART; }
            else { gal_tchar_(tk, '<'); tk->state = GAL_TS_ESC; }
            break;
        case GAL_TS_DESCSTART:
        case GAL_TS_DESCEND:
            if (gal_isspace_(c) || c == '/' || c == '>') {
                tk->i++;
                b32 isscript = gal_streq_((gal_str){tk->tmp.data, tk->tmp.len}, S("script"));
                if (tk->state == GAL_TS_DESCSTART) tk->state = isscript ? GAL_TS_DESC : GAL_TS_ESC;
                else tk->state = isscript ? GAL_TS_ESC : GAL_TS_DESC;
                gal_tchar_(tk, (char)c);
            } else if (c != GAL_TEOF && gal_isalpha_(c)) {
                tk->i++;
                gal_bputc_(tk->t, &tk->tmp, (char)gal_lower_((u8)c));
                gal_tchar_(tk, (char)c);
            } else {
                tk->state = tk->state == GAL_TS_DESCSTART ? GAL_TS_ESC : GAL_TS_DESC;
            }
            break;
        case GAL_TS_DESC:
        case GAL_TS_DESCDASH:
        case GAL_TS_DESCDASHDASH: {
            i32 st = tk->state;
            if (st == GAL_TS_DESC) {
                iz j = tk->i;
                while (j < n && s[j] != '-' && s[j] != '<' && s[j]) j++;
                gal_tslice_(tk, tk->i, j - tk->i);
                tk->i = j;
                c = C;
            }
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-script-html-comment-like-text"); EMITEOF(); }
            tk->i++;
            if (c == '-') {
                gal_tchar_(tk, '-');
                tk->state = st == GAL_TS_DESC ? GAL_TS_DESCDASH : GAL_TS_DESCDASHDASH;
            } else if (c == '<') {
                gal_tchar_(tk, '<');
                tk->state = GAL_TS_DESCLT;
            } else if (c == '>' && st == GAL_TS_DESCDASHDASH) {
                gal_tchar_(tk, '>');
                tk->state = GAL_TS_SCRIPT;
            } else if (c == 0) {
                gal_terr_(tk, "unexpected-null-character");
                gal_tchars_(tk, GAL_FFFD, 3);
                tk->state = GAL_TS_DESC;
            } else {
                gal_tslice_(tk, tk->i - 1, 1);
                tk->state = GAL_TS_DESC;
            }
            break;
        }
        case GAL_TS_DESCLT:
            if (c == '/') { tk->i++; tk->tmp.len = 0; gal_tchar_(tk, '/'); tk->state = GAL_TS_DESCEND; }
            else tk->state = GAL_TS_DESC;
            break;
        case GAL_TS_BEFOREATTRNAME:
            if (gal_isspace_(c)) { tk->i++; break; }
            if (c == '/' || c == '>' || c == GAL_TEOF) { tk->state = GAL_TS_AFTERATTRNAME; break; }
            gal_tnewattr_(tk);
            if (c == '=') {
                gal_terr_(tk, "unexpected-equals-sign-before-attribute-name");
                tk->i++;
                gal_bputc_(tk->t, &tk->tb, '=');
            }
            tk->state = GAL_TS_ATTRNAME;
            break;
        case GAL_TS_ATTRNAME: {
            iz j = tk->i;
            while (j < n) {
                u8 b = s[j];
                if (b == '\t' || b == '\n' || b == '\f' || b == ' ' || b == '/' || b == '>' ||
                    b == '=' || !b || b == '"' || b == '\'' || b == '<') break;
                j++;
            }
            if (j > tk->i) {
                GROW(tk->t, tk->tb.data, tk->tb.cap, tk->tb.len + (j - tk->i));
                for (iz k = tk->i; k < j; k++) tk->tb.data[tk->tb.len++] = (char)gal_lower_(s[k]);
                tk->i = j;
            }
            c = C;
            if (c == GAL_TEOF || gal_isspace_(c) || c == '/' || c == '>') {
                gal_tattrdone_(tk);
                tk->state = GAL_TS_AFTERATTRNAME;
                break;
            }
            tk->i++;
            if (c == '=') { gal_tattrdone_(tk); tk->state = GAL_TS_BEFOREATTRVALUE; }
            else if (c == 0) { gal_terr_(tk, "unexpected-null-character"); gal_bput_(tk->t, &tk->tb, GAL_FFFD, 3); }
            else { gal_terr_(tk, "unexpected-character-in-attribute-name"); gal_bputc_(tk->t, &tk->tb, (char)c); }
            break;
        }
        case GAL_TS_AFTERATTRNAME:
            if (gal_isspace_(c)) { tk->i++; break; }
            if (c == '/') { tk->i++; tk->state = GAL_TS_SELFCLOSING; break; }
            if (c == '=') { tk->i++; tk->state = GAL_TS_BEFOREATTRVALUE; break; }
            if (c == '>') { tk->i++; gal_temittag_(tk); EMIT(tk->type); }
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-tag"); EMITEOF(); }
            gal_tattrvalend_(tk);
            gal_tnewattr_(tk);
            tk->state = GAL_TS_ATTRNAME;
            break;
        case GAL_TS_BEFOREATTRVALUE:
            if (gal_isspace_(c)) { tk->i++; break; }
            if (c == '"') { tk->i++; tk->state = GAL_TS_ATTRVALUEDQ; break; }
            if (c == '\'') { tk->i++; tk->state = GAL_TS_ATTRVALUESQ; break; }
            if (c == '>') {
                tk->i++;
                gal_terr_(tk, "missing-attribute-value");
                gal_temittag_(tk);
                EMIT(tk->type);
            }
            tk->state = GAL_TS_ATTRVALUEUQ;
            break;
        case GAL_TS_ATTRVALUEDQ:
        case GAL_TS_ATTRVALUESQ: {
            u8 q = tk->state == GAL_TS_ATTRVALUEDQ ? '"' : '\'';
            iz j = tk->i;
            while (j < n && s[j] != q && s[j] != '&' && s[j]) j++;
            gal_bput_(tk->t, &tk->tb, (char const *)s + tk->i, j - tk->i);
            tk->i = j;
            c = C;
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-tag"); EMITEOF(); }
            tk->i++;
            if (c == q) { gal_tattrvalend_(tk); tk->state = GAL_TS_AFTERATTRVALUEQ; }
            else if (c == '&') gal_tcharref_(tk, 1);
            else { gal_terr_(tk, "unexpected-null-character"); gal_bput_(tk->t, &tk->tb, GAL_FFFD, 3); }
            break;
        }
        case GAL_TS_ATTRVALUEUQ: {
            iz j = tk->i;
            while (j < n) {
                u8 b = s[j];
                if (b == '\t' || b == '\n' || b == '\f' || b == ' ' || b == '&' || b == '>' || !b ||
                    b == '"' || b == '\'' || b == '<' || b == '=' || b == '`') break;
                j++;
            }
            gal_bput_(tk->t, &tk->tb, (char const *)s + tk->i, j - tk->i);
            tk->i = j;
            c = C;
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-tag"); EMITEOF(); }
            tk->i++;
            if (gal_isspace_(c)) { gal_tattrvalend_(tk); tk->state = GAL_TS_BEFOREATTRNAME; }
            else if (c == '&') gal_tcharref_(tk, 1);
            else if (c == '>') { gal_temittag_(tk); EMIT(tk->type); }
            else if (c == 0) { gal_terr_(tk, "unexpected-null-character"); gal_bput_(tk->t, &tk->tb, GAL_FFFD, 3); }
            else { gal_terr_(tk, "unexpected-character-in-unquoted-attribute-value"); gal_bputc_(tk->t, &tk->tb, (char)c); }
            break;
        }
        case GAL_TS_AFTERATTRVALUEQ:
            if (gal_isspace_(c)) { tk->i++; tk->state = GAL_TS_BEFOREATTRNAME; break; }
            if (c == '/') { tk->i++; tk->state = GAL_TS_SELFCLOSING; break; }
            if (c == '>') { tk->i++; gal_temittag_(tk); EMIT(tk->type); }
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-tag"); EMITEOF(); }
            gal_terr_(tk, "missing-whitespace-between-attributes");
            tk->state = GAL_TS_BEFOREATTRNAME;
            break;
        case GAL_TS_SELFCLOSING:
            if (c == '>') { tk->i++; tk->selfclosing = 1; gal_temittag_(tk); EMIT(tk->type); }
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-tag"); EMITEOF(); }
            gal_terr_(tk, "unexpected-solidus-in-tag");
            tk->state = GAL_TS_BEFOREATTRNAME;
            break;
        case GAL_TS_BOGUSCOMMENT: {
            iz j = tk->i;
            while (j < n && s[j] != '>' && s[j]) j++;
            gal_bput_(tk->t, &tk->tb, (char const *)s + tk->i, j - tk->i);
            tk->i = j;
            c = C;
            if (c == GAL_TEOF) { tk->pending = GAL_TK_EOF; tk->type = GAL_TK_COMMENT; return GAL_TK_COMMENT; }
            tk->i++;
            if (c == '>') { tk->state = GAL_TS_DATA; EMIT(GAL_TK_COMMENT); }
            gal_terr_(tk, "unexpected-null-character");
            gal_bput_(tk->t, &tk->tb, GAL_FFFD, 3);
            break;
        }
        case GAL_TS_MARKUPOPEN:
            if (gal_tlookahead_(tk, "--", 0)) {
                tk->i += 2;
                gal_tnewcomment_(tk);
                tk->state = GAL_TS_COMMENTSTART;
            } else if (gal_tlookahead_(tk, "doctype", 1)) {
                tk->i += 7;
                tk->state = GAL_TS_DOCTYPE;
            } else if (gal_tlookahead_(tk, "[CDATA[", 0)) {
                tk->i += 7;
                if (tk->foreign) {
                    tk->state = GAL_TS_CDATA;
                } else {
                    gal_terr_(tk, "cdata-in-html-content");
                    gal_tnewcomment_(tk);
                    gal_bput_(tk->t, &tk->tb, "[CDATA[", 7);
                    tk->state = GAL_TS_BOGUSCOMMENT;
                }
            } else {
                gal_terr_(tk, "incorrectly-opened-comment");
                gal_tnewcomment_(tk);
                tk->state = GAL_TS_BOGUSCOMMENT;
            }
            break;
        case GAL_TS_COMMENTSTART:
            if (c == '-') { tk->i++; tk->state = GAL_TS_COMMENTSTARTDASH; }
            else if (c == '>') { tk->i++; gal_terr_(tk, "abrupt-closing-of-empty-comment"); tk->state = GAL_TS_DATA; EMIT(GAL_TK_COMMENT); }
            else tk->state = GAL_TS_COMMENT;
            break;
        case GAL_TS_COMMENTSTARTDASH:
            if (c == '-') { tk->i++; tk->state = GAL_TS_COMMENTEND; }
            else if (c == '>') { tk->i++; gal_terr_(tk, "abrupt-closing-of-empty-comment"); tk->state = GAL_TS_DATA; EMIT(GAL_TK_COMMENT); }
            else if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-comment"); tk->pending = GAL_TK_EOF; tk->type = GAL_TK_COMMENT; return GAL_TK_COMMENT; }
            else { gal_bputc_(tk->t, &tk->tb, '-'); tk->state = GAL_TS_COMMENT; }
            break;
        case GAL_TS_COMMENT: {
            iz j = tk->i;
            while (j < n && s[j] != '<' && s[j] != '-' && s[j]) j++;
            gal_bput_(tk->t, &tk->tb, (char const *)s + tk->i, j - tk->i);
            tk->i = j;
            c = C;
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-comment"); tk->pending = GAL_TK_EOF; tk->type = GAL_TK_COMMENT; return GAL_TK_COMMENT; }
            tk->i++;
            if (c == '<') { gal_bputc_(tk->t, &tk->tb, '<'); tk->state = GAL_TS_COMMENTLT; }
            else if (c == '-') tk->state = GAL_TS_COMMENTENDDASH;
            else { gal_terr_(tk, "unexpected-null-character"); gal_bput_(tk->t, &tk->tb, GAL_FFFD, 3); }
            break;
        }
        case GAL_TS_COMMENTLT:
            if (c == '!') { tk->i++; gal_bputc_(tk->t, &tk->tb, '!'); tk->state = GAL_TS_COMMENTLTBANG; }
            else if (c == '<') { tk->i++; gal_bputc_(tk->t, &tk->tb, '<'); }
            else tk->state = GAL_TS_COMMENT;
            break;
        case GAL_TS_COMMENTLTBANG:
            if (c == '-') { tk->i++; tk->state = GAL_TS_COMMENTLTBANGDASH; }
            else tk->state = GAL_TS_COMMENT;
            break;
        case GAL_TS_COMMENTLTBANGDASH:
            if (c == '-') { tk->i++; tk->state = GAL_TS_COMMENTLTBANGDASHDASH; }
            else tk->state = GAL_TS_COMMENTENDDASH;
            break;
        case GAL_TS_COMMENTLTBANGDASHDASH:
            if (c != '>' && c != GAL_TEOF) gal_terr_(tk, "nested-comment");
            tk->state = GAL_TS_COMMENTEND;
            break;
        case GAL_TS_COMMENTENDDASH:
            if (c == '-') { tk->i++; tk->state = GAL_TS_COMMENTEND; }
            else if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-comment"); tk->pending = GAL_TK_EOF; tk->type = GAL_TK_COMMENT; return GAL_TK_COMMENT; }
            else { gal_bputc_(tk->t, &tk->tb, '-'); tk->state = GAL_TS_COMMENT; }
            break;
        case GAL_TS_COMMENTEND:
            if (c == '>') { tk->i++; tk->state = GAL_TS_DATA; EMIT(GAL_TK_COMMENT); }
            else if (c == '!') { tk->i++; tk->state = GAL_TS_COMMENTENDBANG; }
            else if (c == '-') { tk->i++; gal_bputc_(tk->t, &tk->tb, '-'); }
            else if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-comment"); tk->pending = GAL_TK_EOF; tk->type = GAL_TK_COMMENT; return GAL_TK_COMMENT; }
            else { gal_bput_(tk->t, &tk->tb, "--", 2); tk->state = GAL_TS_COMMENT; }
            break;
        case GAL_TS_COMMENTENDBANG:
            if (c == '-') { tk->i++; gal_bput_(tk->t, &tk->tb, "--!", 3); tk->state = GAL_TS_COMMENTENDDASH; }
            else if (c == '>') { tk->i++; gal_terr_(tk, "incorrectly-closed-comment"); tk->state = GAL_TS_DATA; EMIT(GAL_TK_COMMENT); }
            else if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-comment"); tk->pending = GAL_TK_EOF; tk->type = GAL_TK_COMMENT; return GAL_TK_COMMENT; }
            else { gal_bput_(tk->t, &tk->tb, "--!", 3); tk->state = GAL_TS_COMMENT; }
            break;
        case GAL_TS_DOCTYPE:
            if (gal_isspace_(c)) { tk->i++; tk->state = GAL_TS_BEFOREDOCTYPENAME; }
            else if (c == '>') tk->state = GAL_TS_BEFOREDOCTYPENAME;
            else if (c == GAL_TEOF) {
                gal_terr_(tk, "eof-in-doctype");
                gal_tnewdoctype_(tk);
                tk->quirks = 1;
                tk->pending = GAL_TK_EOF;
                return GAL_TK_DOCTYPE;
            } else {
                gal_terr_(tk, "missing-whitespace-before-doctype-name");
                tk->state = GAL_TS_BEFOREDOCTYPENAME;
            }
            break;
        case GAL_TS_BEFOREDOCTYPENAME:
            if (gal_isspace_(c)) { tk->i++; break; }
            gal_tnewdoctype_(tk);
            if (c == '>') {
                tk->i++;
                gal_terr_(tk, "missing-doctype-name");
                tk->quirks = 1;
                tk->state = GAL_TS_DATA;
                return GAL_TK_DOCTYPE;
            }
            if (c == GAL_TEOF) {
                gal_terr_(tk, "eof-in-doctype");
                tk->quirks = 1;
                tk->pending = GAL_TK_EOF;
                return GAL_TK_DOCTYPE;
            }
            tk->hasname = 1;
            tk->state = GAL_TS_DOCTYPENAME;
            break;
        case GAL_TS_DOCTYPENAME:
            if (c == GAL_TEOF) {
                gal_terr_(tk, "eof-in-doctype");
                tk->quirks = 1;
                tk->pending = GAL_TK_EOF;
                return GAL_TK_DOCTYPE;
            }
            tk->i++;
            if (gal_isspace_(c)) tk->state = GAL_TS_AFTERDOCTYPENAME;
            else if (c == '>') { tk->state = GAL_TS_DATA; return GAL_TK_DOCTYPE; }
            else if (c == 0) { gal_terr_(tk, "unexpected-null-character"); gal_bput_(tk->t, &tk->name, GAL_FFFD, 3); }
            else gal_bputc_(tk->t, &tk->name, (char)gal_lower_((u8)c));
            break;
        case GAL_TS_AFTERDOCTYPENAME:
            if (gal_isspace_(c)) { tk->i++; break; }
            if (c == '>') { tk->i++; tk->state = GAL_TS_DATA; return GAL_TK_DOCTYPE; }
            if (c == GAL_TEOF) {
                gal_terr_(tk, "eof-in-doctype");
                tk->quirks = 1;
                tk->pending = GAL_TK_EOF;
                return GAL_TK_DOCTYPE;
            }
            if (gal_tlookahead_(tk, "public", 1)) { tk->i += 6; tk->state = GAL_TS_AFTERDOCTYPEPUBKW; }
            else if (gal_tlookahead_(tk, "system", 1)) { tk->i += 6; tk->state = GAL_TS_AFTERDOCTYPESYSKW; }
            else {
                gal_terr_(tk, "invalid-character-sequence-after-doctype-name");
                tk->quirks = 1;
                tk->state = GAL_TS_BOGUSDOCTYPE;
            }
            break;
        case GAL_TS_AFTERDOCTYPEPUBKW:
        case GAL_TS_AFTERDOCTYPESYSKW:
        case GAL_TS_BEFOREDOCTYPEPUB:
        case GAL_TS_BEFOREDOCTYPESYS: {
            i32 st = tk->state;
            b32 pub = st == GAL_TS_AFTERDOCTYPEPUBKW || st == GAL_TS_BEFOREDOCTYPEPUB;
            b32 kw = st == GAL_TS_AFTERDOCTYPEPUBKW || st == GAL_TS_AFTERDOCTYPESYSKW;
            if (gal_isspace_(c)) {
                tk->i++;
                if (kw) tk->state = pub ? GAL_TS_BEFOREDOCTYPEPUB : GAL_TS_BEFOREDOCTYPESYS;
                break;
            }
            if (c == '"' || c == '\'') {
                tk->i++;
                if (kw) gal_terr_(tk, pub ? "missing-whitespace-after-doctype-public-keyword"
                                          : "missing-whitespace-after-doctype-system-keyword");
                if (pub) { tk->haspub = 1; tk->pub = tk->tb.len; tk->publen = 0; }
                else { tk->hassys = 1; tk->sys = tk->tb.len; tk->syslen = 0; }
                tk->state = pub ? (c == '"' ? GAL_TS_DOCTYPEPUBDQ : GAL_TS_DOCTYPEPUBSQ)
                                : (c == '"' ? GAL_TS_DOCTYPESYSDQ : GAL_TS_DOCTYPESYSSQ);
                break;
            }
            if (c == '>') {
                tk->i++;
                gal_terr_(tk, pub ? "missing-doctype-public-identifier" : "missing-doctype-system-identifier");
                tk->quirks = 1;
                tk->state = GAL_TS_DATA;
                return GAL_TK_DOCTYPE;
            }
            if (c == GAL_TEOF) {
                gal_terr_(tk, "eof-in-doctype");
                tk->quirks = 1;
                tk->pending = GAL_TK_EOF;
                return GAL_TK_DOCTYPE;
            }
            gal_terr_(tk, pub ? "missing-quote-before-doctype-public-identifier"
                              : "missing-quote-before-doctype-system-identifier");
            tk->quirks = 1;
            tk->state = GAL_TS_BOGUSDOCTYPE;
            break;
        }
        case GAL_TS_DOCTYPEPUBDQ:
        case GAL_TS_DOCTYPEPUBSQ:
        case GAL_TS_DOCTYPESYSDQ:
        case GAL_TS_DOCTYPESYSSQ: {
            i32 st = tk->state;
            b32 pub = st == GAL_TS_DOCTYPEPUBDQ || st == GAL_TS_DOCTYPEPUBSQ;
            u8 q = st == GAL_TS_DOCTYPEPUBDQ || st == GAL_TS_DOCTYPESYSDQ ? '"' : '\'';
            if (c == GAL_TEOF) {
                gal_terr_(tk, "eof-in-doctype");
                tk->quirks = 1;
                tk->pending = GAL_TK_EOF;
                return GAL_TK_DOCTYPE;
            }
            tk->i++;
            if (c == q) {
                tk->state = pub ? GAL_TS_AFTERDOCTYPEPUB : GAL_TS_AFTERDOCTYPESYS;
            } else if (c == '>') {
                gal_terr_(tk, pub ? "abrupt-doctype-public-identifier" : "abrupt-doctype-system-identifier");
                tk->quirks = 1;
                tk->state = GAL_TS_DATA;
                return GAL_TK_DOCTYPE;
            } else {
                if (c == 0) { gal_terr_(tk, "unexpected-null-character"); gal_bput_(tk->t, &tk->tb, GAL_FFFD, 3); }
                else gal_bputc_(tk->t, &tk->tb, (char)c);
                if (pub) tk->publen = tk->tb.len - tk->pub;
                else tk->syslen = tk->tb.len - tk->sys;
            }
            break;
        }
        case GAL_TS_AFTERDOCTYPEPUB:
        case GAL_TS_BETWEENDOCTYPEIDS: {
            b32 after = tk->state == GAL_TS_AFTERDOCTYPEPUB;
            if (gal_isspace_(c)) { tk->i++; tk->state = GAL_TS_BETWEENDOCTYPEIDS; break; }
            if (c == '>') { tk->i++; tk->state = GAL_TS_DATA; return GAL_TK_DOCTYPE; }
            if (c == '"' || c == '\'') {
                tk->i++;
                if (after) gal_terr_(tk, "missing-whitespace-between-doctype-public-and-system-identifiers");
                tk->hassys = 1;
                tk->sys = tk->tb.len;
                tk->syslen = 0;
                tk->state = c == '"' ? GAL_TS_DOCTYPESYSDQ : GAL_TS_DOCTYPESYSSQ;
                break;
            }
            if (c == GAL_TEOF) {
                gal_terr_(tk, "eof-in-doctype");
                tk->quirks = 1;
                tk->pending = GAL_TK_EOF;
                return GAL_TK_DOCTYPE;
            }
            gal_terr_(tk, "missing-quote-before-doctype-system-identifier");
            tk->quirks = 1;
            tk->state = GAL_TS_BOGUSDOCTYPE;
            break;
        }
        case GAL_TS_AFTERDOCTYPESYS:
            if (gal_isspace_(c)) { tk->i++; break; }
            if (c == '>') { tk->i++; tk->state = GAL_TS_DATA; return GAL_TK_DOCTYPE; }
            if (c == GAL_TEOF) {
                gal_terr_(tk, "eof-in-doctype");
                tk->quirks = 1;
                tk->pending = GAL_TK_EOF;
                return GAL_TK_DOCTYPE;
            }
            gal_terr_(tk, "unexpected-character-after-doctype-system-identifier");
            tk->state = GAL_TS_BOGUSDOCTYPE;
            break;
        case GAL_TS_BOGUSDOCTYPE:
            if (c == GAL_TEOF) { tk->pending = GAL_TK_EOF; return GAL_TK_DOCTYPE; }
            tk->i++;
            if (c == '>') { tk->state = GAL_TS_DATA; return GAL_TK_DOCTYPE; }
            if (c == 0) gal_terr_(tk, "unexpected-null-character");
            break;
        case GAL_TS_CDATA: {
            iz j = tk->i;
            while (j < n && s[j] != ']') j++;
            gal_tslice_(tk, tk->i, j - tk->i);
            tk->i = j;
            c = C;
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-cdata"); EMITEOF(); }
            tk->i++;
            tk->state = GAL_TS_CDATABRACKET;
            break;
        }
        case GAL_TS_CDATABRACKET:
            if (c == ']') { tk->i++; tk->state = GAL_TS_CDATAEND; }
            else { gal_tchar_(tk, ']'); tk->state = GAL_TS_CDATA; }
            break;
        case GAL_TS_CDATAEND:
            if (c == ']') { tk->i++; gal_tchar_(tk, ']'); }
            else if (c == '>') { tk->i++; tk->state = GAL_TS_DATA; }
            else { gal_tchars_(tk, "]]", 2); tk->state = GAL_TS_CDATA; }
            break;
        case GAL_TS_PIOPEN:
            if (c != GAL_TEOF && (gal_isalpha_(c) || c == '_')) { tk->state = GAL_TS_PITARGET; break; }
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-processing-instruction"); EMITEOF(); }
            gal_terr_(tk, "invalid-first-character-of-processing-instruction-target");
            gal_tnewcomment_(tk);
            gal_bputc_(tk->t, &tk->tb, '?');
            tk->state = GAL_TS_BOGUSCOMMENT;
            break;
        case GAL_TS_PITARGET:
            if (gal_isspace_(c) || c == '?' || c == '>') {
                gal_str tg = {tk->tmp.data, tk->tmp.len};
                if (gal_strieq_(tg, S("xml")) || gal_strieq_(tg, S("xml-stylesheet"))) {
                    gal_terr_(tk, "disallowed-processing-instruction-target");
                    gal_tnewcomment_(tk);
                    gal_bputc_(tk->t, &tk->tb, '?');
                    gal_bput_(tk->t, &tk->tb, tk->tmp.data, tk->tmp.len);
                    tk->state = GAL_TS_BOGUSCOMMENT;
                    break;
                }
                tk->type = GAL_TK_PI;
                tk->name.len = 0;
                gal_bput_(tk->t, &tk->name, tk->tmp.data, tk->tmp.len);
                tk->tb.len = 0;
                tk->state = GAL_TS_AFTERPITARGET;
                break;
            }
            if (c != GAL_TEOF && (gal_isalnum_(c) || c == '-' || c == '_')) {
                tk->i++;
                gal_bputc_(tk->t, &tk->tmp, (char)c);
                break;
            }
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-processing-instruction"); EMITEOF(); }
            gal_terr_(tk, "invalid-processing-instruction-target");
            gal_tnewcomment_(tk);
            gal_bputc_(tk->t, &tk->tb, '?');
            gal_bput_(tk->t, &tk->tb, tk->tmp.data, tk->tmp.len);
            tk->state = GAL_TS_BOGUSCOMMENT;
            break;
        case GAL_TS_AFTERPITARGET:
            if (gal_isspace_(c)) { tk->i++; break; }
            tk->state = GAL_TS_PIDATA;
            break;
        case GAL_TS_PIDATA: {
            iz j = tk->i;
            while (j < n && s[j] != '?' && s[j] != '>') j++;
            gal_bput_(tk->t, &tk->tb, (char const *)s + tk->i, j - tk->i);
            tk->i = j;
            c = C;
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-processing-instruction"); EMITEOF(); }
            tk->i++;
            if (c == '?') tk->state = GAL_TS_PIQUESTION;
            else { tk->state = GAL_TS_DATA; EMIT(GAL_TK_PI); }
            break;
        }
        case GAL_TS_PIQUESTION:
            if (c == '>') { tk->i++; tk->state = GAL_TS_DATA; EMIT(GAL_TK_PI); }
            if (c == GAL_TEOF) { gal_terr_(tk, "eof-in-processing-instruction"); EMITEOF(); }
            gal_bputc_(tk->t, &tk->tb, '?');
            tk->state = GAL_TS_PIDATA;
            break;
        }
    }
#undef C
#undef EMIT
#undef EMITEOF
}

// The characters of the current character token.
static gal_str gal_tcharsof_(gal_tok *tk)
{
    gal_str r;
    if (tk->cl) { r.data = (char const *)tk->s + tk->cs; r.len = tk->cl; }
    else { r.data = tk->cb.data; r.len = tk->cb.len; }
    return r;
}

static void gal_tinit_(gal_tok *tk, gal_t *t, gal_str in)
{
    gal_zero_(tk, (iz)sizeof(*tk));
    tk->t = t;
    tk->s = (u8 const *)in.data;
    tk->n = in.len;
}

// ----------------------------------------------------------------------
// The tokenizer alone (gal_html_tokens)
// ----------------------------------------------------------------------

typedef struct {
    gal_t    t;
    gal_str  html, last;
    i32      state;
    void   (*fn)(void *, gal_token const *);
    void    *u;
    i32      nerrors;
} gal_tokrun;

static void gal_tokrun_(void *arg)
{
    gal_tokrun *R = (gal_tokrun *)arg;
    gal_t *t = &R->t;
    gal_tok tk;
    gal_tinit_(&tk, t, gal_hprep_(t, R->html, 0));
    static i32 const map[] = {GAL_TS_DATA, GAL_TS_RCDATA, GAL_TS_RAWTEXT, GAL_TS_SCRIPT,
                              GAL_TS_PLAINTEXT, GAL_TS_CDATA};
    tk.state = R->state >= 0 && R->state < countof(map) ? map[R->state] : GAL_TS_DATA;
    gal_bputs_(t, &tk.last, R->last);
    gal_str *pairs = 0;
    i32 npairs = 0, cpairs = 0;
    for (;;) {
        i32 ty = gal_tnext_(&tk);
        gal_token o;
        gal_zero_(&o, (iz)sizeof(o));
        o.type = ty;
        switch (ty) {
        case GAL_TK_CHARS:
            o.data = gal_tcharsof_(&tk);
            break;
        case GAL_TK_START:
        case GAL_TK_END:
            o.name.data = tk.name.data; o.name.len = tk.name.len;
            npairs = 0;
            for (i32 k = 0; k < tk.nattrs; k++) {
                gal_tattr *a = &tk.attrs[k];
                if (a->drop) continue;
                gal_str nm = {tk.tb.data + a->name, a->namelen};
                gal_str va = {tk.tb.data + a->value, a->valuelen};
                *PUSH(t, pairs, npairs, cpairs) = nm;
                *PUSH(t, pairs, npairs, cpairs) = va;
            }
            o.attrs = pairs;
            o.nattrs = npairs / 2;
            o.selfclosing = tk.selfclosing;
            break;
        case GAL_TK_COMMENT:
            o.data.data = tk.tb.data; o.data.len = tk.tb.len;
            break;
        case GAL_TK_PI:
            o.name.data = tk.name.data; o.name.len = tk.name.len;
            o.data.data = tk.tb.data; o.data.len = tk.tb.len;
            break;
        case GAL_TK_DOCTYPE:
            o.name.data = tk.name.data; o.name.len = tk.name.len;
            o.hasname = tk.hasname;
            o.haspub = tk.haspub;
            o.hassys = tk.hassys;
            o.pub.data = tk.tb.data + tk.pub; o.pub.len = tk.publen;
            o.sys.data = tk.tb.data + tk.sys; o.sys.len = tk.syslen;
            o.quirks = tk.quirks;
            break;
        }
        if (o.name.len == 0) o.name.data = "";
        if (o.data.len == 0) o.data.data = "";
        if (o.pub.len == 0) o.pub.data = "";
        if (o.sys.len == 0) o.sys.data = "";
        R->fn(R->u, &o);
        if (ty == GAL_TK_EOF) break;
    }
    R->nerrors = tk.nerrors;
}

int32_t gal_html_tokens(gal_ctx *cx, gal_arena *a, gal_str html, int32_t state,
                        gal_str last, void (*fn)(void *u, gal_token const *), void *u)
{
    if (!cx || !a || !fn || html.len < 0) return -1;
    gal_tokrun R;
    gal_zero_(&R, (iz)sizeof(R));
    R.t.cx = cx;
    R.t.arena = a;
    R.html = html;
    R.last = last;
    R.state = state;
    R.fn = fn;
    R.u = u;
    if (!gal_run_(&R.t, &cx->host, gal_tokrun_, &R)) return -1;
    return R.nerrors;
}

// ----------------------------------------------------------------------
// HTML: tree construction
// ----------------------------------------------------------------------

enum {
    GAL_IM_INITIAL, GAL_IM_BEFOREHTML, GAL_IM_BEFOREHEAD, GAL_IM_INHEAD,
    GAL_IM_INHEADNOSCRIPT, GAL_IM_AFTERHEAD, GAL_IM_INBODY, GAL_IM_TEXT,
    GAL_IM_INTABLE, GAL_IM_INTABLETEXT, GAL_IM_INCAPTION, GAL_IM_INCOLGROUP,
    GAL_IM_INTBODY, GAL_IM_INROW, GAL_IM_INCELL, GAL_IM_INTEMPLATE,
    GAL_IM_AFTERBODY, GAL_IM_INFRAMESET, GAL_IM_AFTERFRAMESET,
    GAL_IM_AFTERAFTERBODY, GAL_IM_AFTERAFTERFRAMESET,
};

// Character runs given to the insertion modes are all of one class.
enum { GAL_CC_WS, GAL_CC_NUL, GAL_CC_OTHER };

// Scopes for "has an element in scope".
enum { GAL_SC_DEFAULT, GAL_SC_LIST, GAL_SC_BUTTON, GAL_SC_TABLE };

// The stack of open elements holds at most GAL_MAX_DEPTH elements. Start
// tags that would push past GAL_HFULL elements are inserted as childless
// elements and counted (p->over); the next end tags only uncount them.
// Content past the limit thus lands in the deepest open element, and no
// stack walk is longer than GAL_MAX_DEPTH. The slack below the capacity
// covers the few elements one token can push implicitly (tbody, tr).
#define GAL_HFULL (GAL_MAX_DEPTH - 8)
// The list of active formatting elements is capped the same way.
#define GAL_HAFEMAX (GAL_MAX_DEPTH * 2)

typedef struct gal_hp gal_hp;
struct gal_hp {
    gal_t   *t;
    gal_doc *d;
    gal_tok  tk;
    i32      mode, orig;
    i32     *st;  i32 nst;          // stack of open elements, st[0] the html element
    i32      over;                  // start tags counted past the depth limit
    i32     *afe; i32 nafe;         // active formatting elements; 0 is a marker
    i32     *tm;  i32 ntm;          // stack of template insertion modes
    i32      head, form;
    b32      fsok, foster, scripting, skiplf, srcdoc;
    i32      ctx;                   // fragment context element (detached), or 0
    i32      root;                  // fragment: the root html element
    u8      *mk;  i32 cmk;          // per node: 1 on the stack, 2 in the formatting list
    gal_buf  ttext;                 // pending table characters
    b32      hassc;                 // a selectedcontent element was made
    // the token being processed
    i32      ty;
    gal_atom tag;                   // start and end tags
    gal_str  cs;                    // characters
    i32      cc;                    // their class
};

#define GAL_ONSTACK 1
#define GAL_INAFE   2
#define NODE(x) (p->d->nodes[x])

static b32 gal_his_(gal_hp *p, i32 n, gal_atom a) { return n && NODE(n).ns == GAL_NS_HTML && NODE(n).name == a; }
static i32 gal_hcur_(gal_hp *p) { return p->nst ? p->st[p->nst-1] : 0; }
static i32 gal_hadjcur_(gal_hp *p) { return p->ctx && p->nst == 1 ? p->ctx : gal_hcur_(p); }

static void gal_herr_(gal_hp *p, char const *what) { gal_terr_(&p->tk, what); }

static void gal_hmkgrow_(gal_hp *p)
{
    if (p->d->nnodes > p->cmk) GROW(p->t, p->mk, p->cmk, p->d->nnodes);
}

static void gal_hpush_(gal_hp *p, i32 n)
{
    if (p->nst >= GAL_MAX_DEPTH) { p->over++; return; }
    p->st[p->nst++] = n;
    p->mk[n] |= GAL_ONSTACK;
}

static void gal_hpop_(gal_hp *p)
{
    if (!p->nst) return;
    i32 n = p->st[--p->nst];
    p->mk[n] &= (u8)~GAL_ONSTACK;
}

// Pop until node n has been popped.
static void gal_hpopto_(gal_hp *p, i32 n)
{
    while (p->nst) {
        i32 c = p->st[p->nst-1];
        gal_hpop_(p);
        if (c == n) break;
    }
}

// Pop until an HTML element named a has been popped.
static void gal_hpopname_(gal_hp *p, gal_atom a)
{
    while (p->nst) {
        i32 c = p->st[p->nst-1];
        gal_hpop_(p);
        if (gal_his_(p, c, a)) break;
    }
}

static void gal_hstackremove_(gal_hp *p, i32 n)
{
    for (i32 k = p->nst - 1; k >= 0; k--) {
        if (p->st[k] != n) continue;
        gal_move_(p->st + k, p->st + k + 1, (iz)(p->nst - k - 1) * (iz)sizeof(i32));
        p->nst--;
        p->mk[n] &= (u8)~GAL_ONSTACK;
        return;
    }
}

static i32 gal_hstackindex_(gal_hp *p, i32 n)
{
    for (i32 k = p->nst - 1; k >= 0; k--) if (p->st[k] == n) return k;
    return -1;
}

// The special category.
static b32 gal_hspecial_(gal_hp *p, i32 n)
{
    gal_node *nd = &NODE(n);
    if (nd->ns == GAL_NS_HTML) {
        switch (nd->name) {
        case GAL_A_address: case GAL_A_applet: case GAL_A_area: case GAL_A_article:
        case GAL_A_aside: case GAL_A_base: case GAL_A_basefont: case GAL_A_bgsound:
        case GAL_A_blockquote: case GAL_A_body: case GAL_A_br: case GAL_A_button:
        case GAL_A_caption: case GAL_A_center: case GAL_A_col: case GAL_A_colgroup:
        case GAL_A_dd: case GAL_A_details: case GAL_A_dir: case GAL_A_div: case GAL_A_dl:
        case GAL_A_dt: case GAL_A_embed: case GAL_A_fieldset: case GAL_A_figcaption:
        case GAL_A_figure: case GAL_A_footer: case GAL_A_form: case GAL_A_frame:
        case GAL_A_frameset: case GAL_A_h1: case GAL_A_h2: case GAL_A_h3: case GAL_A_h4:
        case GAL_A_h5: case GAL_A_h6: case GAL_A_head: case GAL_A_header: case GAL_A_hgroup:
        case GAL_A_hr: case GAL_A_html: case GAL_A_iframe: case GAL_A_img: case GAL_A_input:
        case GAL_A_keygen: case GAL_A_li: case GAL_A_link: case GAL_A_listing: case GAL_A_main:
        case GAL_A_marquee: case GAL_A_menu: case GAL_A_meta: case GAL_A_nav:
        case GAL_A_noembed: case GAL_A_noframes: case GAL_A_noscript: case GAL_A_object:
        case GAL_A_ol: case GAL_A_p: case GAL_A_param: case GAL_A_plaintext: case GAL_A_pre:
        case GAL_A_script: case GAL_A_search: case GAL_A_section: case GAL_A_select:
        case GAL_A_source: case GAL_A_style: case GAL_A_summary: case GAL_A_table:
        case GAL_A_tbody: case GAL_A_td: case GAL_A_template: case GAL_A_textarea:
        case GAL_A_tfoot: case GAL_A_th: case GAL_A_thead: case GAL_A_title: case GAL_A_tr:
        case GAL_A_track: case GAL_A_ul: case GAL_A_wbr: case GAL_A_xmp:
            return 1;
        }
        return 0;
    }
    if (nd->ns == GAL_NS_MATHML) {
        return nd->name == GAL_A_mi || nd->name == GAL_A_mo || nd->name == GAL_A_mn ||
               nd->name == GAL_A_ms || nd->name == GAL_A_mtext || nd->name == GAL_A_annotation_xml;
    }
    if (nd->ns == GAL_NS_SVG) {
        return nd->name == GAL_A_foreignObject || nd->name == GAL_A_desc || nd->name == GAL_A_title;
    }
    return 0;
}

static b32 gal_hboundary_(gal_hp *p, i32 n, i32 scope)
{
    gal_node *nd = &NODE(n);
    if (scope == GAL_SC_TABLE) {
        return nd->ns == GAL_NS_HTML && (nd->name == GAL_A_html || nd->name == GAL_A_table ||
                                         nd->name == GAL_A_template);
    }
    if (nd->ns == GAL_NS_HTML) {
        switch (nd->name) {
        case GAL_A_applet: case GAL_A_caption: case GAL_A_html: case GAL_A_table:
        case GAL_A_td: case GAL_A_th: case GAL_A_marquee: case GAL_A_object:
        case GAL_A_select: case GAL_A_template:
            return 1;
        case GAL_A_ol: case GAL_A_ul: return scope == GAL_SC_LIST;
        case GAL_A_button: return scope == GAL_SC_BUTTON;
        }
        return 0;
    }
    if (nd->ns == GAL_NS_MATHML) {
        return nd->name == GAL_A_mi || nd->name == GAL_A_mo || nd->name == GAL_A_mn ||
               nd->name == GAL_A_ms || nd->name == GAL_A_mtext || nd->name == GAL_A_annotation_xml;
    }
    if (nd->ns == GAL_NS_SVG) {
        return nd->name == GAL_A_foreignObject || nd->name == GAL_A_desc || nd->name == GAL_A_title;
    }
    return 0;
}

// Has an HTML element named a in the given scope.
static b32 gal_hinscope_(gal_hp *p, gal_atom a, i32 scope)
{
    for (i32 k = p->nst - 1; k >= 0; k--) {
        i32 n = p->st[k];
        if (gal_his_(p, n, a)) return 1;
        if (gal_hboundary_(p, n, scope)) return 0;
    }
    return 0;
}

// Has the node itself in (default) scope.
static b32 gal_hnodeinscope_(gal_hp *p, i32 node)
{
    for (i32 k = p->nst - 1; k >= 0; k--) {
        i32 n = p->st[k];
        if (n == node) return 1;
        if (gal_hboundary_(p, n, GAL_SC_DEFAULT)) return 0;
    }
    return 0;
}

static b32 gal_hhasheading_(gal_hp *p)
{
    for (i32 k = p->nst - 1; k >= 0; k--) {
        i32 n = p->st[k];
        if (NODE(n).ns == GAL_NS_HTML) {
            gal_atom a = NODE(n).name;
            if (a == GAL_A_h1 || a == GAL_A_h2 || a == GAL_A_h3 || a == GAL_A_h4 ||
                a == GAL_A_h5 || a == GAL_A_h6) return 1;
        }
        if (gal_hboundary_(p, n, GAL_SC_DEFAULT)) return 0;
    }
    return 0;
}

static b32 gal_hheading_(gal_atom a)
{
    return a == GAL_A_h1 || a == GAL_A_h2 || a == GAL_A_h3 || a == GAL_A_h4 ||
           a == GAL_A_h5 || a == GAL_A_h6;
}

static b32 gal_hhastemplate_(gal_hp *p)
{
    for (i32 k = p->nst - 1; k >= 0; k--) if (gal_his_(p, p->st[k], GAL_A_template)) return 1;
    return 0;
}

static b32 gal_himplied_(gal_atom a, b32 thorough)
{
    switch (a) {
    case GAL_A_dd: case GAL_A_dt: case GAL_A_li: case GAL_A_optgroup: case GAL_A_option:
    case GAL_A_p: case GAL_A_rb: case GAL_A_rp: case GAL_A_rt: case GAL_A_rtc:
        return 1;
    case GAL_A_caption: case GAL_A_colgroup: case GAL_A_tbody: case GAL_A_td:
    case GAL_A_tfoot: case GAL_A_th: case GAL_A_thead: case GAL_A_tr:
        return thorough;
    }
    return 0;
}

// Generate implied end tags, except for HTML elements named except.
static void gal_hgenimplied_(gal_hp *p, gal_atom except)
{
    for (;;) {
        i32 c = gal_hcur_(p);
        if (!c || NODE(c).ns != GAL_NS_HTML || NODE(c).name == except || !gal_himplied_(NODE(c).name, 0)) return;
        gal_hpop_(p);
    }
}

static void gal_hgenthorough_(gal_hp *p)
{
    for (;;) {
        i32 c = gal_hcur_(p);
        if (!c || NODE(c).ns != GAL_NS_HTML || !gal_himplied_(NODE(c).name, 1)) return;
        gal_hpop_(p);
    }
}

// Is a ancestor-or-self of b (bounded walk: trees are at most a few
// GAL_MAX_DEPTH deep while parsing).
static b32 gal_hancestor_(gal_hp *p, i32 a, i32 b)
{
    for (i32 k = 0; b && k < 4 * GAL_MAX_DEPTH + 64; k++) {
        if (a == b) return 1;
        b = NODE(b).parent;
    }
    return 0;
}

// The appropriate place for inserting a node: (*par, *ref).
static void gal_hplace_(gal_hp *p, i32 target, i32 *par, i32 *ref)
{
    if (!target) target = gal_hcur_(p);
    *ref = 0;
    *par = target;
    if (p->foster && NODE(target).ns == GAL_NS_HTML) {
        gal_atom a = NODE(target).name;
        if (a == GAL_A_table || a == GAL_A_tbody || a == GAL_A_tfoot || a == GAL_A_thead || a == GAL_A_tr) {
            i32 k = p->nst - 1;
            while (k >= 0 && !gal_his_(p, p->st[k], GAL_A_template) && !gal_his_(p, p->st[k], GAL_A_table)) k--;
            if (k < 0) { *par = p->st[0]; return; }
            i32 lt = p->st[k];
            if (gal_his_(p, lt, GAL_A_template)) { *par = lt; return; }
            if (NODE(lt).parent) { *par = NODE(lt).parent; *ref = lt; return; }
            *par = k ? p->st[k-1] : p->st[0];
        }
    }
}

// Insert a node at (par, ref), unless the document would get a second
// element or a cycle would form.
static void gal_hput_(gal_hp *p, i32 node, i32 par, i32 ref)
{
    if (!par) {
        i32 c = NODE(0).first;
        for (; c; c = NODE(c).next) if (NODE(c).type == GAL_ELEMENT && NODE(node).type == GAL_ELEMENT) return;
    }
    // only a node with children can be an ancestor of par (new nodes
    // have none, so the walk is skipped on the common path)
    if ((NODE(node).first || node == par) && gal_hancestor_(p, node, par)) return;
    if (ref && NODE(ref).parent != par) ref = 0;
    gal_insert_(p->d, par, node, ref);
}

// SVG attribute names with capitals, keyed by their lowercase form.
static char const *const gal_svgattrs_[][2] = {
    {"attributename", "attributeName"}, {"attributetype", "attributeType"},
    {"basefrequency", "baseFrequency"}, {"baseprofile", "baseProfile"},
    {"calcmode", "calcMode"}, {"clippathunits", "clipPathUnits"},
    {"diffuseconstant", "diffuseConstant"}, {"edgemode", "edgeMode"},
    {"filterunits", "filterUnits"}, {"glyphref", "glyphRef"},
    {"gradienttransform", "gradientTransform"}, {"gradientunits", "gradientUnits"},
    {"kernelmatrix", "kernelMatrix"}, {"kernelunitlength", "kernelUnitLength"},
    {"keypoints", "keyPoints"}, {"keysplines", "keySplines"}, {"keytimes", "keyTimes"},
    {"lengthadjust", "lengthAdjust"}, {"limitingconeangle", "limitingConeAngle"},
    {"markerheight", "markerHeight"}, {"markerunits", "markerUnits"},
    {"markerwidth", "markerWidth"}, {"maskcontentunits", "maskContentUnits"},
    {"maskunits", "maskUnits"}, {"numoctaves", "numOctaves"}, {"pathlength", "pathLength"},
    {"patterncontentunits", "patternContentUnits"}, {"patterntransform", "patternTransform"},
    {"patternunits", "patternUnits"}, {"pointsatx", "pointsAtX"}, {"pointsaty", "pointsAtY"},
    {"pointsatz", "pointsAtZ"}, {"preservealpha", "preserveAlpha"},
    {"preserveaspectratio", "preserveAspectRatio"}, {"primitiveunits", "primitiveUnits"},
    {"refx", "refX"}, {"refy", "refY"}, {"repeatcount", "repeatCount"},
    {"repeatdur", "repeatDur"}, {"requiredextensions", "requiredExtensions"},
    {"requiredfeatures", "requiredFeatures"}, {"specularconstant", "specularConstant"},
    {"specularexponent", "specularExponent"}, {"spreadmethod", "spreadMethod"},
    {"startoffset", "startOffset"}, {"stddeviation", "stdDeviation"},
    {"stitchtiles", "stitchTiles"}, {"surfacescale", "surfaceScale"},
    {"systemlanguage", "systemLanguage"}, {"tablevalues", "tableValues"},
    {"targetx", "targetX"}, {"targety", "targetY"}, {"textlength", "textLength"},
    {"viewbox", "viewBox"}, {"viewtarget", "viewTarget"},
    {"xchannelselector", "xChannelSelector"}, {"ychannelselector", "yChannelSelector"},
    {"zoomandpan", "zoomAndPan"},
};

// SVG element names with capitals.
static char const *const gal_svgtags_[][2] = {
    {"altglyph", "altGlyph"}, {"altglyphdef", "altGlyphDef"}, {"altglyphitem", "altGlyphItem"},
    {"animatecolor", "animateColor"}, {"animatemotion", "animateMotion"},
    {"animatetransform", "animateTransform"}, {"clippath", "clipPath"}, {"feblend", "feBlend"},
    {"fecolormatrix", "feColorMatrix"}, {"fecomponenttransfer", "feComponentTransfer"},
    {"fecomposite", "feComposite"}, {"feconvolvematrix", "feConvolveMatrix"},
    {"fediffuselighting", "feDiffuseLighting"}, {"fedisplacementmap", "feDisplacementMap"},
    {"fedistantlight", "feDistantLight"}, {"fedropshadow", "feDropShadow"}, {"feflood", "feFlood"},
    {"fefunca", "feFuncA"}, {"fefuncb", "feFuncB"}, {"fefuncg", "feFuncG"}, {"fefuncr", "feFuncR"},
    {"fegaussianblur", "feGaussianBlur"}, {"feimage", "feImage"}, {"femerge", "feMerge"},
    {"femergenode", "feMergeNode"}, {"femorphology", "feMorphology"}, {"feoffset", "feOffset"},
    {"fepointlight", "fePointLight"}, {"fespecularlighting", "feSpecularLighting"},
    {"fespotlight", "feSpotLight"}, {"fetile", "feTile"}, {"feturbulence", "feTurbulence"},
    {"foreignobject", "foreignObject"}, {"glyphref", "glyphRef"},
    {"lineargradient", "linearGradient"}, {"radialgradient", "radialGradient"},
    {"textpath", "textPath"},
};

static gal_str gal_hmap_(char const *const (*tab)[2], i32 n, gal_str s)
{
    for (i32 k = 0; k < n; k++) {
        char const *a = tab[k][0];
        iz j = 0;
        while (j < s.len && a[j] && a[j] == s.data[j]) j++;
        if (j == s.len && !a[j]) {
            gal_str r = {tab[k][1], s.len};
            return r;
        }
    }
    return s;
}

// Attribute adjustments: 0 none, 1 MathML, 2 SVG (both also adjust the
// foreign attributes).
enum { GAL_ADJ_NONE, GAL_ADJ_MATHML, GAL_ADJ_SVG };

// Create an element for the current tag token.
static i32 gal_hcreate_(gal_hp *p, i32 ns, gal_atom name, i32 adj)
{
    gal_t *t = p->t;
    gal_doc *d = p->d;
    gal_tok *tk = &p->tk;
    i32 n = gal_nodenew_(t, d, GAL_ELEMENT);
    gal_hmkgrow_(p);
    NODE(n).ns = (u8)ns;
    NODE(n).name = name;
    p->hassc |= name == GAL_A_selectedcontent;
    i32 first = d->nattrs, count = 0;
    for (i32 k = 0; k < tk->nattrs; k++) {
        gal_tattr *ta = &tk->attrs[k];
        if (ta->drop) continue;
        gal_str an = {tk->tb.data + ta->name, ta->namelen};
        gal_str av = {tk->tb.data + ta->value, ta->valuelen};
        u8 ans = GAL_NS_NONE;
        if (adj == GAL_ADJ_MATHML && gal_streq_(an, S("definitionurl"))) an = S("definitionURL");
        if (adj == GAL_ADJ_SVG) an = gal_hmap_(gal_svgattrs_, (i32)countof(gal_svgattrs_), an);
        if (adj != GAL_ADJ_NONE) {
            if (an.len > 6 && gal_streq_((gal_str){an.data, 6}, S("xlink:"))) {
                gal_str l = {an.data + 6, an.len - 6};
                if (gal_streq_(l, S("actuate")) || gal_streq_(l, S("arcrole")) || gal_streq_(l, S("href")) ||
                    gal_streq_(l, S("role")) || gal_streq_(l, S("show")) || gal_streq_(l, S("title")) ||
                    gal_streq_(l, S("type"))) { ans = GAL_NS_XLINK; an = l; }
            } else if (gal_streq_(an, S("xml:lang")) || gal_streq_(an, S("xml:space"))) {
                ans = GAL_NS_XML; an.data += 4; an.len -= 4;
            } else if (gal_streq_(an, S("xmlns"))) {
                ans = GAL_NS_XMLNS;
            } else if (gal_streq_(an, S("xmlns:xlink"))) {
                ans = GAL_NS_XMLNS; an = S("xlink");
            }
        }
        gal_attr *a = PUSH(t, d->attrs, d->nattrs, d->x->attrcap);
        a->name = gal_intern_(t, d, an);
        a->ns = ans;
        a->value = gal_strdup_(t, av);
        count++;
    }
    NODE(n).attr = count ? first : 0;
    NODE(n).nattr = count;
    return n;
}

// A new element like n (same name, namespace and attributes): the
// attributes are shared, as they never change after creation.
static i32 gal_hclone_(gal_hp *p, i32 n)
{
    i32 c = gal_nodenew_(p->t, p->d, GAL_ELEMENT);
    gal_hmkgrow_(p);
    NODE(c).ns = NODE(n).ns;
    NODE(c).name = NODE(n).name;
    NODE(c).attr = NODE(n).attr;
    NODE(c).nattr = NODE(n).nattr;
    return c;
}

// Insert an element for the token at the appropriate place and push it.
static i32 gal_hinsert_(gal_hp *p, i32 ns, gal_atom name, i32 adj)
{
    i32 par, ref;
    gal_hplace_(p, 0, &par, &ref);
    i32 n = gal_hcreate_(p, ns, name, adj);
    gal_hput_(p, n, par, ref);
    gal_hpush_(p, n);
    return n;
}
static i32 gal_hinserthtml_(gal_hp *p) { return gal_hinsert_(p, GAL_NS_HTML, p->tag, GAL_ADJ_NONE); }

// Insert an HTML element with no attributes, as for an implied tag.
static i32 gal_hinsertbare_(gal_hp *p, gal_atom name)
{
    i32 par, ref;
    gal_hplace_(p, 0, &par, &ref);
    i32 n = gal_nodenew_(p->t, p->d, GAL_ELEMENT);
    gal_hmkgrow_(p);
    NODE(n).ns = GAL_NS_HTML;
    NODE(n).name = name;
    gal_hput_(p, n, par, ref);
    gal_hpush_(p, n);
    return n;
}

static void gal_htextat_(gal_hp *p, gal_str s, i32 par, i32 ref)
{
    if (!s.len || !par) return;   // the document takes no text
    i32 prev = ref ? NODE(ref).prev : NODE(par).last;
    if (prev && NODE(prev).type == GAL_TEXT) {
        gal_textappend_(p->t, p->d, prev, s.data, s.len);
        return;
    }
    i32 n = gal_nodenew_(p->t, p->d, GAL_TEXT);
    gal_hmkgrow_(p);
    gal_textappend_(p->t, p->d, n, s.data, s.len);
    gal_insert_(p->d, par, n, ref);
}

static void gal_htext_(gal_hp *p, gal_str s)
{
    i32 par, ref;
    gal_hplace_(p, 0, &par, &ref);
    gal_htextat_(p, s, par, ref);
}

// Insert a comment (or processing instruction) for the token. where: -1
// the appropriate place, else that parent (0 the document).
static void gal_hcomment_(gal_hp *p, i32 where)
{
    i32 par = where, ref = 0;
    if (where < 0) gal_hplace_(p, 0, &par, &ref);
    gal_tok *tk = &p->tk;
    i32 n = gal_nodenew_(p->t, p->d, p->ty == GAL_TK_PI ? GAL_PI : GAL_COMMENT);
    gal_hmkgrow_(p);
    gal_str data = {tk->tb.data, tk->tb.len};
    NODE(n).text = gal_strdup_(p->t, data);
    if (p->ty == GAL_TK_PI) NODE(n).name = gal_intern_(p->t, p->d, (gal_str){tk->name.data, tk->name.len});
    gal_insert_(p->d, par, n, ref);
}

// Active formatting elements.
static i32 gal_hafeindex_(gal_hp *p, i32 n)
{
    for (i32 k = p->nafe - 1; k >= 0; k--) if (p->afe[k] == n) return k;
    return -1;
}

static void gal_hafeinsert_(gal_hp *p, i32 at, i32 n)
{
    gal_move_(p->afe + at + 1, p->afe + at, (iz)(p->nafe - at) * (iz)sizeof(i32));
    p->afe[at] = n;
    p->nafe++;
    if (n) p->mk[n] |= GAL_INAFE;
}

static void gal_haferemoveat_(gal_hp *p, i32 k)
{
    i32 n = p->afe[k];
    if (n) p->mk[n] &= (u8)~GAL_INAFE;
    gal_move_(p->afe + k, p->afe + k + 1, (iz)(p->nafe - k - 1) * (iz)sizeof(i32));
    p->nafe--;
}

static void gal_hmarker_(gal_hp *p)
{
    if (p->nafe < GAL_HAFEMAX) p->afe[p->nafe++] = 0;
}

static b32 gal_hsameattrs_(gal_hp *p, i32 a, i32 b)
{
    gal_node *x = &NODE(a), *y = &NODE(b);
    if (x->nattr != y->nattr) return 0;
    if (x->attr == y->attr) return 1;
    gal_attr *A = p->d->attrs + x->attr, *B = p->d->attrs + y->attr;
    for (i32 i = 0; i < x->nattr; i++) {
        b32 found = 0;
        for (i32 j = 0; j < y->nattr && !found; j++) {
            found = A[i].name == B[j].name && A[i].ns == B[j].ns && gal_streq_(A[i].value, B[j].value);
        }
        if (!found) return 0;
    }
    return 1;
}

static void gal_hafepush_(gal_hp *p, i32 n)
{
    i32 count = 0, earliest = -1;
    for (i32 k = p->nafe - 1; k >= 0 && p->afe[k]; k--) {
        i32 e = p->afe[k];
        if (NODE(e).name == NODE(n).name && NODE(e).ns == NODE(n).ns && gal_hsameattrs_(p, e, n)) {
            count++;
            earliest = k;
        }
    }
    if (count >= 3) gal_haferemoveat_(p, earliest);
    if (p->nafe >= GAL_HAFEMAX) return;
    p->afe[p->nafe++] = n;
    p->mk[n] |= GAL_INAFE;
}

static void gal_hclearafe_(gal_hp *p)
{
    while (p->nafe) {
        i32 e = p->afe[p->nafe-1];
        gal_haferemoveat_(p, p->nafe - 1);
        if (!e) break;
    }
}

static void gal_hreconstruct_(gal_hp *p)
{
    if (!p->nafe) return;
    i32 e = p->afe[p->nafe-1];
    if (!e || (p->mk[e] & GAL_ONSTACK)) return;
    i32 k = p->nafe - 1;
    while (k > 0) {
        i32 x = p->afe[k-1];
        if (!x || (p->mk[x] & GAL_ONSTACK)) break;
        k--;
    }
    for (; k < p->nafe; k++) {
        if (p->nst >= GAL_HFULL) return;   // the depth limit
        i32 old = p->afe[k];
        i32 par, ref;
        gal_hplace_(p, 0, &par, &ref);
        i32 n = gal_hclone_(p, old);
        gal_hput_(p, n, par, ref);
        gal_hpush_(p, n);
        p->mk[old] &= (u8)~GAL_INAFE;
        p->afe[k] = n;
        p->mk[n] |= GAL_INAFE;
    }
}

// The adoption agency algorithm. Returns 1 when the token is to be
// handled as "any other end tag".
static b32 gal_haaa_(gal_hp *p, gal_atom subject)
{
    i32 cur = gal_hcur_(p);
    if (gal_his_(p, cur, subject) && !(p->mk[cur] & GAL_INAFE)) {
        gal_hpop_(p);
        return 0;
    }
    for (i32 outer = 0; outer < 8; outer++) {
        i32 fi = -1;
        for (i32 k = p->nafe - 1; k >= 0 && p->afe[k]; k--) {
            if (gal_his_(p, p->afe[k], subject)) { fi = k; break; }
        }
        if (fi < 0) return 1;
        i32 fe = p->afe[fi];
        if (!(p->mk[fe] & GAL_ONSTACK)) {
            gal_herr_(p, "adoption-agency-1.2");
            gal_haferemoveat_(p, fi);
            return 0;
        }
        if (!gal_hnodeinscope_(p, fe)) { gal_herr_(p, "adoption-agency-4.4"); return 0; }
        if (fe != gal_hcur_(p)) gal_herr_(p, "adoption-agency-1.3");
        i32 fsi = gal_hstackindex_(p, fe), fbi = -1;
        for (i32 k = fsi + 1; k < p->nst; k++) {
            if (gal_hspecial_(p, p->st[k])) { fbi = k; break; }
        }
        if (fbi < 0) {
            gal_hpopto_(p, fe);
            i32 k = gal_hafeindex_(p, fe);
            if (k >= 0) gal_haferemoveat_(p, k);
            return 0;
        }
        i32 fb = p->st[fbi];
        i32 ca = p->st[fsi - 1];
        i32 bookmark = fi;
        i32 node, last = fb, ni = fbi;
        for (i32 inner = 1;; inner++) {
            ni--;
            node = p->st[ni];
            if (node == fe) break;
            i32 ai = gal_hafeindex_(p, node);
            if (inner > 3 && ai >= 0) {
                gal_haferemoveat_(p, ai);
                if (ai < bookmark) bookmark--;
                ai = -1;
            }
            if (ai < 0) {
                gal_hstackremove_(p, node);   // st[ni] is now the node below
                continue;
            }
            i32 nw = gal_hclone_(p, node);
            p->mk[node] &= (u8)~(GAL_INAFE | GAL_ONSTACK);
            p->afe[ai] = nw;
            p->st[ni] = nw;
            p->mk[nw] |= GAL_INAFE | GAL_ONSTACK;
            node = nw;
            if (last == fb) bookmark = ai + 1;
            if (!gal_hancestor_(p, last, node)) gal_insert_(p->d, node, last, 0);
            last = node;
        }
        i32 par, ref;
        gal_hplace_(p, ca, &par, &ref);
        if (!gal_hancestor_(p, last, par)) gal_hput_(p, last, par, ref);
        i32 nw = gal_hclone_(p, fe);
        while (NODE(fb).first) gal_insert_(p->d, nw, NODE(fb).first, 0);
        gal_insert_(p->d, fb, nw, 0);
        fi = gal_hafeindex_(p, fe);
        gal_haferemoveat_(p, fi);
        if (fi < bookmark) bookmark--;
        if (bookmark > p->nafe) bookmark = p->nafe;
        gal_hafeinsert_(p, bookmark, nw);
        gal_hstackremove_(p, fe);
        fbi = gal_hstackindex_(p, fb);
        gal_move_(p->st + fbi + 2, p->st + fbi + 1, (iz)(p->nst - fbi - 1) * (iz)sizeof(i32));
        p->st[fbi + 1] = nw;
        p->nst++;
        p->mk[nw] |= GAL_ONSTACK;
    }
    return 0;
}

static void gal_hclosep_(gal_hp *p)
{
    gal_hgenimplied_(p, GAL_A_p);
    if (!gal_his_(p, gal_hcur_(p), GAL_A_p)) gal_herr_(p, "unexpected-p");
    gal_hpopname_(p, GAL_A_p);
}

static void gal_hclosepbutton_(gal_hp *p)
{
    if (gal_hinscope_(p, GAL_A_p, GAL_SC_BUTTON)) gal_hclosep_(p);
}

static void gal_hresetmode_(gal_hp *p)
{
    for (i32 k = p->nst - 1; k >= 0; k--) {
        i32 n = p->st[k];
        b32 last = k == 0;
        if (last && p->ctx) n = p->ctx;
        if (NODE(n).ns == GAL_NS_HTML) {
            switch (NODE(n).name) {
            case GAL_A_td: case GAL_A_th:
                if (!last) { p->mode = GAL_IM_INCELL; return; }
                break;
            case GAL_A_tr: p->mode = GAL_IM_INROW; return;
            case GAL_A_tbody: case GAL_A_thead: case GAL_A_tfoot: p->mode = GAL_IM_INTBODY; return;
            case GAL_A_caption: p->mode = GAL_IM_INCAPTION; return;
            case GAL_A_colgroup: p->mode = GAL_IM_INCOLGROUP; return;
            case GAL_A_table: p->mode = GAL_IM_INTABLE; return;
            case GAL_A_template: p->mode = p->ntm ? p->tm[p->ntm-1] : GAL_IM_INBODY; return;
            case GAL_A_head:
                if (!last) { p->mode = GAL_IM_INHEAD; return; }
                break;
            case GAL_A_body: p->mode = GAL_IM_INBODY; return;
            case GAL_A_frameset: p->mode = GAL_IM_INFRAMESET; return;
            case GAL_A_html:
                p->mode = p->head ? GAL_IM_AFTERHEAD : GAL_IM_BEFOREHEAD;
                return;
            }
        }
        if (last) { p->mode = GAL_IM_INBODY; return; }
    }
    p->mode = GAL_IM_INBODY;
}

static void gal_hrawtext_(gal_hp *p, i32 state)
{
    gal_hinserthtml_(p);
    p->tk.state = state;
    p->orig = p->mode;
    p->mode = GAL_IM_TEXT;
}

// Attribute value on the current tag token.
static gal_str gal_htokattr_(gal_hp *p, char const *name)
{
    gal_tok *tk = &p->tk;
    gal_str nm = {name, 0};
    while (name[nm.len]) nm.len++;
    for (i32 k = 0; k < tk->nattrs; k++) {
        gal_tattr *a = &tk->attrs[k];
        if (a->drop) continue;
        gal_str an = {tk->tb.data + a->name, a->namelen};
        if (gal_streq_(an, nm)) {
            gal_str v = {tk->tb.data + a->value, a->valuelen};
            return v;
        }
    }
    gal_str none = {0, 0};
    return none;
}

// Add the token's attributes that an element lacks (html, body).
static void gal_hmergeattrs_(gal_hp *p, i32 n)
{
    gal_t *t = p->t;
    gal_doc *d = p->d;
    gal_tok *tk = &p->tk;
    i32 first = -1;
    for (i32 k = 0; k < tk->nattrs; k++) {
        gal_tattr *ta = &tk->attrs[k];
        if (ta->drop) continue;
        gal_str an = {tk->tb.data + ta->name, ta->namelen};
        gal_atom a = gal_intern_(t, d, an);
        b32 has = 0;
        for (i32 j = 0; j < NODE(n).nattr && !has; j++) {
            gal_attr *x = &d->attrs[NODE(n).attr + j];
            has = x->name == a && x->ns == GAL_NS_NONE;
        }
        if (has || NODE(n).nattr >= GAL_MAX_ATTRS) continue;
        if (first < 0) {   // move the element's attributes to the end
            first = d->nattrs;
            for (i32 j = 0; j < NODE(n).nattr; j++) {
                gal_attr c = d->attrs[NODE(n).attr + j];
                *PUSH(t, d->attrs, d->nattrs, d->x->attrcap) = c;
            }
            NODE(n).attr = first;
        }
        gal_attr *na = PUSH(t, d->attrs, d->nattrs, d->x->attrcap);
        na->name = a;
        na->ns = GAL_NS_NONE;
        na->value = gal_strdup_(t, (gal_str){tk->tb.data + ta->value, ta->valuelen});
        NODE(n).nattr++;
    }
}

static b32 gal_hmathtextip_(gal_hp *p, i32 n)
{
    if (NODE(n).ns != GAL_NS_MATHML) return 0;
    gal_atom a = NODE(n).name;
    return a == GAL_A_mi || a == GAL_A_mo || a == GAL_A_mn || a == GAL_A_ms || a == GAL_A_mtext;
}

static b32 gal_hhtmlip_(gal_hp *p, i32 n)
{
    gal_node *nd = &NODE(n);
    if (nd->ns == GAL_NS_SVG) return nd->name == GAL_A_foreignObject || nd->name == GAL_A_desc || nd->name == GAL_A_title;
    if (nd->ns == GAL_NS_MATHML && nd->name == GAL_A_annotation_xml) {
        for (i32 j = 0; j < nd->nattr; j++) {
            gal_attr *a = &p->d->attrs[nd->attr + j];
            if (a->name == GAL_A_encoding && a->ns == GAL_NS_NONE &&
                (gal_strieq_(a->value, S("text/html")) || gal_strieq_(a->value, S("application/xhtml+xml"))))
                return 1;
        }
    }
    return 0;
}

static b32 gal_hmode_(gal_hp *p, i32 mode);

#define START(a) (p->ty == GAL_TK_START && p->tag == GAL_A_##a)
#define END(a)   (p->ty == GAL_TK_END && p->tag == GAL_A_##a)
#define ISWS     (p->ty == GAL_TK_CHARS && p->cc == GAL_CC_WS)

static b32 gal_hstartin_(gal_hp *p, gal_atom const *set, i32 n)
{
    for (i32 k = 0; k < n; k++) if (p->tag == set[k]) return 1;
    return 0;
}
#define TAGIN(...) gal_hstartin_(p, (gal_atom const[]){__VA_ARGS__}, \
    (i32)(sizeof((gal_atom const[]){__VA_ARGS__}) / sizeof(gal_atom)))

// DOCTYPE quirks: public identifier prefixes that mean quirks mode.
static char const *const gal_quirkpub_[] = {
    "+//silmaril//dtd html pro v0r11 19970101//", "-//as//dtd html 3.0 aswedit + extensions//",
    "-//advasoft ltd//dtd html 3.0 aswedit + extensions//", "-//ietf//dtd html 2.0 level 1//",
    "-//ietf//dtd html 2.0 level 2//", "-//ietf//dtd html 2.0 strict level 1//",
    "-//ietf//dtd html 2.0 strict level 2//", "-//ietf//dtd html 2.0 strict//",
    "-//ietf//dtd html 2.0//", "-//ietf//dtd html 2.1e//", "-//ietf//dtd html 3.0//",
    "-//ietf//dtd html 3.2 final//", "-//ietf//dtd html 3.2//", "-//ietf//dtd html 3//",
    "-//ietf//dtd html level 0//", "-//ietf//dtd html level 1//", "-//ietf//dtd html level 2//",
    "-//ietf//dtd html level 3//", "-//ietf//dtd html strict level 0//",
    "-//ietf//dtd html strict level 1//", "-//ietf//dtd html strict level 2//",
    "-//ietf//dtd html strict level 3//", "-//ietf//dtd html strict//", "-//ietf//dtd html//",
    "-//metrius//dtd metrius presentational//",
    "-//microsoft//dtd internet explorer 2.0 html strict//",
    "-//microsoft//dtd internet explorer 2.0 html//",
    "-//microsoft//dtd internet explorer 2.0 tables//",
    "-//microsoft//dtd internet explorer 3.0 html strict//",
    "-//microsoft//dtd internet explorer 3.0 html//",
    "-//microsoft//dtd internet explorer 3.0 tables//",
    "-//netscape comm. corp.//dtd html//", "-//netscape comm. corp.//dtd strict html//",
    "-//o'reilly and associates//dtd html 2.0//", "-//o'reilly and associates//dtd html extended 1.0//",
    "-//o'reilly and associates//dtd html extended relaxed 1.0//",
    "-//sq//dtd html 2.0 hotmetal + extensions//",
    "-//softquad software//dtd hotmetal pro 6.0::19990601::extensions to html 4.0//",
    "-//softquad//dtd hotmetal pro 4.0::19971010::extensions to html 4.0//",
    "-//spyglass//dtd html 2.0 extended//", "-//sun microsystems corp.//dtd hotjava html//",
    "-//sun microsystems corp.//dtd hotjava strict html//", "-//w3c//dtd html 3 1995-03-24//",
    "-//w3c//dtd html 3.2 draft//", "-//w3c//dtd html 3.2 final//", "-//w3c//dtd html 3.2//",
    "-//w3c//dtd html 3.2s draft//", "-//w3c//dtd html 4.0 frameset//",
    "-//w3c//dtd html 4.0 transitional//", "-//w3c//dtd html experimental 19960712//",
    "-//w3c//dtd html experimental 970421//", "-//w3c//dtd w3 html//", "-//w3o//dtd w3 html 3.0//",
    "-//webtechs//dtd mozilla html 2.0//", "-//webtechs//dtd mozilla html//",
};

static b32 gal_hprefix_(gal_str s, char const *pre)
{
    iz k = 0;
    for (; pre[k]; k++) if (k >= s.len || gal_lower_((u8)s.data[k]) != (u8)pre[k]) return 0;
    return 1;
}

static b32 gal_hieq_(gal_str s, char const *z)
{
    gal_str w = {z, 0};
    while (z[w.len]) w.len++;
    return gal_strieq_(s, w);
}

static void gal_hdoctype_(gal_hp *p)
{
    gal_tok *tk = &p->tk;
    gal_str name = {tk->name.data, tk->name.len};
    gal_str pub = {tk->tb.data + tk->pub, tk->publen};
    gal_str sys = {tk->tb.data + tk->sys, tk->syslen};
    if (!gal_streq_(name, S("html")) || tk->haspub || (tk->hassys && !gal_streq_(sys, S("about:legacy-compat"))))
        gal_herr_(p, "bad-doctype");
    // the node: name atom, text "\1pub\0\1sys" (see gal_doctype_public)
    i32 n = gal_nodenew_(p->t, p->d, GAL_DOCTYPE);
    gal_hmkgrow_(p);
    NODE(n).name = name.len ? gal_intern_(p->t, p->d, name) : 0;
    gal_buf b = {0, 0, 0};
    gal_bputc_(p->t, &b, (char)(tk->haspub ? 1 : 0));
    gal_bputs_(p->t, &b, pub);
    gal_bputc_(p->t, &b, 0);
    gal_bputc_(p->t, &b, (char)(tk->hassys ? 1 : 0));
    gal_bputs_(p->t, &b, sys);
    NODE(n).text.data = b.data;
    NODE(n).text.len = b.len;
    gal_insert_(p->d, 0, n, 0);
    if (p->srcdoc) return;
    b32 q = tk->quirks || !gal_streq_(name, S("html"));
    if (tk->haspub) {
        q |= gal_hieq_(pub, "-//W3O//DTD W3 HTML Strict 3.0//EN//") ||
             gal_hieq_(pub, "-/W3C/DTD HTML 4.0 Transitional/EN") || gal_hieq_(pub, "HTML");
        for (i32 k = 0; k < (i32)countof(gal_quirkpub_) && !q; k++) q = gal_hprefix_(pub, gal_quirkpub_[k]);
        if (!tk->hassys) {
            q |= gal_hprefix_(pub, "-//w3c//dtd html 4.01 frameset//") ||
                 gal_hprefix_(pub, "-//w3c//dtd html 4.01 transitional//");
        }
    }
    if (tk->hassys) q |= gal_hieq_(sys, "http://www.ibm.com/data/dtd/v11/ibmxhtml1-transitional.dtd");
    if (q) { p->d->mode = GAL_QUIRKS; return; }
    if (tk->haspub) {
        if (gal_hprefix_(pub, "-//w3c//dtd xhtml 1.0 frameset//") ||
            gal_hprefix_(pub, "-//w3c//dtd xhtml 1.0 transitional//") ||
            (tk->hassys && (gal_hprefix_(pub, "-//w3c//dtd html 4.01 frameset//") ||
                            gal_hprefix_(pub, "-//w3c//dtd html 4.01 transitional//"))))
            p->d->mode = GAL_LIMITED_QUIRKS;
    }
}

static b32 gal_hinitial_(gal_hp *p)
{
    if (ISWS) return 0;
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, 0); return 0; }
    if (p->ty == GAL_TK_DOCTYPE) { gal_hdoctype_(p); p->mode = GAL_IM_BEFOREHTML; return 0; }
    if (!p->srcdoc) { gal_herr_(p, "expected-doctype"); p->d->mode = GAL_QUIRKS; }
    p->mode = GAL_IM_BEFOREHTML;
    return 1;
}

static b32 gal_hbeforehtml_(gal_hp *p)
{
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, 0); return 0; }
    if (ISWS) return 0;
    if (START(html)) {
        i32 n = gal_hcreate_(p, GAL_NS_HTML, GAL_A_html, GAL_ADJ_NONE);
        gal_hput_(p, n, 0, 0);
        gal_hpush_(p, n);
        p->mode = GAL_IM_BEFOREHEAD;
        return 0;
    }
    if (p->ty == GAL_TK_END && !TAGIN(GAL_A_head, GAL_A_body, GAL_A_html, GAL_A_br)) {
        gal_herr_(p, "unexpected-end-tag");
        return 0;
    }
    i32 n = gal_nodenew_(p->t, p->d, GAL_ELEMENT);
    gal_hmkgrow_(p);
    NODE(n).ns = GAL_NS_HTML;
    NODE(n).name = GAL_A_html;
    gal_hput_(p, n, 0, 0);
    gal_hpush_(p, n);
    p->mode = GAL_IM_BEFOREHEAD;
    return 1;
}

static b32 gal_hbeforehead_(gal_hp *p)
{
    if (ISWS) return 0;
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, -1); return 0; }
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (START(html)) return gal_hmode_(p, GAL_IM_INBODY);
    if (START(head)) {
        p->head = gal_hinserthtml_(p);
        p->mode = GAL_IM_INHEAD;
        return 0;
    }
    if (p->ty == GAL_TK_END && !TAGIN(GAL_A_head, GAL_A_body, GAL_A_html, GAL_A_br)) {
        gal_herr_(p, "unexpected-end-tag");
        return 0;
    }
    p->head = gal_hinsertbare_(p, GAL_A_head);
    p->mode = GAL_IM_INHEAD;
    return 1;
}

static b32 gal_hinhead_(gal_hp *p)
{
    if (ISWS) { gal_htext_(p, p->cs); return 0; }
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, -1); return 0; }
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (p->ty == GAL_TK_START) {
        switch (p->tag) {
        case GAL_A_html: return gal_hmode_(p, GAL_IM_INBODY);
        case GAL_A_base: case GAL_A_basefont: case GAL_A_bgsound: case GAL_A_link: case GAL_A_meta:
            gal_hinserthtml_(p);
            gal_hpop_(p);
            p->tk.selfclosing = 0;
            return 0;
        case GAL_A_title: gal_hrawtext_(p, GAL_TS_RCDATA); return 0;
        case GAL_A_noscript:
            if (p->scripting) { gal_hrawtext_(p, GAL_TS_RAWTEXT); return 0; }
            gal_hinserthtml_(p);
            p->mode = GAL_IM_INHEADNOSCRIPT;
            return 0;
        case GAL_A_noframes: case GAL_A_style: gal_hrawtext_(p, GAL_TS_RAWTEXT); return 0;
        case GAL_A_script: gal_hrawtext_(p, GAL_TS_SCRIPT); return 0;
        case GAL_A_template: {
            if (p->nst >= GAL_HFULL) { gal_hinserthtml_(p); gal_hpop_(p); return 0; }
            gal_hmarker_(p);
            p->fsok = 0;
            p->mode = GAL_IM_INTEMPLATE;
            p->tm[p->ntm++] = GAL_IM_INTEMPLATE;
            i32 n = gal_hinserthtml_(p);
            NODE(n).flags |= GAL_N_TEMPLATE;
            return 0;
        }
        case GAL_A_head: gal_herr_(p, "unexpected-start-tag"); return 0;
        }
    } else if (p->ty == GAL_TK_END) {
        switch (p->tag) {
        case GAL_A_head:
            gal_hpop_(p);
            p->mode = GAL_IM_AFTERHEAD;
            return 0;
        case GAL_A_body: case GAL_A_html: case GAL_A_br: break;
        case GAL_A_template:
            if (!gal_hhastemplate_(p)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
            gal_hgenthorough_(p);
            if (!gal_his_(p, gal_hcur_(p), GAL_A_template)) gal_herr_(p, "unexpected-end-tag");
            gal_hpopname_(p, GAL_A_template);
            gal_hclearafe_(p);
            if (p->ntm) p->ntm--;
            gal_hresetmode_(p);
            return 0;
        default:
            gal_herr_(p, "unexpected-end-tag");
            return 0;
        }
    }
    gal_hpop_(p);
    p->mode = GAL_IM_AFTERHEAD;
    return 1;
}

static b32 gal_hinheadnoscript_(gal_hp *p)
{
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (START(html)) return gal_hmode_(p, GAL_IM_INBODY);
    if (END(noscript)) { gal_hpop_(p); p->mode = GAL_IM_INHEAD; return 0; }
    if (ISWS || p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI ||
        (p->ty == GAL_TK_START && TAGIN(GAL_A_basefont, GAL_A_bgsound, GAL_A_link, GAL_A_meta,
                                        GAL_A_noframes, GAL_A_style)))
        return gal_hmode_(p, GAL_IM_INHEAD);
    if ((p->ty == GAL_TK_START && TAGIN(GAL_A_head, GAL_A_noscript)) ||
        (p->ty == GAL_TK_END && !END(br))) {
        gal_herr_(p, "unexpected-tag");
        return 0;
    }
    gal_herr_(p, "unexpected-token-in-noscript");
    gal_hpop_(p);
    p->mode = GAL_IM_INHEAD;
    return 1;
}

static b32 gal_hafterhead_(gal_hp *p)
{
    if (ISWS) { gal_htext_(p, p->cs); return 0; }
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, -1); return 0; }
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (p->ty == GAL_TK_START) {
        switch (p->tag) {
        case GAL_A_html: return gal_hmode_(p, GAL_IM_INBODY);
        case GAL_A_body:
            gal_hinserthtml_(p);
            p->fsok = 0;
            p->mode = GAL_IM_INBODY;
            return 0;
        case GAL_A_frameset:
            gal_hinserthtml_(p);
            p->mode = GAL_IM_INFRAMESET;
            return 0;
        case GAL_A_base: case GAL_A_basefont: case GAL_A_bgsound: case GAL_A_link: case GAL_A_meta:
        case GAL_A_noframes: case GAL_A_script: case GAL_A_style: case GAL_A_template: case GAL_A_title: {
            gal_herr_(p, "unexpected-start-tag");
            i32 h = p->head;
            gal_hpush_(p, h);
            b32 r = gal_hmode_(p, GAL_IM_INHEAD);
            gal_hstackremove_(p, h);
            return r;
        }
        case GAL_A_head: gal_herr_(p, "unexpected-start-tag"); return 0;
        }
    } else if (p->ty == GAL_TK_END) {
        if (END(template)) return gal_hmode_(p, GAL_IM_INHEAD);
        if (!TAGIN(GAL_A_body, GAL_A_html, GAL_A_br)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
    }
    gal_hinsertbare_(p, GAL_A_body);
    p->fsok = 1;
    p->mode = GAL_IM_INBODY;
    return 1;
}

// Is every open element one that may be left open at the end of body?
static void gal_hcheckopen_(gal_hp *p)
{
    for (i32 k = 0; k < p->nst; k++) {
        i32 n = p->st[k];
        if (NODE(n).ns == GAL_NS_HTML) {
            switch (NODE(n).name) {
            case GAL_A_dd: case GAL_A_dt: case GAL_A_li: case GAL_A_optgroup: case GAL_A_option:
            case GAL_A_p: case GAL_A_rb: case GAL_A_rp: case GAL_A_rt: case GAL_A_rtc:
            case GAL_A_tbody: case GAL_A_td: case GAL_A_tfoot: case GAL_A_th: case GAL_A_thead:
            case GAL_A_tr: case GAL_A_body: case GAL_A_html:
                continue;
            }
        }
        gal_herr_(p, "unclosed-elements");
        return;
    }
}

static b32 gal_hselectfragment_(gal_hp *p)
{
    return p->ctx && gal_his_(p, p->ctx, GAL_A_select);
}

static void gal_hanyotherend_(gal_hp *p)
{
    for (i32 k = p->nst - 1; k >= 0; k--) {
        i32 n = p->st[k];
        if (gal_his_(p, n, p->tag)) {
            gal_hgenimplied_(p, p->tag);
            if (n != gal_hcur_(p)) gal_herr_(p, "end-tag-too-early");
            gal_hpopto_(p, n);
            return;
        }
        if (gal_hspecial_(p, n)) { gal_herr_(p, "unexpected-end-tag"); return; }
    }
}

static b32 gal_hinbody_(gal_hp *p)
{
    switch (p->ty) {
    case GAL_TK_CHARS:
        if (p->cc == GAL_CC_NUL) { gal_herr_(p, "unexpected-null-character"); return 0; }
        gal_hreconstruct_(p);
        gal_htext_(p, p->cs);
        if (p->cc == GAL_CC_OTHER) p->fsok = 0;
        return 0;
    case GAL_TK_COMMENT: case GAL_TK_PI: gal_hcomment_(p, -1); return 0;
    case GAL_TK_DOCTYPE: gal_herr_(p, "unexpected-doctype"); return 0;
    case GAL_TK_EOF:
        if (p->ntm) return gal_hmode_(p, GAL_IM_INTEMPLATE);
        gal_hcheckopen_(p);
        return 0;
    case GAL_TK_START: break;
    case GAL_TK_END: goto endtag;
    }
    switch (p->tag) {
    case GAL_A_html:
        gal_herr_(p, "unexpected-start-tag");
        if (!gal_hhastemplate_(p) && p->nst) gal_hmergeattrs_(p, p->st[0]);
        return 0;
    case GAL_A_base: case GAL_A_basefont: case GAL_A_bgsound: case GAL_A_link: case GAL_A_meta:
    case GAL_A_noframes: case GAL_A_script: case GAL_A_style: case GAL_A_template: case GAL_A_title:
        return gal_hmode_(p, GAL_IM_INHEAD);
    case GAL_A_body:
        gal_herr_(p, "unexpected-start-tag");
        if (p->nst < 2 || !gal_his_(p, p->st[1], GAL_A_body) || gal_hhastemplate_(p)) return 0;
        p->fsok = 0;
        gal_hmergeattrs_(p, p->st[1]);
        return 0;
    case GAL_A_frameset:
        gal_herr_(p, "unexpected-start-tag");
        if (p->nst < 2 || !gal_his_(p, p->st[1], GAL_A_body)) return 0;
        if (!p->fsok) return 0;
        gal_unlink_(p->d, p->st[1]);
        while (p->nst > 1) gal_hpop_(p);
        gal_hinserthtml_(p);
        p->mode = GAL_IM_INFRAMESET;
        return 0;
    case GAL_A_address: case GAL_A_article: case GAL_A_aside: case GAL_A_blockquote:
    case GAL_A_center: case GAL_A_details: case GAL_A_dialog: case GAL_A_dir: case GAL_A_div:
    case GAL_A_dl: case GAL_A_fieldset: case GAL_A_figcaption: case GAL_A_figure: case GAL_A_footer:
    case GAL_A_header: case GAL_A_hgroup: case GAL_A_main: case GAL_A_menu: case GAL_A_nav:
    case GAL_A_ol: case GAL_A_p: case GAL_A_search: case GAL_A_section: case GAL_A_summary:
    case GAL_A_ul:
        gal_hclosepbutton_(p);
        gal_hinserthtml_(p);
        return 0;
    case GAL_A_h1: case GAL_A_h2: case GAL_A_h3: case GAL_A_h4: case GAL_A_h5: case GAL_A_h6: {
        gal_hclosepbutton_(p);
        i32 c = gal_hcur_(p);
        if (NODE(c).ns == GAL_NS_HTML && gal_hheading_(NODE(c).name)) {
            gal_herr_(p, "nested-heading");
            gal_hpop_(p);
        }
        gal_hinserthtml_(p);
        return 0;
    }
    case GAL_A_pre: case GAL_A_listing:
        gal_hclosepbutton_(p);
        gal_hinserthtml_(p);
        p->skiplf = 1;
        p->fsok = 0;
        return 0;
    case GAL_A_form:
        if (p->form && !gal_hhastemplate_(p)) { gal_herr_(p, "unexpected-form"); return 0; }
        gal_hclosepbutton_(p);
        {
            i32 n = gal_hinserthtml_(p);
            if (!gal_hhastemplate_(p)) p->form = n;
        }
        return 0;
    case GAL_A_li: case GAL_A_dd: case GAL_A_dt: {
        p->fsok = 0;
        for (i32 k = p->nst - 1; k >= 0; k--) {
            i32 n = p->st[k];
            gal_atom hit = 0;
            if (p->tag == GAL_A_li && gal_his_(p, n, GAL_A_li)) hit = GAL_A_li;
            if (p->tag != GAL_A_li && gal_his_(p, n, GAL_A_dd)) hit = GAL_A_dd;
            if (p->tag != GAL_A_li && gal_his_(p, n, GAL_A_dt)) hit = GAL_A_dt;
            if (hit) {
                gal_hgenimplied_(p, hit);
                if (!gal_his_(p, gal_hcur_(p), hit)) gal_herr_(p, "unexpected-li");
                gal_hpopname_(p, hit);
                break;
            }
            if (gal_hspecial_(p, n) && !gal_his_(p, n, GAL_A_address) && !gal_his_(p, n, GAL_A_div) &&
                !gal_his_(p, n, GAL_A_p)) break;
        }
        gal_hclosepbutton_(p);
        gal_hinserthtml_(p);
        return 0;
    }
    case GAL_A_plaintext:
        gal_hclosepbutton_(p);
        gal_hinserthtml_(p);
        p->tk.state = GAL_TS_PLAINTEXT;
        return 0;
    case GAL_A_button:
        if (gal_hinscope_(p, GAL_A_button, GAL_SC_DEFAULT)) {
            gal_herr_(p, "nested-button");
            gal_hgenimplied_(p, 0);
            gal_hpopname_(p, GAL_A_button);
        }
        gal_hreconstruct_(p);
        gal_hinserthtml_(p);
        p->fsok = 0;
        return 0;
    case GAL_A_a: {
        for (i32 k = p->nafe - 1; k >= 0 && p->afe[k]; k--) {
            i32 e = p->afe[k];
            if (!gal_his_(p, e, GAL_A_a)) continue;
            gal_herr_(p, "nested-a");
            if (gal_haaa_(p, GAL_A_a)) gal_hanyotherend_(p);
            i32 j = gal_hafeindex_(p, e);
            if (j >= 0) gal_haferemoveat_(p, j);
            gal_hstackremove_(p, e);
            break;
        }
        gal_hreconstruct_(p);
        gal_hafepush_(p, gal_hinserthtml_(p));
        return 0;
    }
    case GAL_A_b: case GAL_A_big: case GAL_A_code: case GAL_A_em: case GAL_A_font: case GAL_A_i:
    case GAL_A_s: case GAL_A_small: case GAL_A_strike: case GAL_A_strong: case GAL_A_tt: case GAL_A_u:
        gal_hreconstruct_(p);
        gal_hafepush_(p, gal_hinserthtml_(p));
        return 0;
    case GAL_A_nobr:
        gal_hreconstruct_(p);
        if (gal_hinscope_(p, GAL_A_nobr, GAL_SC_DEFAULT)) {
            gal_herr_(p, "nested-nobr");
            if (gal_haaa_(p, GAL_A_nobr)) gal_hanyotherend_(p);
            gal_hreconstruct_(p);
        }
        gal_hafepush_(p, gal_hinserthtml_(p));
        return 0;
    case GAL_A_applet: case GAL_A_marquee: case GAL_A_object:
        gal_hreconstruct_(p);
        gal_hinserthtml_(p);
        gal_hmarker_(p);
        p->fsok = 0;
        return 0;
    case GAL_A_table:
        if (p->d->mode != GAL_QUIRKS) gal_hclosepbutton_(p);
        gal_hinserthtml_(p);
        p->fsok = 0;
        p->mode = GAL_IM_INTABLE;
        return 0;
    case GAL_A_area: case GAL_A_br: case GAL_A_embed: case GAL_A_img: case GAL_A_keygen: case GAL_A_wbr:
    brtag:
        gal_hreconstruct_(p);
        gal_hinserthtml_(p);
        gal_hpop_(p);
        p->tk.selfclosing = 0;
        p->fsok = 0;
        return 0;
    case GAL_A_input: {
        if (gal_hselectfragment_(p)) { gal_herr_(p, "unexpected-input"); return 0; }
        if (gal_hinscope_(p, GAL_A_select, GAL_SC_DEFAULT)) {
            gal_herr_(p, "unexpected-input");
            gal_hpopname_(p, GAL_A_select);
        }
        gal_hreconstruct_(p);
        gal_hinserthtml_(p);
        gal_hpop_(p);
        p->tk.selfclosing = 0;
        gal_str ty = gal_htokattr_(p, "type");
        if (!ty.data || !gal_strieq_(ty, S("hidden"))) p->fsok = 0;
        return 0;
    }
    case GAL_A_param: case GAL_A_source: case GAL_A_track:
        gal_hinserthtml_(p);
        gal_hpop_(p);
        p->tk.selfclosing = 0;
        return 0;
    case GAL_A_hr:
        gal_hclosepbutton_(p);
        if (gal_hinscope_(p, GAL_A_select, GAL_SC_DEFAULT)) {
            gal_hgenimplied_(p, 0);
            if (gal_hinscope_(p, GAL_A_option, GAL_SC_DEFAULT) || gal_hinscope_(p, GAL_A_optgroup, GAL_SC_DEFAULT))
                gal_herr_(p, "unexpected-hr");
        }
        gal_hinserthtml_(p);
        gal_hpop_(p);
        p->tk.selfclosing = 0;
        p->fsok = 0;
        return 0;
    case GAL_A_image:
        gal_herr_(p, "image-tag");
        p->tag = GAL_A_img;
        return gal_hmode_(p, p->mode);
    case GAL_A_textarea:
        gal_hinserthtml_(p);
        p->skiplf = 1;
        p->tk.state = GAL_TS_RCDATA;
        p->orig = p->mode;
        p->fsok = 0;
        p->mode = GAL_IM_TEXT;
        return 0;
    case GAL_A_xmp:
        gal_hclosepbutton_(p);
        gal_hreconstruct_(p);
        p->fsok = 0;
        gal_hrawtext_(p, GAL_TS_RAWTEXT);
        return 0;
    case GAL_A_iframe:
        p->fsok = 0;
        gal_hrawtext_(p, GAL_TS_RAWTEXT);
        return 0;
    case GAL_A_noembed:
        gal_hrawtext_(p, GAL_TS_RAWTEXT);
        return 0;
    case GAL_A_noscript:
        if (p->scripting) { gal_hrawtext_(p, GAL_TS_RAWTEXT); return 0; }
        goto anyother;
    case GAL_A_select:
        if (gal_hselectfragment_(p)) { gal_herr_(p, "unexpected-select"); return 0; }
        if (gal_hinscope_(p, GAL_A_select, GAL_SC_DEFAULT)) {
            gal_herr_(p, "nested-select");
            gal_hpopname_(p, GAL_A_select);
            return 0;
        }
        gal_hreconstruct_(p);
        gal_hinserthtml_(p);
        p->fsok = 0;
        return 0;
    case GAL_A_option:
        if (gal_hinscope_(p, GAL_A_select, GAL_SC_DEFAULT)) {
            gal_hgenimplied_(p, GAL_A_optgroup);
            if (gal_hinscope_(p, GAL_A_option, GAL_SC_DEFAULT)) gal_herr_(p, "nested-option");
        } else if (gal_his_(p, gal_hcur_(p), GAL_A_option)) {
            gal_hpop_(p);
        }
        gal_hreconstruct_(p);
        gal_hinserthtml_(p);
        return 0;
    case GAL_A_optgroup:
        if (gal_hinscope_(p, GAL_A_select, GAL_SC_DEFAULT)) {
            gal_hgenimplied_(p, 0);
            if (gal_hinscope_(p, GAL_A_option, GAL_SC_DEFAULT) || gal_hinscope_(p, GAL_A_optgroup, GAL_SC_DEFAULT))
                gal_herr_(p, "nested-optgroup");
        } else if (gal_his_(p, gal_hcur_(p), GAL_A_option)) {
            gal_hpop_(p);
        }
        gal_hreconstruct_(p);
        gal_hinserthtml_(p);
        return 0;
    case GAL_A_rb: case GAL_A_rtc:
        if (gal_hinscope_(p, GAL_A_ruby, GAL_SC_DEFAULT)) {
            gal_hgenimplied_(p, 0);
            if (!gal_his_(p, gal_hcur_(p), GAL_A_ruby)) gal_herr_(p, "unexpected-ruby");
        }
        gal_hinserthtml_(p);
        return 0;
    case GAL_A_rp: case GAL_A_rt:
        if (gal_hinscope_(p, GAL_A_ruby, GAL_SC_DEFAULT)) {
            gal_hgenimplied_(p, GAL_A_rtc);
            i32 c = gal_hcur_(p);
            if (!gal_his_(p, c, GAL_A_rtc) && !gal_his_(p, c, GAL_A_ruby)) gal_herr_(p, "unexpected-ruby");
        }
        gal_hinserthtml_(p);
        return 0;
    case GAL_A_math:
        gal_hreconstruct_(p);
        gal_hinsert_(p, GAL_NS_MATHML, GAL_A_math, GAL_ADJ_MATHML);
        if (p->tk.selfclosing) { gal_hpop_(p); p->tk.selfclosing = 0; }
        return 0;
    case GAL_A_svg:
        gal_hreconstruct_(p);
        gal_hinsert_(p, GAL_NS_SVG, GAL_A_svg, GAL_ADJ_SVG);
        if (p->tk.selfclosing) { gal_hpop_(p); p->tk.selfclosing = 0; }
        return 0;
    case GAL_A_caption: case GAL_A_col: case GAL_A_colgroup: case GAL_A_frame: case GAL_A_head:
    case GAL_A_tbody: case GAL_A_td: case GAL_A_tfoot: case GAL_A_th: case GAL_A_thead: case GAL_A_tr:
        gal_herr_(p, "unexpected-start-tag");
        return 0;
    }
anyother:
    gal_hreconstruct_(p);
    gal_hinserthtml_(p);
    return 0;

endtag:
    switch (p->tag) {
    case GAL_A_template: return gal_hmode_(p, GAL_IM_INHEAD);
    case GAL_A_body: case GAL_A_html:
        if (!gal_hinscope_(p, GAL_A_body, GAL_SC_DEFAULT)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hcheckopen_(p);
        p->mode = GAL_IM_AFTERBODY;
        return p->tag == GAL_A_html;
    case GAL_A_address: case GAL_A_article: case GAL_A_aside: case GAL_A_blockquote: case GAL_A_button:
    case GAL_A_center: case GAL_A_details: case GAL_A_dialog: case GAL_A_dir: case GAL_A_div: case GAL_A_dl:
    case GAL_A_fieldset: case GAL_A_figcaption: case GAL_A_figure: case GAL_A_footer: case GAL_A_header:
    case GAL_A_hgroup: case GAL_A_listing: case GAL_A_main: case GAL_A_menu: case GAL_A_nav: case GAL_A_ol:
    case GAL_A_pre: case GAL_A_search: case GAL_A_section: case GAL_A_select: case GAL_A_summary: case GAL_A_ul:
        if (!gal_hinscope_(p, p->tag, GAL_SC_DEFAULT)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hgenimplied_(p, 0);
        if (!gal_his_(p, gal_hcur_(p), p->tag)) gal_herr_(p, "end-tag-too-early");
        gal_hpopname_(p, p->tag);
        return 0;
    case GAL_A_form:
        if (!gal_hhastemplate_(p)) {
            i32 n = p->form;
            p->form = 0;
            if (!n || !gal_hnodeinscope_(p, n)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
            gal_hgenimplied_(p, 0);
            if (gal_hcur_(p) != n) gal_herr_(p, "end-tag-too-early");
            gal_hstackremove_(p, n);
        } else {
            if (!gal_hinscope_(p, GAL_A_form, GAL_SC_DEFAULT)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
            gal_hgenimplied_(p, 0);
            if (!gal_his_(p, gal_hcur_(p), GAL_A_form)) gal_herr_(p, "end-tag-too-early");
            gal_hpopname_(p, GAL_A_form);
        }
        return 0;
    case GAL_A_p:
        if (!gal_hinscope_(p, GAL_A_p, GAL_SC_BUTTON)) {
            gal_herr_(p, "unexpected-end-tag");
            gal_hinsertbare_(p, GAL_A_p);
        }
        gal_hclosep_(p);
        return 0;
    case GAL_A_li:
        if (!gal_hinscope_(p, GAL_A_li, GAL_SC_LIST)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hgenimplied_(p, GAL_A_li);
        if (!gal_his_(p, gal_hcur_(p), GAL_A_li)) gal_herr_(p, "end-tag-too-early");
        gal_hpopname_(p, GAL_A_li);
        return 0;
    case GAL_A_dd: case GAL_A_dt:
        if (!gal_hinscope_(p, p->tag, GAL_SC_DEFAULT)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hgenimplied_(p, p->tag);
        if (!gal_his_(p, gal_hcur_(p), p->tag)) gal_herr_(p, "end-tag-too-early");
        gal_hpopname_(p, p->tag);
        return 0;
    case GAL_A_h1: case GAL_A_h2: case GAL_A_h3: case GAL_A_h4: case GAL_A_h5: case GAL_A_h6:
        if (!gal_hhasheading_(p)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hgenimplied_(p, 0);
        if (!gal_his_(p, gal_hcur_(p), p->tag)) gal_herr_(p, "end-tag-too-early");
        while (p->nst) {
            i32 c = gal_hcur_(p);
            gal_hpop_(p);
            if (NODE(c).ns == GAL_NS_HTML && gal_hheading_(NODE(c).name)) break;
        }
        return 0;
    case GAL_A_a: case GAL_A_b: case GAL_A_big: case GAL_A_code: case GAL_A_em: case GAL_A_font:
    case GAL_A_i: case GAL_A_nobr: case GAL_A_s: case GAL_A_small: case GAL_A_strike: case GAL_A_strong:
    case GAL_A_tt: case GAL_A_u:
        if (gal_haaa_(p, p->tag)) gal_hanyotherend_(p);
        return 0;
    case GAL_A_applet: case GAL_A_marquee: case GAL_A_object:
        if (!gal_hinscope_(p, p->tag, GAL_SC_DEFAULT)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hgenimplied_(p, 0);
        if (!gal_his_(p, gal_hcur_(p), p->tag)) gal_herr_(p, "end-tag-too-early");
        gal_hpopname_(p, p->tag);
        gal_hclearafe_(p);
        return 0;
    case GAL_A_br:
        gal_herr_(p, "unexpected-end-tag-br");
        p->tk.nattrs = 0;
        p->ty = GAL_TK_START;
        goto brtag;
    }
    gal_hanyotherend_(p);
    return 0;
}

static b32 gal_htext_mode_(gal_hp *p)
{
    if (p->ty == GAL_TK_CHARS) { gal_htext_(p, p->cs); return 0; }
    if (p->ty == GAL_TK_EOF) {
        gal_herr_(p, "eof-in-text");
        gal_hpop_(p);
        p->mode = p->orig;
        return 1;
    }
    if (p->ty == GAL_TK_END) {
        gal_hpop_(p);
        p->mode = p->orig;
    }
    return 0;
}

static void gal_hcleartable_(gal_hp *p, i32 which)
{
    for (;;) {
        i32 c = gal_hcur_(p);
        if (!c || NODE(c).ns != GAL_NS_HTML) { if (!c) return; gal_hpop_(p); continue; }
        gal_atom a = NODE(c).name;
        if (a == GAL_A_html || a == GAL_A_template) return;
        if (which == 0 && a == GAL_A_table) return;
        if (which == 1 && (a == GAL_A_tbody || a == GAL_A_tfoot || a == GAL_A_thead)) return;
        if (which == 2 && a == GAL_A_tr) return;
        gal_hpop_(p);
    }
}

static b32 gal_hintable_(gal_hp *p)
{
    i32 c = gal_hcur_(p);
    if (p->ty == GAL_TK_CHARS && NODE(c).ns == GAL_NS_HTML &&
        (NODE(c).name == GAL_A_table || NODE(c).name == GAL_A_tbody || NODE(c).name == GAL_A_template ||
         NODE(c).name == GAL_A_tfoot || NODE(c).name == GAL_A_thead || NODE(c).name == GAL_A_tr)) {
        p->ttext.len = 0;
        p->orig = p->mode;
        p->mode = GAL_IM_INTABLETEXT;
        return 1;
    }
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, -1); return 0; }
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (p->ty == GAL_TK_START) {
        switch (p->tag) {
        case GAL_A_caption:
            gal_hcleartable_(p, 0);
            gal_hmarker_(p);
            gal_hinserthtml_(p);
            p->mode = GAL_IM_INCAPTION;
            return 0;
        case GAL_A_colgroup:
            gal_hcleartable_(p, 0);
            gal_hinserthtml_(p);
            p->mode = GAL_IM_INCOLGROUP;
            return 0;
        case GAL_A_col:
            gal_hcleartable_(p, 0);
            gal_hinsertbare_(p, GAL_A_colgroup);
            p->mode = GAL_IM_INCOLGROUP;
            return 1;
        case GAL_A_tbody: case GAL_A_tfoot: case GAL_A_thead:
            gal_hcleartable_(p, 0);
            gal_hinserthtml_(p);
            p->mode = GAL_IM_INTBODY;
            return 0;
        case GAL_A_td: case GAL_A_th: case GAL_A_tr:
            gal_hcleartable_(p, 0);
            gal_hinsertbare_(p, GAL_A_tbody);
            p->mode = GAL_IM_INTBODY;
            return 1;
        case GAL_A_table:
            gal_herr_(p, "nested-table");
            if (!gal_hinscope_(p, GAL_A_table, GAL_SC_TABLE)) return 0;
            gal_hpopname_(p, GAL_A_table);
            gal_hresetmode_(p);
            return 1;
        case GAL_A_style: case GAL_A_script: case GAL_A_template:
            return gal_hmode_(p, GAL_IM_INHEAD);
        case GAL_A_input: {
            gal_str ty = gal_htokattr_(p, "type");
            if (!ty.data || !gal_strieq_(ty, S("hidden"))) break;
            gal_herr_(p, "input-in-table");
            gal_hinserthtml_(p);
            gal_hpop_(p);
            p->tk.selfclosing = 0;
            return 0;
        }
        case GAL_A_form:
            gal_herr_(p, "form-in-table");
            if (p->form && !gal_hhastemplate_(p)) return 0;
            {
                i32 n = gal_hinserthtml_(p);
                if (!gal_hhastemplate_(p)) p->form = n;
                gal_hpop_(p);
            }
            return 0;
        }
    } else if (p->ty == GAL_TK_END) {
        switch (p->tag) {
        case GAL_A_table:
            if (!gal_hinscope_(p, GAL_A_table, GAL_SC_TABLE)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
            gal_hpopname_(p, GAL_A_table);
            gal_hresetmode_(p);
            return 0;
        case GAL_A_body: case GAL_A_caption: case GAL_A_col: case GAL_A_colgroup: case GAL_A_html:
        case GAL_A_tbody: case GAL_A_td: case GAL_A_tfoot: case GAL_A_th: case GAL_A_thead: case GAL_A_tr:
            gal_herr_(p, "unexpected-end-tag");
            return 0;
        case GAL_A_template:
            return gal_hmode_(p, GAL_IM_INHEAD);
        }
    } else if (p->ty == GAL_TK_EOF) {
        return gal_hmode_(p, GAL_IM_INBODY);
    }
    gal_herr_(p, "foster-parenting");
    p->foster = 1;
    b32 r = gal_hmode_(p, GAL_IM_INBODY);
    p->foster = 0;
    return r;
}

static b32 gal_hintabletext_(gal_hp *p)
{
    if (p->ty == GAL_TK_CHARS) {
        if (p->cc == GAL_CC_NUL) { gal_herr_(p, "unexpected-null-character"); return 0; }
        gal_bputs_(p->t, &p->ttext, p->cs);
        return 0;
    }
    gal_str s = {p->ttext.data, p->ttext.len};
    b32 nonws = 0;
    for (iz k = 0; k < s.len && !nonws; k++) nonws = !gal_isspace_((u8)s.data[k]);
    if (nonws) {
        // reprocess as in table's "anything else": foster parented, in body
        gal_herr_(p, "foster-parenting-text");
        i32 ty = p->ty, cc = p->cc;
        gal_str cs = p->cs;
        p->ty = GAL_TK_CHARS;
        // split by class again: in body only cares whether a run has non-space
        iz k = 0;
        while (k < s.len) {
            iz j = k;
            b32 ws = gal_isspace_((u8)s.data[k]);
            while (j < s.len && (b32)gal_isspace_((u8)s.data[j]) == ws) j++;
            p->cs.data = s.data + k;
            p->cs.len = j - k;
            p->cc = ws ? GAL_CC_WS : GAL_CC_OTHER;
            p->foster = 1;
            gal_hmode_(p, GAL_IM_INBODY);
            p->foster = 0;
            k = j;
        }
        p->ty = ty;
        p->cc = cc;
        p->cs = cs;
    } else {
        gal_htext_(p, s);
    }
    p->ttext.len = 0;
    p->mode = p->orig;
    return 1;
}

static b32 gal_hincaption_(gal_hp *p)
{
    b32 reprocess = 0;
    if (END(caption) || END(table) ||
        (p->ty == GAL_TK_START && TAGIN(GAL_A_caption, GAL_A_col, GAL_A_colgroup, GAL_A_tbody, GAL_A_td,
                                        GAL_A_tfoot, GAL_A_th, GAL_A_thead, GAL_A_tr))) {
        reprocess = !END(caption);
        if (!gal_hinscope_(p, GAL_A_caption, GAL_SC_TABLE)) { gal_herr_(p, "unexpected-tag"); return 0; }
        gal_hgenimplied_(p, 0);
        if (!gal_his_(p, gal_hcur_(p), GAL_A_caption)) gal_herr_(p, "end-tag-too-early");
        gal_hpopname_(p, GAL_A_caption);
        gal_hclearafe_(p);
        p->mode = GAL_IM_INTABLE;
        return reprocess;
    }
    if (p->ty == GAL_TK_END && TAGIN(GAL_A_body, GAL_A_col, GAL_A_colgroup, GAL_A_html, GAL_A_tbody,
                                     GAL_A_td, GAL_A_tfoot, GAL_A_th, GAL_A_thead, GAL_A_tr)) {
        gal_herr_(p, "unexpected-end-tag");
        return 0;
    }
    return gal_hmode_(p, GAL_IM_INBODY);
}

static b32 gal_hincolgroup_(gal_hp *p)
{
    if (ISWS) { gal_htext_(p, p->cs); return 0; }
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, -1); return 0; }
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (START(html)) return gal_hmode_(p, GAL_IM_INBODY);
    if (START(col)) {
        gal_hinserthtml_(p);
        gal_hpop_(p);
        p->tk.selfclosing = 0;
        return 0;
    }
    if (END(colgroup)) {
        if (!gal_his_(p, gal_hcur_(p), GAL_A_colgroup)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hpop_(p);
        p->mode = GAL_IM_INTABLE;
        return 0;
    }
    if (END(col)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
    if (START(template) || END(template)) return gal_hmode_(p, GAL_IM_INHEAD);
    if (p->ty == GAL_TK_EOF) return gal_hmode_(p, GAL_IM_INBODY);
    if (!gal_his_(p, gal_hcur_(p), GAL_A_colgroup)) { gal_herr_(p, "unexpected-token"); return 0; }
    gal_hpop_(p);
    p->mode = GAL_IM_INTABLE;
    return 1;
}

static b32 gal_hintbody_(gal_hp *p)
{
    if (START(tr)) {
        gal_hcleartable_(p, 1);
        gal_hinserthtml_(p);
        p->mode = GAL_IM_INROW;
        return 0;
    }
    if (START(th) || START(td)) {
        gal_herr_(p, "cell-without-row");
        gal_hcleartable_(p, 1);
        gal_hinsertbare_(p, GAL_A_tr);
        p->mode = GAL_IM_INROW;
        return 1;
    }
    if (p->ty == GAL_TK_END && TAGIN(GAL_A_tbody, GAL_A_tfoot, GAL_A_thead)) {
        if (!gal_hinscope_(p, p->tag, GAL_SC_TABLE)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hcleartable_(p, 1);
        gal_hpop_(p);
        p->mode = GAL_IM_INTABLE;
        return 0;
    }
    if ((p->ty == GAL_TK_START && TAGIN(GAL_A_caption, GAL_A_col, GAL_A_colgroup, GAL_A_tbody,
                                        GAL_A_tfoot, GAL_A_thead)) || END(table)) {
        if (!gal_hinscope_(p, GAL_A_tbody, GAL_SC_TABLE) && !gal_hinscope_(p, GAL_A_thead, GAL_SC_TABLE) &&
            !gal_hinscope_(p, GAL_A_tfoot, GAL_SC_TABLE)) {
            gal_herr_(p, "unexpected-tag");
            return 0;
        }
        gal_hcleartable_(p, 1);
        gal_hpop_(p);
        p->mode = GAL_IM_INTABLE;
        return 1;
    }
    if (p->ty == GAL_TK_END && TAGIN(GAL_A_body, GAL_A_caption, GAL_A_col, GAL_A_colgroup, GAL_A_html,
                                     GAL_A_td, GAL_A_th, GAL_A_tr)) {
        gal_herr_(p, "unexpected-end-tag");
        return 0;
    }
    return gal_hmode_(p, GAL_IM_INTABLE);
}

static b32 gal_hinrow_(gal_hp *p)
{
    if (START(th) || START(td)) {
        gal_hcleartable_(p, 2);
        gal_hinserthtml_(p);
        p->mode = GAL_IM_INCELL;
        gal_hmarker_(p);
        return 0;
    }
    b32 trend = END(tr);
    b32 reproc = (p->ty == GAL_TK_START && TAGIN(GAL_A_caption, GAL_A_col, GAL_A_colgroup, GAL_A_tbody,
                                                 GAL_A_tfoot, GAL_A_thead, GAL_A_tr)) || END(table);
    if (p->ty == GAL_TK_END && TAGIN(GAL_A_tbody, GAL_A_tfoot, GAL_A_thead)) {
        if (!gal_hinscope_(p, p->tag, GAL_SC_TABLE)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        reproc = 1;
    }
    if (trend || reproc) {
        if (!gal_hinscope_(p, GAL_A_tr, GAL_SC_TABLE)) { gal_herr_(p, "unexpected-tag"); return 0; }
        gal_hcleartable_(p, 2);
        gal_hpop_(p);
        p->mode = GAL_IM_INTBODY;
        return reproc;
    }
    if (p->ty == GAL_TK_END && TAGIN(GAL_A_body, GAL_A_caption, GAL_A_col, GAL_A_colgroup, GAL_A_html,
                                     GAL_A_td, GAL_A_th)) {
        gal_herr_(p, "unexpected-end-tag");
        return 0;
    }
    return gal_hmode_(p, GAL_IM_INTABLE);
}

static void gal_hclosecell_(gal_hp *p)
{
    gal_hgenimplied_(p, 0);
    i32 c = gal_hcur_(p);
    if (!gal_his_(p, c, GAL_A_td) && !gal_his_(p, c, GAL_A_th)) gal_herr_(p, "end-tag-too-early");
    while (p->nst) {
        i32 x = gal_hcur_(p);
        gal_hpop_(p);
        if (gal_his_(p, x, GAL_A_td) || gal_his_(p, x, GAL_A_th)) break;
    }
    gal_hclearafe_(p);
    p->mode = GAL_IM_INROW;
}

static b32 gal_hincell_(gal_hp *p)
{
    if (END(td) || END(th)) {
        if (!gal_hinscope_(p, p->tag, GAL_SC_TABLE)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hgenimplied_(p, 0);
        if (!gal_his_(p, gal_hcur_(p), p->tag)) gal_herr_(p, "end-tag-too-early");
        gal_hpopname_(p, p->tag);
        gal_hclearafe_(p);
        p->mode = GAL_IM_INROW;
        return 0;
    }
    if (p->ty == GAL_TK_START && TAGIN(GAL_A_caption, GAL_A_col, GAL_A_colgroup, GAL_A_tbody, GAL_A_td,
                                       GAL_A_tfoot, GAL_A_th, GAL_A_thead, GAL_A_tr)) {
        if (!gal_hinscope_(p, GAL_A_td, GAL_SC_TABLE) && !gal_hinscope_(p, GAL_A_th, GAL_SC_TABLE)) {
            gal_herr_(p, "unexpected-start-tag");   // fragment case
            return 0;
        }
        gal_hclosecell_(p);
        return 1;
    }
    if (p->ty == GAL_TK_END && TAGIN(GAL_A_body, GAL_A_caption, GAL_A_col, GAL_A_colgroup, GAL_A_html)) {
        gal_herr_(p, "unexpected-end-tag");
        return 0;
    }
    if (p->ty == GAL_TK_END && TAGIN(GAL_A_table, GAL_A_tbody, GAL_A_tfoot, GAL_A_thead, GAL_A_tr)) {
        if (!gal_hinscope_(p, p->tag, GAL_SC_TABLE)) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hclosecell_(p);
        return 1;
    }
    return gal_hmode_(p, GAL_IM_INBODY);
}

static void gal_hswitchtemplate_(gal_hp *p, i32 mode)
{
    if (p->ntm) p->ntm--;
    p->tm[p->ntm++] = mode;
    p->mode = mode;
}

static b32 gal_hintemplate_(gal_hp *p)
{
    switch (p->ty) {
    case GAL_TK_CHARS: case GAL_TK_COMMENT: case GAL_TK_PI: case GAL_TK_DOCTYPE:
        return gal_hmode_(p, GAL_IM_INBODY);
    case GAL_TK_START:
        switch (p->tag) {
        case GAL_A_base: case GAL_A_basefont: case GAL_A_bgsound: case GAL_A_link: case GAL_A_meta:
        case GAL_A_noframes: case GAL_A_script: case GAL_A_style: case GAL_A_template: case GAL_A_title:
            return gal_hmode_(p, GAL_IM_INHEAD);
        case GAL_A_caption: case GAL_A_colgroup: case GAL_A_tbody: case GAL_A_tfoot: case GAL_A_thead:
            gal_hswitchtemplate_(p, GAL_IM_INTABLE);
            return 1;
        case GAL_A_col: gal_hswitchtemplate_(p, GAL_IM_INCOLGROUP); return 1;
        case GAL_A_tr: gal_hswitchtemplate_(p, GAL_IM_INTBODY); return 1;
        case GAL_A_td: case GAL_A_th: gal_hswitchtemplate_(p, GAL_IM_INROW); return 1;
        }
        gal_hswitchtemplate_(p, GAL_IM_INBODY);
        return 1;
    case GAL_TK_END:
        if (END(template)) return gal_hmode_(p, GAL_IM_INHEAD);
        gal_herr_(p, "unexpected-end-tag");
        return 0;
    case GAL_TK_EOF:
        if (!gal_hhastemplate_(p)) return 0;
        gal_herr_(p, "eof-in-template");
        gal_hpopname_(p, GAL_A_template);
        gal_hclearafe_(p);
        if (p->ntm) p->ntm--;
        gal_hresetmode_(p);
        return 1;
    }
    return 0;
}

static b32 gal_hafterbody_(gal_hp *p)
{
    if (ISWS) return gal_hmode_(p, GAL_IM_INBODY);
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, p->st[0]); return 0; }
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (START(html)) return gal_hmode_(p, GAL_IM_INBODY);
    if (END(html)) {
        if (p->ctx) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        p->mode = GAL_IM_AFTERAFTERBODY;
        return 0;
    }
    if (p->ty == GAL_TK_EOF) return 0;
    gal_herr_(p, "unexpected-token-after-body");
    p->mode = GAL_IM_INBODY;
    return 1;
}

static b32 gal_hinframeset_(gal_hp *p)
{
    if (ISWS) { gal_htext_(p, p->cs); return 0; }
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, -1); return 0; }
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (START(html)) return gal_hmode_(p, GAL_IM_INBODY);
    if (START(frameset)) { gal_hinserthtml_(p); return 0; }
    if (END(frameset)) {
        if (p->nst <= 1) { gal_herr_(p, "unexpected-end-tag"); return 0; }
        gal_hpop_(p);
        if (!p->ctx && !gal_his_(p, gal_hcur_(p), GAL_A_frameset)) p->mode = GAL_IM_AFTERFRAMESET;
        return 0;
    }
    if (START(frame)) {
        gal_hinserthtml_(p);
        gal_hpop_(p);
        p->tk.selfclosing = 0;
        return 0;
    }
    if (START(noframes)) return gal_hmode_(p, GAL_IM_INHEAD);
    if (p->ty == GAL_TK_EOF) {
        if (p->nst > 1) gal_herr_(p, "eof-in-frameset");
        return 0;
    }
    gal_herr_(p, "unexpected-token-in-frameset");
    return 0;
}

static b32 gal_hafterframeset_(gal_hp *p)
{
    if (ISWS) { gal_htext_(p, p->cs); return 0; }
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, -1); return 0; }
    if (p->ty == GAL_TK_DOCTYPE) { gal_herr_(p, "unexpected-doctype"); return 0; }
    if (START(html)) return gal_hmode_(p, GAL_IM_INBODY);
    if (END(html)) { p->mode = GAL_IM_AFTERAFTERFRAMESET; return 0; }
    if (START(noframes)) return gal_hmode_(p, GAL_IM_INHEAD);
    if (p->ty == GAL_TK_EOF) return 0;
    gal_herr_(p, "unexpected-token-after-frameset");
    return 0;
}

static b32 gal_hafterafter_(gal_hp *p, b32 frameset)
{
    if (p->ty == GAL_TK_COMMENT || p->ty == GAL_TK_PI) { gal_hcomment_(p, 0); return 0; }
    if (p->ty == GAL_TK_DOCTYPE || ISWS || START(html)) return gal_hmode_(p, GAL_IM_INBODY);
    if (p->ty == GAL_TK_EOF) return 0;
    if (frameset) {
        if (START(noframes)) return gal_hmode_(p, GAL_IM_INHEAD);
        gal_herr_(p, "unexpected-token-after-after-frameset");
        return 0;
    }
    gal_herr_(p, "unexpected-token-after-after-body");
    p->mode = GAL_IM_INBODY;
    return 1;
}

static b32 gal_hmode_(gal_hp *p, i32 mode)
{
    switch (mode) {
    case GAL_IM_INITIAL: return gal_hinitial_(p);
    case GAL_IM_BEFOREHTML: return gal_hbeforehtml_(p);
    case GAL_IM_BEFOREHEAD: return gal_hbeforehead_(p);
    case GAL_IM_INHEAD: return gal_hinhead_(p);
    case GAL_IM_INHEADNOSCRIPT: return gal_hinheadnoscript_(p);
    case GAL_IM_AFTERHEAD: return gal_hafterhead_(p);
    case GAL_IM_INBODY: return gal_hinbody_(p);
    case GAL_IM_TEXT: return gal_htext_mode_(p);
    case GAL_IM_INTABLE: return gal_hintable_(p);
    case GAL_IM_INTABLETEXT: return gal_hintabletext_(p);
    case GAL_IM_INCAPTION: return gal_hincaption_(p);
    case GAL_IM_INCOLGROUP: return gal_hincolgroup_(p);
    case GAL_IM_INTBODY: return gal_hintbody_(p);
    case GAL_IM_INROW: return gal_hinrow_(p);
    case GAL_IM_INCELL: return gal_hincell_(p);
    case GAL_IM_INTEMPLATE: return gal_hintemplate_(p);
    case GAL_IM_AFTERBODY: return gal_hafterbody_(p);
    case GAL_IM_INFRAMESET: return gal_hinframeset_(p);
    case GAL_IM_AFTERFRAMESET: return gal_hafterframeset_(p);
    case GAL_IM_AFTERAFTERBODY: return gal_hafterafter_(p, 0);
    case GAL_IM_AFTERAFTERFRAMESET: return gal_hafterafter_(p, 1);
    }
    return 0;
}

// HTML in foreign content: pop back to HTML, then the insertion mode's
// rules (directly: the adjusted current node may still be foreign in the
// fragment case).
static b32 gal_hbreakout_(gal_hp *p)
{
    gal_herr_(p, "html-in-foreign-content");
    for (;;) {
        i32 c = gal_hcur_(p);
        if (!c || NODE(c).ns == GAL_NS_HTML || gal_hmathtextip_(p, c) || gal_hhtmlip_(p, c)) break;
        gal_hpop_(p);
    }
    return gal_hmode_(p, p->mode);
}

// Foreign content.
static b32 gal_hforeign_(gal_hp *p)
{
    switch (p->ty) {
    case GAL_TK_CHARS:
        if (p->cc == GAL_CC_NUL) {
            gal_herr_(p, "unexpected-null-character");
            for (iz k = 0; k < p->cs.len; k++) gal_htext_(p, S(GAL_FFFD));
            return 0;
        }
        gal_htext_(p, p->cs);
        if (p->cc == GAL_CC_OTHER) p->fsok = 0;
        return 0;
    case GAL_TK_COMMENT: case GAL_TK_PI: gal_hcomment_(p, -1); return 0;
    case GAL_TK_DOCTYPE: gal_herr_(p, "unexpected-doctype"); return 0;
    case GAL_TK_START: {
        b32 out = TAGIN(GAL_A_b, GAL_A_big, GAL_A_blockquote, GAL_A_body, GAL_A_br, GAL_A_center,
                        GAL_A_code, GAL_A_dd, GAL_A_div, GAL_A_dl, GAL_A_dt, GAL_A_em, GAL_A_embed,
                        GAL_A_h1, GAL_A_h2, GAL_A_h3, GAL_A_h4, GAL_A_h5, GAL_A_h6, GAL_A_head,
                        GAL_A_hr, GAL_A_i, GAL_A_img, GAL_A_li, GAL_A_listing, GAL_A_menu, GAL_A_meta,
                        GAL_A_nobr, GAL_A_ol, GAL_A_p, GAL_A_pre, GAL_A_ruby, GAL_A_s, GAL_A_small,
                        GAL_A_span, GAL_A_strong, GAL_A_strike, GAL_A_sub, GAL_A_sup, GAL_A_table,
                        GAL_A_tt, GAL_A_u, GAL_A_ul, GAL_A_var);
        if (!out && p->tag == GAL_A_font) {
            out = gal_htokattr_(p, "color").data || gal_htokattr_(p, "face").data ||
                  gal_htokattr_(p, "size").data;
        }
        if (out) return gal_hbreakout_(p);
        i32 acn = gal_hadjcur_(p);
        i32 ns = NODE(acn).ns;
        gal_str name = {p->tk.name.data, p->tk.name.len};
        gal_atom a = p->tag;
        if (ns == GAL_NS_SVG) {
            gal_str m = gal_hmap_(gal_svgtags_, (i32)countof(gal_svgtags_), name);
            if (m.data != name.data) a = gal_intern_(p->t, p->d, m);
        }
        gal_hinsert_(p, ns, a, ns == GAL_NS_SVG ? GAL_ADJ_SVG : GAL_ADJ_MATHML);
        if (p->tk.selfclosing) {
            gal_hpop_(p);
            p->tk.selfclosing = 0;
        }
        return 0;
    }
    case GAL_TK_END: {
        if (p->tag == GAL_A_br || p->tag == GAL_A_p) return gal_hbreakout_(p);
        i32 c = gal_hcur_(p);
        if (p->tag == GAL_A_script && NODE(c).ns == GAL_NS_SVG && NODE(c).name == GAL_A_script) {
            gal_hpop_(p);
            return 0;
        }
        gal_str tn = {p->tk.name.data, p->tk.name.len};
        i32 k = p->nst - 1;
        if (!gal_strieq_(gal_atom_name(p->d, NODE(c).name), tn)) gal_herr_(p, "unexpected-end-tag");
        for (;;) {
            if (k == 0) return 0;
            i32 n = p->st[k];
            if (gal_strieq_(gal_atom_name(p->d, NODE(n).name), tn)) {
                gal_hpopto_(p, n);
                return 0;
            }
            k--;
            if (NODE(p->st[k]).ns == GAL_NS_HTML) return gal_hmode_(p, p->mode);
        }
    }
    }
    return 0;
}

// The tree construction dispatcher, for the current token.
static void gal_hdispatch_(gal_hp *p)
{
    for (i32 guard = 0; guard < 64; guard++) {
        i32 acn = gal_hadjcur_(p);
        b32 html = !acn || NODE(acn).ns == GAL_NS_HTML || p->ty == GAL_TK_EOF;
        if (!html && gal_hmathtextip_(p, acn)) {
            html = p->ty == GAL_TK_CHARS ||
                   (p->ty == GAL_TK_START && p->tag != GAL_A_mglyph && p->tag != GAL_A_malignmark);
        }
        if (!html && p->ty == GAL_TK_START && p->tag == GAL_A_svg &&
            NODE(acn).ns == GAL_NS_MATHML && NODE(acn).name == GAL_A_annotation_xml) html = 1;
        if (!html && gal_hhtmlip_(p, acn) && (p->ty == GAL_TK_START || p->ty == GAL_TK_CHARS)) html = 1;
        b32 again = html ? gal_hmode_(p, p->mode) : gal_hforeign_(p);
        if (!again) return;
    }
}

// Characters: split into runs of one class (whitespace, NUL, other), as
// the insertion modes treat the classes differently.
static void gal_hchars_(gal_hp *p, gal_str s)
{
    p->ty = GAL_TK_CHARS;
    // fast path: text in body or in an element of text
    i32 acn = gal_hadjcur_(p);
    if ((p->mode == GAL_IM_TEXT || p->mode == GAL_IM_INBODY) && acn && NODE(acn).ns == GAL_NS_HTML) {
        b32 nul = 0, other = 0;
        for (iz k = 0; k < s.len; k++) {
            u8 c = (u8)s.data[k];
            if (!c) { nul = 1; break; }
            if (!gal_isspace_(c)) other = 1;
        }
        if (!nul) {
            p->cs = s;
            p->cc = other ? GAL_CC_OTHER : GAL_CC_WS;
            gal_hdispatch_(p);
            return;
        }
    }
    iz k = 0;
    while (k < s.len) {
        u8 c = (u8)s.data[k];
        i32 cls = !c ? GAL_CC_NUL : gal_isspace_(c) ? GAL_CC_WS : GAL_CC_OTHER;
        iz j = k + 1;
        while (j < s.len) {
            u8 d = (u8)s.data[j];
            i32 dc = !d ? GAL_CC_NUL : gal_isspace_(d) ? GAL_CC_WS : GAL_CC_OTHER;
            if (dc != cls) break;
            j++;
        }
        p->cs.data = s.data + k;
        p->cs.len = j - k;
        p->cc = cls;
        gal_hdispatch_(p);
        k = j;
    }
}

static b32 gal_hvoid_(gal_atom a)
{
    switch (a) {
    case GAL_A_area: case GAL_A_base: case GAL_A_basefont: case GAL_A_bgsound: case GAL_A_br:
    case GAL_A_col: case GAL_A_embed: case GAL_A_frame: case GAL_A_hr: case GAL_A_image: case GAL_A_img:
    case GAL_A_input: case GAL_A_keygen: case GAL_A_link: case GAL_A_meta: case GAL_A_param:
    case GAL_A_source: case GAL_A_track: case GAL_A_wbr:
        return 1;
    }
    return 0;
}

#undef START
#undef END
#undef ISWS
#undef TAGIN

// Keep the tree at most GAL_MAX_DEPTH elements deep: the children of an
// element at the limit are moved up to follow it. The parser keeps the
// stack of open elements below the limit, so this only fires for trees
// deepened by misnesting repairs (the adoption agency, foster parenting).
// Each node moves at most once; the walk is iterative.
static void gal_hflatten_(gal_doc *d)
{
    gal_node *N = d->nodes;
    i32 c = N[0].first, depth = 1;
    while (c) {
        if (N[c].first && depth >= GAL_MAX_DEPTH) {
            b32 elem = 0;
            for (i32 k = N[c].first; k && !elem; k = N[k].next) elem = N[k].type == GAL_ELEMENT;
            if (elem) {
                i32 after = c;
                while (N[c].first) {
                    i32 k = N[c].first;
                    gal_insert_(d, N[c].parent, k, N[after].next);
                    after = k;
                }
            }
        }
        if (N[c].first) { c = N[c].first; depth++; continue; }
        while (c && !N[c].next) { c = N[c].parent; depth--; }
        if (c) c = N[c].next;
    }
}

static b32 gal_hhasattr_(gal_doc *d, i32 n, gal_atom a)
{
    for (i32 j = 0; j < d->nodes[n].nattr; j++) {
        gal_attr *x = &d->attrs[d->nodes[n].attr + j];
        if (x->name == a && x->ns == GAL_NS_NONE) return 1;
    }
    return 0;
}

// The next node in tree order within the subtree of root, or 0.
static i32 gal_hnext_(gal_node *N, i32 c, i32 root)
{
    if (N[c].first) return N[c].first;
    while (c != root && !N[c].next) c = N[c].parent;
    return c == root ? 0 : N[c].next;
}

// A select's selectedcontent element shows a copy of the selected
// option's contents (the customizable select). The result of the
// option insertion steps run during parsing is the same as running them
// once at the end: the last option with a selected attribute, else the
// first enabled option, deep-copied into the first selectedcontent.
static void gal_hselectedcontent_(gal_t *t, gal_doc *d)
{
    i32 nn = d->nnodes;
    for (i32 sel = 1; sel < nn; sel++) {
        gal_node *N = d->nodes;
        if (N[sel].type != GAL_ELEMENT || N[sel].ns != GAL_NS_HTML || N[sel].name != GAL_A_select) continue;
        if (gal_hhasattr_(d, sel, GAL_A_multiple)) continue;
        i32 sc = 0, chosen = 0, firstok = 0;
        for (i32 c = gal_hnext_(N, sel, sel); c; c = gal_hnext_(N, c, sel)) {
            if (N[c].type != GAL_ELEMENT || N[c].ns != GAL_NS_HTML) continue;
            if (N[c].name == GAL_A_selectedcontent && !sc) sc = c;
            if (N[c].name != GAL_A_option) continue;
            if (gal_hhasattr_(d, c, GAL_A_selected)) chosen = c;
            b32 dis = gal_hhasattr_(d, c, GAL_A_disabled);
            i32 par = N[c].parent;
            if (N[par].ns == GAL_NS_HTML && N[par].name == GAL_A_optgroup && gal_hhasattr_(d, par, GAL_A_disabled)) dis = 1;
            if (!dis && !firstok) firstok = c;
        }
        if (!chosen) chosen = firstok;
        if (!sc || !chosen) continue;
        b32 inside = 0;
        for (i32 a = sc; a && !inside; a = N[a].parent) inside = a == chosen;
        if (inside) continue;
        while (N[sc].first) gal_unlink_(d, N[sc].first);
        // copy: walk the option's subtree, mirroring each node under the
        // copy of its parent
        i32 src = N[chosen].first, dst = sc;
        while (src) {
            i32 cp = gal_nodenew_(t, d, d->nodes[src].type);
            N = d->nodes;
            N[cp].ns = N[src].ns;
            N[cp].flags = N[src].flags;
            N[cp].name = N[src].name;
            if (N[src].type == GAL_ELEMENT) { N[cp].attr = N[src].attr; N[cp].nattr = N[src].nattr; }
            N[cp].text = N[src].text;
            gal_insert_(d, dst, cp, 0);
            if (N[src].first) { src = N[src].first; dst = cp; continue; }
            while (src != chosen && !N[src].next) { src = N[src].parent; dst = N[dst].parent; }
            src = src == chosen ? 0 : N[src].next;
        }
    }
}

typedef struct {
    gal_t          t;
    gal_ctx       *cx;
    gal_arena     *arena;
    gal_str        html;
    gal_parseopts  opts;
    gal_doc       *doc;
} gal_parserun;

static void gal_parse_(void *arg)
{
    gal_parserun *R = (gal_parserun *)arg;
    gal_t *t = &R->t;
    gal_doc *d = gal_docnew_(t, R->cx, R->arena);
    R->doc = d;
    gal_hp hp, *p = &hp;
    gal_zero_(p, (iz)sizeof(*p));
    p->t = t;
    p->d = d;
    gal_tinit_(&p->tk, t, gal_hprep_(t, R->html, 1));
    p->tk.doc = d;
    p->st = NEW(t, GAL_MAX_DEPTH, i32);
    p->afe = NEW(t, GAL_HAFEMAX + 1, i32);
    p->tm = NEW(t, GAL_MAX_DEPTH + 1, i32);
    p->fsok = 1;
    p->scripting = R->opts.scripting != 0;
    p->srcdoc = R->opts.iframe_srcdoc != 0;
    gal_hmkgrow_(p);
    if (R->opts.context.len > 0) {
        // the fragment case: a detached context element, a root html
        i32 cxn = gal_nodenew_(t, d, GAL_ELEMENT);
        gal_hmkgrow_(p);
        NODE(cxn).ns = R->opts.context_ns ? R->opts.context_ns : GAL_NS_HTML;
        NODE(cxn).name = gal_intern_(t, d, R->opts.context);
        p->ctx = cxn;
        i32 root = gal_nodenew_(t, d, GAL_ELEMENT);
        gal_hmkgrow_(p);
        NODE(root).ns = GAL_NS_HTML;
        NODE(root).name = GAL_A_html;
        gal_insert_(d, 0, root, 0);
        p->root = root;
        d->x->fragment = root;
        gal_hpush_(p, root);
        if (NODE(cxn).ns == GAL_NS_HTML) {
            switch (NODE(cxn).name) {
            case GAL_A_title: case GAL_A_textarea: p->tk.state = GAL_TS_RCDATA; break;
            case GAL_A_style: case GAL_A_xmp: case GAL_A_iframe: case GAL_A_noembed: case GAL_A_noframes:
                p->tk.state = GAL_TS_RAWTEXT; break;
            case GAL_A_script: p->tk.state = GAL_TS_SCRIPT; break;
            case GAL_A_noscript: if (p->scripting) p->tk.state = GAL_TS_RAWTEXT; break;
            case GAL_A_plaintext: p->tk.state = GAL_TS_PLAINTEXT; break;
            case GAL_A_template: p->tm[p->ntm++] = GAL_IM_INTEMPLATE; break;
            }
        }
        gal_hresetmode_(p);
    }
    for (;;) {
        i32 acn = gal_hadjcur_(p);
        p->tk.foreign = acn && NODE(acn).ns != GAL_NS_HTML;
        i32 ty = gal_tnext_(&p->tk);
        if (p->skiplf) {
            p->skiplf = 0;
            if (ty == GAL_TK_CHARS) {
                gal_str s = gal_tcharsof_(&p->tk);
                if (s.len && s.data[0] == '\n') {
                    s.data++;
                    s.len--;
                }
                if (s.len) gal_hchars_(p, s);
                continue;
            }
        }
        if (ty == GAL_TK_CHARS) {
            gal_hchars_(p, gal_tcharsof_(&p->tk));
            continue;
        }
        p->ty = ty;
        if (ty == GAL_TK_START || ty == GAL_TK_END) {
            gal_str nm = {p->tk.name.data, p->tk.name.len};
            p->tag = gal_intern_(t, d, nm);
            // past the depth limit: count unmatched start tags, and let
            // end tags uncount them
            if (ty == GAL_TK_END && p->over) { p->over--; continue; }
            if (ty == GAL_TK_START && p->nst >= GAL_HFULL && !p->tk.selfclosing && !gal_hvoid_(p->tag)) {
                gal_limit_(t, S("element nesting deeper than GAL_MAX_DEPTH"));
                i32 par, ref;
                gal_hplace_(p, 0, &par, &ref);
                i32 cur = gal_hcur_(p);
                i32 ns = cur ? NODE(cur).ns : GAL_NS_HTML;
                i32 n = gal_hcreate_(p, ns, p->tag, ns == GAL_NS_SVG ? GAL_ADJ_SVG : ns == GAL_NS_MATHML ? GAL_ADJ_MATHML : 0);
                gal_hput_(p, n, par, ref);
                p->over++;
                continue;
            }
        }
        gal_hdispatch_(p);
        if (ty == GAL_TK_START && p->tk.selfclosing) {
            gal_herr_(p, "non-void-html-element-start-tag-with-trailing-solidus");
            p->tk.selfclosing = 0;
        }
        if (ty == GAL_TK_EOF) break;
    }
    while (p->nst) gal_hpop_(p);
    d->nerrors = p->tk.nerrors;
    if (p->hassc) gal_hselectedcontent_(t, d);
    gal_hflatten_(d);
    gal_numberelems_(t, d);
}

gal_doc *gal_parse_ex(gal_ctx *cx, gal_arena *a, gal_str html, gal_parseopts const *opts)
{
    if (!cx || !a || html.len < 0 || (html.len && !html.data)) return 0;
    gal_parserun R;
    gal_zero_(&R, (iz)sizeof(R));
    R.t.cx = cx;
    R.t.arena = a;
    R.cx = cx;
    R.arena = a;
    R.html = html;
    if (opts) R.opts = *opts;
    if (!gal_run_(&R.t, &cx->host, gal_parse_, &R)) {
        if (!R.doc) return 0;
        R.doc->failed = 1;
        gal_diag_(&R.t, GAL_D_OOM, S("out of memory while parsing"), S(""), -1);
    }
    return R.doc;
}

gal_doc *gal_parse(gal_ctx *cx, gal_arena *a, gal_str html)
{
    return gal_parse_ex(cx, a, html, 0);
}
#undef NODE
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
