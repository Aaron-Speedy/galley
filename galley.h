// galley.h: HTML and CSS without a browser: parse, style, compute, lay out
// Unlicense (public domain): see the notice at the end of this comment.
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
// execute and raise in gal_host (setjmp and longjmp, or C++ exceptions),
// or GALLEY_SETJMP be defined to use <setjmp.h> (the one library header
// the core may then include).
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
// Released into the public domain under the Unlicense (see LICENSE). The
// named character reference table inside is from the WHATWG HTML standard
// (CC BY 4.0; see THIRD-PARTY.md).
#ifndef GALLEY_H
#define GALLEY_H

// The version: MAJOR.MINOR.PATCH. Within a major version the API and
// ABI only grow (see "Compatibility" in README.md).
#define GALLEY_VERSION_MAJOR 0
#define GALLEY_VERSION_MINOR 9
#define GALLEY_VERSION_PATCH 0
#define GALLEY_VERSION "0.9.0"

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
// Stack. Style and the parsers use explicit stacks; layout recurses once
// per level of box nesting, which GAL_MAX_DEPTH bounds. At the default
// depth the worst case (inline blocks nested 500 deep) needs about 1 MB
// of stack; smaller stacks should lower GAL_MAX_DEPTH in proportion.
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
    struct gal_frag   *frags;  int32_t nfrags;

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
    float x, y, w, h;      // the border box
    float margin[4];       // used margins, top right bottom left
    float border[4];
    float padding[4];
    float ox, oy, ow, oh;  // scrollable overflow: the union of the box's
                           // padding box and its descendants' (data only)
    float baseline;        // first baseline, from the top of the border
                           // box (-1: none)
    int32_t line, nlines;  // its line boxes (block containers), in doc->lines
    int32_t frag, nfrags;  // inline boxes: fragments, in doc->frags
    int32_t run, nruns;    // text, br and markers: runs, in doc->runs
};

// A line box of a block container.
typedef struct gal_line {
    int32_t box;           // the block container
    float x, y, w, h;      // the line box
    float baseline;        // from the top of the page
} gal_line;

// One piece of an inline box on one line.
typedef struct gal_frag {
    int32_t box, line;
    float x, y, w, h;      // its border box on that line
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
} gal_run;

// Lay out the styled document (gal_style first) for the media. Returns 0
// on failure (out of memory: see gal_failed).
int32_t gal_layout(gal_doc *, gal_media const *);

// The first box generated by a node (-1 when it has none).
int32_t gal_box_of(gal_doc *, int32_t node);

// The node at a point (page coordinates): the deepest element (or text)
// whose box contains it, in painting order; 0 when none.
int32_t gal_hit(gal_doc *, float x, float y);

// The box tree as text, one box per line, indented by depth. Returns the
// length needed (the text is cut at cap).
ptrdiff_t gal_dump_layout(gal_doc *, char *buf, ptrdiff_t cap);

// For custom display types (gal_ext_display): lay out a child box of the
// custom container with the given available inline size (and definite
// block size, or a negative number), returning its margin box size;
// then place it with gal_place_child at a position relative to the
// container's content box.
typedef struct gal_lctx gal_lctx;
void gal_layout_child(gal_lctx *, int32_t box, float availw, float availh, float *w, float *h);
void gal_place_child(gal_lctx *, int32_t box, float x, float y);
// The children of a box during layout (-1 at the end), and a box's style.
int32_t gal_child_first(gal_lctx *, int32_t box);
int32_t gal_child_next(gal_lctx *, int32_t box);
gal_cstyle const *gal_lbox_style(gal_lctx *, int32_t box);

// A custom display type's layout: lay out the children of box within the
// available inline size and store the content size in *w and *h. availh
// is the definite block size, or a negative number when it is not known.
// Children are the box's children in doc->boxes.
typedef void (*gal_layoutfn)(void *ctx, gal_lctx *, int32_t box,
                             float availw, float availh, float *w, float *h);

// A custom display type: "display: <name>" (an identifier; names like
// --masonry keep clear of future CSS) lays the box's children out with
// fn. The box is block-level and establishes a formatting context.
int32_t gal_ext_display(gal_ctx *, gal_str name, gal_layoutfn fn, void *ctx);
#ifdef GALLEY_HOSTED
// A growable arena backed by malloc, with blocks of at least blocksize.
// Free it with gal_freechain.
gal_arena gal_newarena(ptrdiff_t blocksize);
// Read a whole file into the arena; a null string on failure.
gal_str   gal_readfile(gal_arena *, char const *path);
// A gal_host.fetch for local files: url is resolved against the
// directory of base (file:// prefixes are dropped); absolute paths and
// other schemes are refused unless allow_abs is set in ctx (a pointer to
// an int32_t, or null for refusing).
int32_t   gal_hostfetch(void *ctx, gal_str base, gal_str url, gal_arena *, gal_str *out);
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

#if defined(GALLEY_SETJMP)
// For compilers without __builtin_setjmp (and to use the C library's):
// setjmp and longjmp, with the jmp_buf in the env words.
#  include <setjmp.h>
#  define GAL_BUILTIN_UNWIND 1
typedef char gal_jmpfits_[sizeof(jmp_buf) <= sizeof(void *) * GAL_ENV_WORDS ? 1 : -1];
GAL_NOINLINE static i32 gal_bexec_(void **env, void (*fn)(void *), void *arg)
{
    if (setjmp(*(jmp_buf *)env)) return 0;
    fn(arg);
    return 1;
}
GAL_NOINLINE static void gal_braise_(void **env)
{
    longjmp(*(jmp_buf *)env, 1);
}
#elif defined(__GNUC__) || defined(__clang__)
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
    i32       fragment;     // fragment parsing: the root html element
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
    gal_zero_(n, (iz)sizeof(*n));   // reserved space is not zeroed
    n->type = (u8)type;
    return (i32)(n - d->nodes);
}

// Reserve room for about the nodes and attributes a source of len bytes
// makes (one node per 24 bytes, one attribute per 48), so the arrays
// rarely move while parsing. The room is not zeroed.
static void gal_docreserve_(gal_t *t, gal_doc *d, iz len)
{
    iz nn = len / 24 + 64, na = len / 48 + 16;
    if (nn > GAL_MAX_NODES) nn = GAL_MAX_NODES;
    if (na > 1 << 26) na = 1 << 26;
    if (nn > d->x->nodecap) {
        gal_node *v = NEWRAW(t, nn, gal_node);
        gal_cpy_(v, d->nodes, (iz)d->nnodes * (iz)sizeof(gal_node));
        d->nodes = v;
        d->x->nodecap = (i32)nn;
    }
    if (na > d->x->attrcap) {
        gal_attr *v = NEWRAW(t, na, gal_attr);
        gal_cpy_(v, d->attrs, (iz)d->nattrs * (iz)sizeof(gal_attr));
        d->attrs = v;
        d->x->attrcap = (i32)na;
    }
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
    gal_docreserve_(t, d, R->html.len);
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
// CSS syntax: tokenizer
// ----------------------------------------------------------------------

typedef struct {
    gal_t    *t;
    u8 const *s;
    iz        n, i;
    b32       urange;
    gal_ctok *tok;  i32 ntok, ctok;
} gal_ctz;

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
        i32 save = p->i;   // the sum needs to see the whitespace before + or -
        gal_ctok const *k = gal_vpeek_(p);
        if (p->bad || !k) { p->i = save; break; }
        if (gal_vdelim_(k, '*')) { p->i++; gal_cvalue_(p); n++; continue; }
        if (gal_vdelim_(k, '/')) { p->i++; gal_cvalue_(p); gal_cemit_(p, GAL_C_INV, 0, 1, 0); n++; continue; }
        p->i = save;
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
    // deprecated system colors (CSS Color 4, appendix A)
    {"activeborder", 0x767676}, {"activecaption", 0xffffff}, {"appworkspace", 0xffffff},
    {"background", 0xffffff}, {"buttonhighlight", 0xefefef}, {"buttonshadow", 0xefefef},
    {"captiontext", 0x000000}, {"inactiveborder", 0x767676}, {"inactivecaption", 0xffffff},
    {"inactivecaptiontext", 0x808080}, {"infobackground", 0xffffff}, {"infotext", 0x000000},
    {"menu", 0xffffff}, {"menutext", 0x000000}, {"scrollbar", 0xffffff},
    {"threeddarkshadow", 0x767676}, {"threedface", 0xc0c0c0}, {"threedhighlight", 0x767676},
    {"threedlightshadow", 0x767676}, {"threedshadow", 0x767676}, {"window", 0xffffff},
    {"windowframe", 0x767676}, {"windowtext", 0x000000},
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

int32_t gal_parse_color(gal_ctx *cx, gal_str css, int32_t dark, gal_color *out, char *serial,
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
    j.dark = dark != 0;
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
typedef struct { gal_str name, syntax, initial; b32 inherits; } gal_extprop;
typedef struct { gal_str name; gal_fnfn fn; void *ctx; } gal_extfn;
typedef struct { gal_computedfn fn; void *ctx; } gal_exthook;

struct gal_ctxx {
    gal_extpc *pc; i32 npc, cpc;
    gal_buf    uacss;           // extension UA rules
    gal_extdisplay *disp; i32 ndisp, cdisp;
    gal_extunit *units; i32 nunits, cunits;
    gal_extatrule *atrule; i32 natrule, catrule;
    gal_extprop *props; i32 nprops, cprops;
    gal_extfn *fns; i32 nfns, cfns;
    gal_exthook *hooks; i32 nhooks, chooks;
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

typedef struct { gal_ctx *cx; gal_str name; gal_layoutfn fn; void *ctx; i32 r; gal_t *t; } gal_extdispjob;

static void gal_extdispjob_(void *arg)
{
    gal_extdispjob *j = (gal_extdispjob *)arg;
    struct gal_ctxx *X = j->cx->x;
    gal_extdisplay *e = PUSH(j->t, X->disp, X->ndisp, X->cdisp);
    e->name = gal_strdup_(j->t, j->name);
    e->fn = j->fn;
    e->ctx = j->ctx;
    j->r = X->ndisp - 1;
}

int32_t gal_ext_display(gal_ctx *cx, gal_str name, gal_layoutfn fn, void *ctx)
{
    if (!cx || cx->sealed || name.len <= 0 || !fn || !gal_ctxx_(cx)) return -1;
    if (cx->x->ndisp >= 255 - GAL_DISPLAY_CUSTOM) return -1;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = cx->arena;
    gal_extdispjob j = {cx, name, fn, ctx, -1, &t};
    if (!gal_run_(&t, &cx->host, gal_extdispjob_, &j)) return -1;
    return j.r;
}

typedef struct { gal_ctx *cx; gal_t *t; i32 kind; gal_str a, b, c; i32 flag; void *fn, *ctx; i32 r; } gal_extgen;

static void gal_extgenjob_(void *arg)
{
    gal_extgen *j = (gal_extgen *)arg;
    struct gal_ctxx *X = j->cx->x;
    if (j->kind == 0) {
        gal_extprop *p = PUSH(j->t, X->props, X->nprops, X->cprops);
        p->name = gal_strdup_(j->t, j->a);
        p->syntax = gal_strdup_(j->t, j->b);
        p->initial = gal_strdup_(j->t, j->c);
        p->inherits = j->flag;
        j->r = X->nprops - 1;
    } else if (j->kind == 1) {
        gal_extfn *f = PUSH(j->t, X->fns, X->nfns, X->cfns);
        f->name = gal_strdup_(j->t, j->a);
        f->fn = (gal_fnfn)(uintptr_t)j->fn;
        f->ctx = j->ctx;
        j->r = X->nfns - 1;
    } else {
        gal_exthook *h = PUSH(j->t, X->hooks, X->nhooks, X->chooks);
        h->fn = (gal_computedfn)(uintptr_t)j->fn;
        h->ctx = j->ctx;
        j->r = X->nhooks - 1;
    }
}

static i32 gal_extgen_(gal_ctx *cx, i32 kind, gal_str a, gal_str b, gal_str c, i32 flag, void *fn, void *ctx)
{
    if (!cx || cx->sealed || !gal_ctxx_(cx)) return -1;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = cx;
    t.arena = cx->arena;
    gal_extgen j = {cx, &t, kind, a, b, c, flag, fn, ctx, -1};
    if (!gal_run_(&t, &cx->host, gal_extgenjob_, &j)) return -1;
    return j.r;
}

int32_t gal_ext_property(gal_ctx *cx, gal_str name, gal_str syntax, int32_t inherits, gal_str initial)
{
    if (name.len < 3 || name.data[0] != '-' || name.data[1] != '-') return -1;
    return gal_extgen_(cx, 0, name, syntax, initial, inherits != 0, 0, 0);
}

int32_t gal_ext_function(gal_ctx *cx, gal_str name, gal_fnfn fn, void *ctx)
{
    if (!fn || name.len < 3 || name.data[0] != '-' || name.data[1] != '-') return -1;
    gal_str none = {"", 0};
    return gal_extgen_(cx, 1, name, none, none, 0, (void *)(uintptr_t)fn, ctx);
}

int32_t gal_ext_computed(gal_ctx *cx, gal_computedfn fn, void *ctx)
{
    if (!fn) return -1;
    gal_str none = {"", 0};
    return gal_extgen_(cx, 2, none, none, none, 0, (void *)(uintptr_t)fn, ctx);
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
    u8 **hasbits;     // per list: precomputed :has() results by element (or null)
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
    // the complex selector being built (nested lists finish first, so
    // their simple selectors never interleave with the outer one's)
    gal_simple *cs; i32 ncs, ccs;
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
    if (p->S->ns + p->ncs >= (1 << 24)) { p->bad = 1; gal_oom_(p->t); }
    gal_simple *s = PUSH(p->t, p->cs, p->ncs, p->ccs);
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
            i32 sidx = (i32)(s - p->cs);
            if (!fn) {
                *spec += 1u << 10;
                i = j + 1;
                continue;
            }
            i32 close = n->match, ab = j + 1;
            if (close > end) close = end;
            if (pc == GAL_PC_NOT || pc == GAL_PC_IS || pc == GAL_PC_WHERE || pc == GAL_PC_HAS) {
                if (++p->depth > GAL_MAX_SELECTOR_DEPTH) { p->bad = 1; return 0; }
                if (pc == GAL_PC_HAS && p->cs[sidx].kind == GAL_SS_PSEUDO) {
                    // :has() cannot nest :has()
                }
                i32 l = gal_sellist_(p, ab, close, pc == GAL_PC_HAS, pc == GAL_PC_IS || pc == GAL_PC_WHERE);
                p->depth--;
                if (l < 0) { p->bad = 1; return 0; }
                p->cs[sidx].sub = l;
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
                p->cs[sidx].value = a->s;
                v.i++;
                if (pc == GAL_PC_DIR) {
                    if (gal_strieq_(a->s, S("ltr"))) p->cs[sidx].a = 0;
                    else if (gal_strieq_(a->s, S("rtl"))) p->cs[sidx].a = 1;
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
                p->cs[sidx].a = a;
                p->cs[sidx].b = b;
                *spec += 1u << 10;
                if (of < close) {
                    if (++p->depth > GAL_MAX_SELECTOR_DEPTH) { p->bad = 1; return 0; }
                    i32 l = gal_sellist_(p, of + 1, close, 0, 0);
                    p->depth--;
                    if (l < 0) { p->bad = 1; return 0; }
                    p->cs[sidx].sub = l;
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
    // anything consumed (some branches above continue past count++)
    count += i > *pi;
    *pi = i;
    return count > 0;
}

static u32 gal_bloomhash_(gal_atom a, u32 salt) { return ((u32)a * 2654435761u) ^ salt; }

static b32 gal_scomplex2_(gal_spar *p, i32 i, i32 end, b32 relative, gal_complex *out);

// A complex selector from tokens [beg, end). Compounds are parsed left to
// right, then the array is reversed by compound into matching order.
static b32 gal_scomplex_(gal_spar *p, i32 beg, i32 end, b32 relative, gal_complex *out)
{
    gal_ctok const *T = p->ts->t;
    i32 i = beg;
    while (i < end && T[i].type == GAL_T_WS) i++;
    while (end > i && T[end-1].type == GAL_T_WS) end--;
    if (i >= end) return 0;
    gal_simple *savecs = p->cs;
    i32 savencs = p->ncs, saveccs = p->ccs;
    p->cs = 0; p->ncs = 0; p->ccs = 0;
    b32 ok = gal_scomplex2_(p, i, end, relative, out);
    p->cs = savecs; p->ncs = savencs; p->ccs = saveccs;
    return ok;
}

static b32 gal_scomplex2_(gal_spar *p, i32 i, i32 end, b32 relative, gal_complex *out)
{
    gal_ctok const *T = p->ts->t;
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
        starts[nb] = p->ncs;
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
    i32 total = p->ncs;
    gal_simple *tmp = NEWRAW(p->t, total + nb + 1, gal_simple);
    i32 n = 0;
    for (i32 k = nb - 1; k >= 0; k--) {
        i32 s0 = starts[k], s1 = k + 1 < nb ? starts[k + 1] : p->ncs;
        for (i32 q = s0; q < s1; q++) tmp[n++] = p->cs[q];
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
    i32 first = p->S->ns;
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

// :nth-child(An+B of S) counts per sibling list, computed once per
// (parent, list) and kept by the worker (a pure function of the tree, so
// every worker gets the same answers).
typedef struct { i32 parent, list; void const *S; i32 *fwd; i32 total; } gal_nthent;
typedef struct { gal_t *t; gal_nthent *v; i32 n, cap; } gal_nthcache;

typedef struct {
    gal_doc *d;
    gal_sels const *S;
    gal_einfo const *E;
    i32 scope;            // :scope element, -1 for the root
    i32 hasdepth;
    gal_nthcache *nth;    // may be null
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
        if (m->nth) {
            // count matching siblings once per sibling list
            gal_nthcache *C = m->nth;
            i32 pnode = d->nodes[d->elems[e]].parent;
            gal_nthent *f = 0;
            for (i32 q = C->n - 1; q >= 0 && q >= C->n - 64 && !f; q--) {
                if (C->v[q].parent == pnode && C->v[q].list == s->sub && C->v[q].S == m->S) f = &C->v[q];
            }
            if (!f) {
                f = PUSH(C->t, C->v, C->n, C->cap);
                f->parent = pnode;
                f->list = s->sub;
                f->S = m->S;
                f->fwd = NEW(C->t, E[e].nsib + 1, i32);
                i32 k = 0, cnt = 0;
                for (i32 c = d->nodes[pnode].first; c; c = d->nodes[c].next) {
                    if (d->nodes[c].type != GAL_ELEMENT) continue;
                    if (gal_listmatch_(m, s->sub, d->nodes[c].elem)) cnt++;
                    if (k <= E[e].nsib) f->fwd[k] = cnt;
                    k++;
                }
                f->total = cnt;
            }
            i32 at = f->fwd[E[e].idx - 1];
            return gal_nth_(s->a, s->b, last ? f->total - at + 1 : at);
        }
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
    if (m->S->hasbits && m->S->hasbits[list]) return m->S->hasbits[list][e];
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

// Precompute :has() for relative selectors that are one compound after
// their combinator (":has(> img)", ":has(.x)", ":has(+ p)", ":has(~ p)"):
// the compound's matches do not depend on the anchor, so each kind is one
// pass over the tree (children before parents, later siblings first)
// instead of a search per element. Other :has() arguments are searched.
static void gal_hasprecompute_(gal_t *t, gal_doc *d, gal_einfo const *E, gal_sels *S)
{
    for (i32 k = 0; k < S->ns; k++) {
        gal_simple const *sp = &S->s[k];
        if (sp->kind != GAL_SS_PSEUDO || sp->op != GAL_PC_HAS || sp->sub < 0) continue;
        i32 list = sp->sub;
        if (S->hasbits && S->hasbits[list]) continue;
        gal_sellist L = S->lists[list];
        b32 simple = 1;
        for (i32 q = 0; q < L.n && simple; q++) {
            gal_complex const *c = &S->c[L.first + q];
            for (i32 r = 0; r < c->n - 1 && simple; r++) if (S->s[c->first + r].kind == GAL_SS_COMB) simple = 0;
            if (S->s[c->first + c->n - 1].kind != GAL_SS_COMB) simple = 0;
            // a nested :has() keeps the search (it is invalid anyway)
            for (i32 r = 0; r < c->n && simple; r++) {
                gal_simple const *x = &S->s[c->first + r];
                if (x->kind == GAL_SS_PSEUDO && x->op == GAL_PC_HAS) simple = 0;
            }
        }
        if (!simple) continue;
        if (!S->hasbits) S->hasbits = NEW(t, S->nl + 1, u8 *);
        i32 n = d->nelems;
        u8 *res = NEW(t, n + 1, u8), *mt = NEW(t, n + 1, u8), *sub = NEW(t, n + 1, u8);
        gal_mctx m;
        gal_zero_(&m, (iz)sizeof(m));
        m.d = d;
        m.S = S;
        m.E = E;
        m.scope = -1;
        m.hasdepth = 1;   // nested :has() inside the compound never matches
        for (i32 q = 0; q < L.n; q++) {
            gal_complex const *c = &S->c[L.first + q];
            i32 comb = S->s[c->first + c->n - 1].op;
            for (i32 e = 0; e < n; e++) {
                i32 nx;
                mt[e] = (u8)gal_compoundmatch_(&m, S->s + c->first, c->n, 0, e, &nx);
            }
            if (comb == GAL_SC_DESC) {
                gal_zero_(sub, n + 1);
                // children come after parents in tree order: walk backwards
                for (i32 e = n - 1; e >= 0; e--) {
                    i32 p = E[e].parent;
                    if (p >= 0 && (mt[e] || sub[e])) sub[p] = 1;
                }
                for (i32 e = 0; e < n; e++) res[e] |= sub[e];
            } else if (comb == GAL_SC_CHILD) {
                for (i32 e = 0; e < n; e++) if (mt[e] && E[e].parent >= 0) res[E[e].parent] = 1;
            } else {
                // siblings: the next element sibling, or any later one
                for (i32 e = n - 1; e >= 0; e--) {
                    i32 nxs = -1;
                    for (i32 x = d->nodes[d->elems[e]].next; x; x = d->nodes[x].next) {
                        if (d->nodes[x].type == GAL_ELEMENT) { nxs = d->nodes[x].elem; break; }
                    }
                    if (nxs < 0) { sub[e] = 0; continue; }
                    if (comb == GAL_SC_NEXT) res[e] |= mt[nxs];
                    else { sub[e] = (u8)(mt[nxs] || sub[nxs]); res[e] |= sub[e]; }
                }
            }
        }
        S->hasbits[list] = res;
    }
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
                // auto repeats need fixed sizes: a fixed minimum or maximum
                if (autorep && !(tr.min.kind == GAL_V_LEN || tr.min.kind == GAL_V_CALC ||
                                 tr.max.kind == GAL_V_LEN || tr.max.kind == GAL_V_CALC)) return 0;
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
        // a custom function (gal_ext_function): its arguments substituted,
        // then replaced by what the extension writes
        if (k->type == GAL_T_FUNCTION && k->s.len > 2 && k->s.data[0] == '-' && k->s.data[1] == '-') {
            struct gal_ctxx *X = c->d->cx->x;
            i32 close = k->match < end ? k->match : end;
            gal_extfn const *f = 0;
            for (i32 q = 0; X && q < X->nfns && !f; q++) if (gal_streq_(X->fns[q].name, k->s)) f = &X->fns[q];
            if (!f) return 0;
            gal_buf args = {0, 0, 0};
            if (!gal_varsubst_(c, V, inh, ts, i + 1, close, &args, depth + 1)) return 0;
            gal_str in = {args.data ? args.data : "", args.len}, out = {"", 0};
            if (!f->fn(f->ctx, in, c->t->arena, &out) || out.len < 0) return 0;
            gal_bputs_(c->t, b, S("/**/"));
            gal_bputs_(c->t, b, out);
            gal_bputs_(c->t, b, S("/**/"));
            if (b->len > GAL_MAX_VAR_LENGTH) return 0;
            i = close + 1;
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
        if (v->kind == GAL_V_NUM && v->num > 0 && gal_medium_(c->m) == 16) {
            // the absolute keywords, as browsers size them for a 16px medium
            static f32 const fac[] = {0.6f, 0.75f, 8.0f / 9, 1, 1.2f, 1.5f, 2, 3};
            static f32 const px[] = {9, 10, 13, 16, 18, 24, 32, 48};
            s->font_size = 16 * v->num;
            for (i32 q = 0; q < 8; q++) if (v->num > fac[q] - 0.001f && v->num < fac[q] + 0.001f) s->font_size = px[q];
        } else if (v->kind == GAL_V_NUM) s->font_size = v->num > 0 ? gal_medium_(c->m) * v->num : pf * -v->num;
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

// ---- registered custom properties ----

static void gal_outlen_(gal_out *o, gal_len const *l);
static void gal_outcolor_(gal_out *o, gal_color c);

// Compute a registered property's value text for its syntax; 0 when it
// does not match (the caller then uses the initial value).
static b32 gal_typedvalue_(gal_cc *c, gal_str syntax, gal_str text, gal_buf *out)
{
    gal_t *t = c->t;
    gal_str sx = gal_trim_(syntax);
    if (sx.len == 1 && sx.data[0] == '*') { gal_bputs_(t, out, gal_trim_(text)); return 1; }
    gal_ctoks *ts = gal_ctokenize_(t, text, 0);
    // alternatives separated by |
    iz a = 0;
    while (a <= sx.len) {
        iz e = a;
        while (e < sx.len && sx.data[e] != '|') e++;
        gal_str alt = gal_trim_((gal_str){sx.data + a, e - a});
        a = e + 1;
        i32 mult = 0;   // 1: space list, 2: comma list
        if (alt.len && alt.data[alt.len - 1] == '+') { mult = 1; alt.len--; }
        else if (alt.len && alt.data[alt.len - 1] == '#') { mult = 2; alt.len--; }
        gal_vp p;
        gal_zero_(&p, (iz)sizeof(p));
        p.t = t;
        p.cx = c->d->cx;
        p.ts = ts;
        p.end = ts->n - 1;
        gal_buf o = {0, 0, 0};
        b32 ok = 1, first = 1;
        while (ok && !gal_vdone_(&p)) {
            if (!first) {
                if (!mult) { ok = 0; break; }
                if (mult == 2) {
                    gal_ctok const *k = gal_vpeek_(&p);
                    if (!k || k->type != GAL_T_COMMA) { ok = 0; break; }
                    p.i++;
                    gal_bputs_(t, &o, S(", "));
                } else gal_bputc_(t, &o, ' ');
            }
            first = 0;
            gal_ctok const *k = gal_vpeek_(&p);
            if (gal_streq_(alt, S("<length>")) || gal_streq_(alt, S("<length-percentage>"))) {
                gal_sval v;
                b32 lp = alt.len > 8;
                if (!gal_plp_(&p, lp ? 0 : GAL_F_NOPCT, &v) || v.kind == GAL_V_KW) { ok = 0; break; }
                gal_len l = gal_cclen_(c, &v);
                gal_out tmp;
                char buf[64];
                tmp.buf = buf; tmp.cap = sizeof buf; tmp.len = 0;
                gal_outlen_(&tmp, &l);
                gal_bput_(t, &o, buf, tmp.len < (iz)sizeof buf ? tmp.len : (iz)sizeof buf);
            } else if (gal_streq_(alt, S("<number>")) || gal_streq_(alt, S("<integer>"))) {
                f64 v;
                if (!gal_pnum_(&p, 0, alt.len == 9, &v)) { ok = 0; break; }
                gal_bputnum_(t, &o, v, 6);
            } else if (gal_streq_(alt, S("<percentage>"))) {
                if (!k || k->type != GAL_T_PERCENTAGE) { ok = 0; break; }
                gal_bputnum_(t, &o, k->num, 6);
                gal_bputc_(t, &o, '%');
                p.i++;
            } else if (gal_streq_(alt, S("<color>"))) {
                gal_scolor sc;
                if (!gal_vcolor_(&p, &sc, c->dark)) { ok = 0; break; }
                gal_color col = gal_colorresolve_(&sc, c->s->color, c->dark);
                char buf[64];
                gal_out tmp;
                tmp.buf = buf; tmp.cap = sizeof buf; tmp.len = 0;
                gal_outcolor_(&tmp, col);
                gal_bput_(t, &o, buf, tmp.len < (iz)sizeof buf ? tmp.len : (iz)sizeof buf);
            } else if (gal_streq_(alt, S("<angle>")) || gal_streq_(alt, S("<time>")) || gal_streq_(alt, S("<resolution>"))) {
                i32 want = alt.data[1] == 'a' ? GAL_TY_ANGLE : alt.data[1] == 't' ? GAL_TY_TIME : GAL_TY_RES;
                f64 v;
                if (k && k->type == GAL_T_DIMENSION) {
                    i32 u = gal_unitfind_(k->s);
                    if (u < 0 || gal_units_[u].type != want) { ok = 0; break; }
                    v = gal_tocanon_(k->num, u, 0);
                    p.i++;
                } else if (k && k->type == GAL_T_FUNCTION && gal_isfuncname_math_(k->s)) {
                    gal_calc *cc = gal_calcparse_(&p, want, -1);
                    if (!cc) { ok = 0; break; }
                    v = gal_calceval_(cc, 0, 0);
                } else { ok = 0; break; }
                gal_bputnum_(t, &o, v, 6);
                gal_bputs_(t, &o, want == GAL_TY_ANGLE ? S("deg") : want == GAL_TY_TIME ? S("s") : S("dppx"));
            } else if (gal_streq_(alt, S("<custom-ident>"))) {
                if (!k || k->type != GAL_T_IDENT) { ok = 0; break; }
                gal_bputs_(t, &o, k->s);
                p.i++;
            } else if (gal_streq_(alt, S("<string>"))) {
                if (!k || k->type != GAL_T_STRING) { ok = 0; break; }
                gal_bputc_(t, &o, '"');
                gal_bputs_(t, &o, k->s);
                gal_bputc_(t, &o, '"');
                p.i++;
            } else if (gal_streq_(alt, S("<url>"))) {
                if (!k || k->type != GAL_T_URL) { ok = 0; break; }
                gal_bputs_(t, &o, S("url(\""));
                gal_bputs_(t, &o, k->s);
                gal_bputs_(t, &o, S("\")"));
                p.i++;
            } else if (alt.len && alt.data[0] != '<') {
                // a literal identifier
                if (!k || k->type != GAL_T_IDENT || !gal_streq_(k->s, alt)) { ok = 0; break; }
                gal_bputs_(t, &o, alt);
                p.i++;
            } else { ok = 0; break; }
        }
        if (ok && !first) { gal_bputs_(t, out, (gal_str){o.data, o.len}); return 1; }
        if (e >= sx.len) break;
    }
    return 0;
}
// ----------------------------------------------------------------------
// Style: sheets, the cascade, computing every element
// ----------------------------------------------------------------------

// The user-agent style sheet (HTML's rendering section, with the values
// Chromium uses where they differ). Physical properties throughout, as
// the logical ones map to them for horizontal-tb, ltr.
static char const *const gal_uacss_[] = {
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
    "textarea { white-space: pre-wrap }\n",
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
    "::marker { unicode-bidi: isolate; white-space: pre; text-transform: none }\n",
};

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
    gal_extprop *props; i32 nprops, cprops;   // @property rules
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
    i32 nest;            // CSS Nesting depth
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

static void gal_compsheet_(gal_comp *C, gal_sheetsrc const *src);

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
        if (p.v[q].kind != GAL_CN_DECL) continue;   // nested rules: below
        if (!gal_parsedecl_(C->t, C->cx, ts, &p.v[q], &o)) {
            gal_diag_(C->t, GAL_D_DECL, p.v[q].name, url, ts->t[p.v[q].pre > 0 ? p.v[q].pre - 1 : 0].pos);
        }
    }
    if (o.n) {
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
    // CSS Nesting: each nested rule becomes a small sheet of its own, its
    // selector relative to this one through :is() (& replaced, or
    // ":is(parent) " put before); nested @media and the like wrap the
    // parent's selector around their contents.
    if (C->nest >= GAL_MAX_CSS_DEPTH / 4) return;
    gal_str psel = gal_tokstext_(ts, n->pre, n->pre + n->npre);
    for (i32 q = 0; q < p.n; q++) {
        gal_cssnode const *k = &p.v[q];
        if (k->kind != GAL_CN_QUALIFIED && k->kind != GAL_CN_AT) continue;
        gal_buf b = {0, 0, 0};
        gal_str blk = gal_tokstext_(ts, k->blk, k->blk + k->nblk);
        if (k->kind == GAL_CN_QUALIFIED) {
            b32 amp = 0;
            for (i32 j = k->pre; j < k->pre + k->npre; j++) amp |= gal_vdelim_(&ts->t[j], '&');
            if (!amp) { gal_bputs_(C->t, &b, S(":is(")); gal_bputs_(C->t, &b, psel); gal_bputs_(C->t, &b, S(") ")); }
            for (i32 j = k->pre; j < k->pre + k->npre; j++) {
                gal_ctok const *tk = &ts->t[j];
                if (gal_vdelim_(tk, '&')) { gal_bputs_(C->t, &b, S(":is(")); gal_bputs_(C->t, &b, psel); gal_bputs_(C->t, &b, S(")")); }
                else gal_bput_(C->t, &b, ts->src.data + tk->pos, tk->len);
                // a comma starts another selector: it is relative too
                if (tk->type == GAL_T_COMMA && !amp) { gal_bputs_(C->t, &b, S(":is(")); gal_bputs_(C->t, &b, psel); gal_bputs_(C->t, &b, S(") ")); }
            }
            gal_bputs_(C->t, &b, S("{"));
            gal_bputs_(C->t, &b, blk);
            gal_bputs_(C->t, &b, S("}"));
        } else {
            if (!k->hasblock) continue;
            gal_bputc_(C->t, &b, '@');
            gal_bputs_(C->t, &b, k->name);
            gal_bputc_(C->t, &b, ' ');
            gal_bputs_(C->t, &b, gal_tokstext_(ts, k->pre, k->pre + k->npre));
            gal_bputs_(C->t, &b, S("{"));
            gal_bputs_(C->t, &b, psel);
            gal_bputs_(C->t, &b, S("{"));
            gal_bputs_(C->t, &b, blk);
            gal_bputs_(C->t, &b, S("}}"));
        }
        gal_sheetsrc in;
        gal_zero_(&in, (iz)sizeof(in));
        in.css.data = b.data ? b.data : "";
        in.css.len = b.len;
        in.url = url;
        in.origin = origin;
        in.cond = cond;
        in.layer = layer;
        in.depth = GAL_MAX_IMPORT_DEPTH;   // no @import from nested text
        C->nest++;
        gal_compsheet_(C, &in);
        C->nest--;
    }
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
        } else if (gal_strieq_(name, S("property"))) {
            // @property --name { syntax: "..."; inherits: true; initial-value: ... }
            importsok = 0;
            i32 i = pb;
            while (i < pe && ts->t[i].type == GAL_T_WS) i++;
            if (i >= pe || ts->t[i].type != GAL_T_IDENT || ts->t[i].s.len < 3 || ts->t[i].s.data[0] != '-' ||
                ts->t[i].s.data[1] != '-' || !n->hasblock) continue;
            gal_extprop pr;
            gal_zero_(&pr, (iz)sizeof(pr));
            pr.name = ts->t[i].s;
            pr.syntax = S("*");
            pr.inherits = -1;
            gal_cpar q;
            gal_zero_(&q, (iz)sizeof(q));
            q.t = t;
            q.ts = ts;
            gal_cparse_(&q, n->blk, n->blk + n->nblk, GAL_CP_DECLS);
            b32 hasinit = 0;
            for (i32 k = 0; k < q.n; k++) {
                gal_cssnode *dn = &q.v[k];
                if (dn->kind != GAL_CN_DECL) continue;
                i32 a = dn->pre, e = dn->pre + dn->npre;
                while (a < e && ts->t[a].type == GAL_T_WS) a++;
                while (e > a && ts->t[e-1].type == GAL_T_WS) e--;
                if (gal_strieq_(dn->name, S("syntax")) && a < e && ts->t[a].type == GAL_T_STRING) pr.syntax = ts->t[a].s;
                else if (gal_strieq_(dn->name, S("inherits")) && a < e) pr.inherits = gal_vident_(&ts->t[a], "true");
                else if (gal_strieq_(dn->name, S("initial-value"))) { pr.initial = gal_tokstext_(ts, a, e); hasinit = 1; }
            }
            // required descriptors (initial-value only for "*")
            if (pr.inherits < 0 || (!hasinit && !(pr.syntax.len == 1 && pr.syntax.data[0] == '*'))) continue;
            *PUSH(t, C->R->props, C->R->nprops, C->R->cprops) = pr;
            continue;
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

// gal_compsheet_ as a job (for tools that compile one sheet).
typedef struct { gal_comp *C; gal_sheetsrc *s; } gal_compsheetarg;
static void gal_compsheet_job_(void *arg)
{
    gal_compsheetarg *a = (gal_compsheetarg *)arg;
    gal_compsheet_(a->C, a->s);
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
    gal_decl **hint; i32 *nhint;      // presentational hints by element
    gal_cstyle init;
    gal_cstyle const **pseudo;        // nelems * GAL_PSEUDO_COUNT
    gal_customs const **customs;      // by element (also in the style)
    gal_media media;
    b32 dark;
    gal_extprop *props; i32 nprops, cprops;   // registered custom properties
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
    gal_nthcache nth;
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
                         gal_decl const *sa, i32 nsa, gal_decl const *hn, i32 nhn)
{
    for (i32 q = 0; q < GAL_P_COUNT; q++) { W->win[q] = 0; W->prev[q] = 0; W->wlev[q] = 0; }
    W->ncust = 0;
    for (i32 k = 0; k < n; k++) {
        if (m[k].pseudo != pseudo) continue;
        gal_decl const *dv;
        i32 nd;
        u8 origin;
        if (m[k].rule == -2) { dv = hn; nd = nhn; origin = GAL_ORIGIN_AUTHOR; }
        else if (m[k].rule < 0) { dv = sa; nd = nsa; origin = GAL_ORIGIN_AUTHOR; }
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

// Registered custom properties: typed values, initial values when unset
// or invalid, no inheritance unless registered so.
static void gal_registered_(gal_cc *c, gal_cvars *V, gal_sstate *st, b32 root)
{
    gal_t *t = c->t;
    gal_customs const *cur = c->s->customs, *par = root ? 0 : c->parent->customs;
    i32 n0 = cur ? cur->n : 0;
    gal_str *names = NEW(t, n0 + st->nprops, gal_str), *vals = NEW(t, n0 + st->nprops, gal_str);
    i32 cnt = 0;
    for (i32 q = 0; q < n0; q++) {
        b32 reg = 0;
        for (i32 r = 0; r < st->nprops && !reg; r++) reg = gal_streq_(st->props[r].name, cur->names[q]);
        if (reg) continue;
        names[cnt] = cur->names[q];
        vals[cnt] = cur->values[q];
        cnt++;
    }
    for (i32 r = 0; r < st->nprops; r++) {
        gal_extprop const *P = &st->props[r];
        // declared on this element?
        b32 own = 0;
        gal_str text = {0, 0};
        for (i32 q = 0; q < V->n; q++) {
            if (!gal_streq_(V->names[q], P->name)) continue;
            if (V->state[q] == 2 && V->decl[q]->wide != GAL_W_INITIAL) { own = 1; text = V->out[q]; }
            else if (V->decl[q]->wide == GAL_W_INHERIT) { own = 0; text.data = 0; }
            break;
        }
        gal_buf b = {0, 0, 0};
        b32 have = 0;
        if (own) have = gal_typedvalue_(c, P->syntax, text, &b);
        if (!have && !own && P->inherits && par) {
            b32 f;
            gal_str pv = gal_customlookup_(par, P->name, &f);
            if (f) { gal_bputs_(t, &b, pv); have = 1; }
        }
        if (!have && P->initial.len) have = gal_typedvalue_(c, P->syntax, P->initial, &b);
        if (!have) continue;
        names[cnt] = P->name;
        vals[cnt].data = b.data ? b.data : "";
        vals[cnt].len = b.len;
        cnt++;
    }
    gal_sortstr_(names, vals, cnt);
    gal_customs *cs = NEW(t, 1, gal_customs);
    cs->n = cnt;
    cs->names = names;
    cs->values = vals;
    c->s->customs = cs;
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
    // registered custom properties compute now (em needs the font), and
    // later var()s see their typed values
    if (st->nprops) {
        gal_registered_(&c, &V, st, root);
        for (i32 q = 0; q < V.n; q++) {
            b32 f;
            gal_str tv = gal_customlookup_(s->customs, V.names[q], &f);
            if (f) { V.out[q] = tv; V.state[q] = 2; }
        }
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
    W->nth.t = &W->t;
    mc.nth = &W->nth;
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
    // presentational hints: author, before every author rule
    gal_decl const *hn = st->hint ? st->hint[e] : 0;
    i32 nhn = st->nhint ? st->nhint[e] : 0;
    if (nhn) {
        if (nm + 2 > W->cm) {
            i32 nc = W->cm ? W->cm * 2 : 64;
            gal_match *a = NEWRAW(&W->t, nc, gal_match), *b2 = NEWRAW(&W->t, nc, gal_match);
            gal_cpy_(a, W->m, (iz)nm * (iz)sizeof(gal_match));
            W->m = a;
            W->tmp = b2;
            W->cm = nc;
        }
        gal_match *mt = &W->m[nm++];
        u64 lr = (u64)RS->maxrank;
        mt->key = (u64)2 << 61 | (lr > 0xfff ? 0xfff : lr) << 49;
        mt->rule = -2;
        mt->imp = 0;
        mt->pseudo = 0;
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
    gal_cascade_(W, RS, W->m, nm, 0, sa, nsa, hn, nhn);
    gal_cstyle *s = &d->styles[e];
    gal_cstyle const *parent = gal_parentstyle_(d, st, e);
    b32 root = ei->parent < 0;
    i32 pdisp = root ? GAL_DISPLAY_BLOCK : parent->display;
    gal_computeone_(J, W, e, s, parent, root, pdisp, 0);
    struct gal_ctxx *XX = d->cx->x;
    for (i32 q = 0; XX && q < XX->nhooks; q++) XX->hooks[q].fn(XX->hooks[q].ctx, d, d->elems[e], 0, s);
    // pseudo-elements: ::before and ::after with content, ::marker on
    // list items, ::placeholder when styled
    b32 listitem = s->display == GAL_DISPLAY_LIST_ITEM || s->display == GAL_DISPLAY_INLINE_LIST_ITEM;
    for (i32 pk = GAL_PSEUDO_BEFORE; pk < GAL_PSEUDO_COUNT; pk++) {
        b32 want = (pseudos >> pk & 1) || (pk == GAL_PSEUDO_MARKER && listitem);
        if (!want || s->display == GAL_DISPLAY_NONE) continue;
        if (pk == GAL_PSEUDO_MARKER && !listitem) continue;
        gal_cascade_(W, RS, W->m, nm, pk, 0, 0, 0, 0);
        gal_cstyle *ps = NEW(&W->t, 1, gal_cstyle);
        gal_computeone_(J, W, e, ps, s, 0, s->display, 1);
        for (i32 q = 0; XX && q < XX->nhooks; q++) XX->hooks[q].fn(XX->hooks[q].ctx, d, d->elems[e], pk, ps);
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
    // the sheet is kept in pieces (C99 compilers need only accept string
    // literals up to 4095 bytes)
    gal_buf ua = {0, 0, 0};
    for (i32 q = 0; q < countof(gal_uacss_); q++) {
        iz n = 0;
        while (gal_uacss_[q][n]) n++;
        gal_bput_(j->t, &ua, gal_uacss_[q], n);
    }
    src.css.data = ua.data;
    src.css.len = ua.len;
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

// ---- presentational hints ----

// HTML attributes that style (the rendering section's presentational
// hints), as CSS text for one element; empty when none apply.
static void gal_hintlen_(gal_t *t, gal_buf *b, char const *prop, gal_str v, b32 pctok)
{
    v = gal_trim_(v);
    iz i = 0;
    while (i < v.len && (gal_isdigit_((u8)v.data[i]) || v.data[i] == '.')) i++;
    if (!i) return;
    iz n = 0;
    while (prop[n]) n++;
    gal_bput_(t, b, prop, n);
    gal_bputc_(t, b, ':');
    gal_bput_(t, b, v.data, i);
    if (i < v.len && v.data[i] == '%' && pctok) gal_bputc_(t, b, '%');
    else if (i < v.len && v.data[i] == '%') return;
    else gal_bputs_(t, b, S("px"));
    gal_bputc_(t, b, ';');
}

static void gal_hintcolor_(gal_t *t, gal_buf *b, char const *prop, gal_str v)
{
    v = gal_trim_(v);
    if (!v.len) return;
    iz n = 0;
    while (prop[n]) n++;
    gal_bput_(t, b, prop, n);
    gal_bputc_(t, b, ':');
    // legacy colors: "#rrggbb", "rrggbb" or a name
    b32 hex = v.len == 6 || v.len == 3;
    for (iz i = 0; i < v.len && hex; i++) hex = gal_ishex_((u8)v.data[i]);
    if (hex) gal_bputc_(t, b, '#');
    for (iz i = 0; i < v.len; i++) if (v.data[i] != ';' && v.data[i] != '}' && v.data[i] != '{') gal_bputc_(t, b, v.data[i]);
    gal_bputc_(t, b, ';');
}

static void gal_hintalign_(gal_t *t, gal_buf *b, gal_str v, b32 block)
{
    v = gal_trim_(v);
    if (gal_strieq_(v, S("left"))) gal_bputs_(t, b, block ? S("text-align:-webkit-left;") : S("text-align:left;"));
    else if (gal_strieq_(v, S("right"))) gal_bputs_(t, b, block ? S("text-align:-webkit-right;") : S("text-align:right;"));
    else if (gal_strieq_(v, S("center")) || gal_strieq_(v, S("middle"))) gal_bputs_(t, b, block ? S("text-align:-webkit-center;") : S("text-align:center;"));
    else if (gal_strieq_(v, S("justify"))) gal_bputs_(t, b, S("text-align:justify;"));
}

static gal_str gal_hints_(gal_t *t, gal_doc *d, i32 node)
{
    gal_node const *n = &d->nodes[node];
    gal_buf b = {0, 0, 0};
    if (n->ns != GAL_NS_HTML || !n->nattr) { gal_str none = {0, 0}; return none; }
    gal_atom a = n->name;
    gal_str v;
    // sizes of embedded content
    if (a == GAL_A_img || a == GAL_A_video || a == GAL_A_canvas || a == GAL_A_iframe || a == GAL_A_embed ||
        a == GAL_A_object || a == GAL_A_table || a == GAL_A_td || a == GAL_A_th || a == GAL_A_col ||
        a == GAL_A_hr || (a == GAL_A_input && gal_strieq_(gal_attr_get(d, node, GAL_A_type), S("image")))) {
        if ((v = gal_attr_get(d, node, GAL_A_width)).data) gal_hintlen_(t, &b, "width", v, 1);
        if (a != GAL_A_hr && a != GAL_A_col && (v = gal_attr_get(d, node, GAL_A_height)).data) gal_hintlen_(t, &b, "height", v, 1);
    }
    if (a == GAL_A_tr && (v = gal_attr_get(d, node, GAL_A_height)).data) gal_hintlen_(t, &b, "height", v, 1);
    if (a == GAL_A_img || a == GAL_A_object || a == GAL_A_iframe) {
        if ((v = gal_attr_get(d, node, GAL_A_hspace)).data) { gal_hintlen_(t, &b, "margin-left", v, 0); gal_hintlen_(t, &b, "margin-right", v, 0); }
        if ((v = gal_attr_get(d, node, GAL_A_vspace)).data) { gal_hintlen_(t, &b, "margin-top", v, 0); gal_hintlen_(t, &b, "margin-bottom", v, 0); }
        if ((v = gal_attr_get(d, node, GAL_A_align)).data) {
            if (gal_strieq_(v, S("left"))) gal_bputs_(t, &b, S("float:left;"));
            else if (gal_strieq_(v, S("right"))) gal_bputs_(t, &b, S("float:right;"));
            else if (gal_strieq_(v, S("middle"))) gal_bputs_(t, &b, S("vertical-align:middle;"));
            else if (gal_strieq_(v, S("top"))) gal_bputs_(t, &b, S("vertical-align:top;"));
            else if (gal_strieq_(v, S("bottom"))) gal_bputs_(t, &b, S("vertical-align:bottom;"));
        }
        if (a == GAL_A_img && (v = gal_attr_get(d, node, GAL_A_border)).data) {
            gal_hintlen_(t, &b, "border-width", v, 0);
            gal_bputs_(t, &b, S("border-style:solid;"));
        }
    }
    // tables
    if (a == GAL_A_table) {
        if ((v = gal_attr_get(d, node, GAL_A_cellspacing)).data) gal_hintlen_(t, &b, "border-spacing", v, 0);
        if ((v = gal_attr_get(d, node, GAL_A_border)).data) {
            gal_str tv = gal_trim_(v);
            if (!tv.len) tv = S("1");
            gal_hintlen_(t, &b, "border-width", tv, 0);
            gal_bputs_(t, &b, S("border-style:outset;"));
        }
        if ((v = gal_attr_get(d, node, GAL_A_align)).data) {
            if (gal_strieq_(v, S("center"))) gal_bputs_(t, &b, S("margin-left:auto;margin-right:auto;"));
            else if (gal_strieq_(v, S("left"))) gal_bputs_(t, &b, S("float:left;"));
            else if (gal_strieq_(v, S("right"))) gal_bputs_(t, &b, S("float:right;"));
        }
    }
    if (a == GAL_A_td || a == GAL_A_th) {
        // the table's cellpadding and border
        i32 tb = n->parent;
        while (tb && !(d->nodes[tb].type == GAL_ELEMENT && d->nodes[tb].name == GAL_A_table)) tb = d->nodes[tb].parent;
        if (tb) {
            if ((v = gal_attr_get(d, tb, GAL_A_cellpadding)).data) gal_hintlen_(t, &b, "padding", v, 1);
            gal_str bv = gal_attr_get(d, tb, GAL_A_border);
            if (bv.data && !(gal_trim_(bv).len == 1 && gal_trim_(bv).data[0] == '0')) gal_bputs_(t, &b, S("border:1px inset;"));
        }
        if (gal_attr_get(d, node, GAL_A_nowrap).data) gal_bputs_(t, &b, S("white-space:nowrap;"));
    }
    if (a == GAL_A_td || a == GAL_A_th || a == GAL_A_tr || a == GAL_A_tbody || a == GAL_A_thead || a == GAL_A_tfoot) {
        if ((v = gal_attr_get(d, node, GAL_A_align)).data) gal_hintalign_(t, &b, v, 0);
        if ((v = gal_attr_get(d, node, GAL_A_valign)).data) {
            v = gal_trim_(v);
            if (gal_strieq_(v, S("top")) || gal_strieq_(v, S("middle")) || gal_strieq_(v, S("bottom")) || gal_strieq_(v, S("baseline"))) {
                gal_bputs_(t, &b, S("vertical-align:"));
                gal_bputs_(t, &b, v);
                gal_bputc_(t, &b, ';');
            }
        }
    }
    if (a == GAL_A_body || a == GAL_A_table || a == GAL_A_td || a == GAL_A_th || a == GAL_A_tr ||
        a == GAL_A_tbody || a == GAL_A_thead || a == GAL_A_tfoot) {
        if ((v = gal_attr_get(d, node, GAL_A_bgcolor)).data) gal_hintcolor_(t, &b, "background-color", v);
    }
    if (a == GAL_A_body) {
        if ((v = gal_attr_get(d, node, GAL_A_text)).data) gal_hintcolor_(t, &b, "color", v);
        if ((v = gal_attr_get(d, node, GAL_A_marginwidth)).data) { gal_hintlen_(t, &b, "margin-left", v, 0); gal_hintlen_(t, &b, "margin-right", v, 0); }
        if ((v = gal_attr_get(d, node, GAL_A_marginheight)).data) { gal_hintlen_(t, &b, "margin-top", v, 0); gal_hintlen_(t, &b, "margin-bottom", v, 0); }
    }
    if (a == GAL_A_div || a == GAL_A_p || a == GAL_A_h1 || a == GAL_A_h2 || a == GAL_A_h3 || a == GAL_A_h4 ||
        a == GAL_A_h5 || a == GAL_A_h6 || a == GAL_A_caption || a == GAL_A_legend) {
        if ((v = gal_attr_get(d, node, GAL_A_align)).data) gal_hintalign_(t, &b, v, a == GAL_A_div);
    }
    if (a == GAL_A_font) {
        if ((v = gal_attr_get(d, node, GAL_A_color)).data) gal_hintcolor_(t, &b, "color", v);
        if ((v = gal_attr_get(d, node, GAL_A_face)).data) {
            gal_bputs_(t, &b, S("font-family:"));
            for (iz i = 0; i < v.len; i++) if (v.data[i] != ';' && v.data[i] != '{' && v.data[i] != '}') gal_bputc_(t, &b, v.data[i]);
            gal_bputc_(t, &b, ';');
        }
        if ((v = gal_trim_(gal_attr_get(d, node, GAL_A_size))).len) {
            // legacy font sizes 1..7, absolute or relative to 3
            i32 rel = v.data[0] == '+' ? 1 : v.data[0] == '-' ? -1 : 0;
            i32 k = 0;
            for (iz i = rel ? 1 : 0; i < v.len && gal_isdigit_((u8)v.data[i]); i++) k = k * 10 + (v.data[i] - '0');
            if (rel) k = 3 + rel * k;
            if (k < 1) k = 1;
            if (k > 7) k = 7;
            static char const *const kw[] = {"x-small", "small", "medium", "large", "x-large", "xx-large", "xxx-large"};
            gal_bputs_(t, &b, S("font-size:"));
            iz l = 0;
            while (kw[k - 1][l]) l++;
            gal_bput_(t, &b, kw[k - 1], l);
            gal_bputc_(t, &b, ';');
        }
    }
    if (a == GAL_A_hr) {
        if ((v = gal_attr_get(d, node, GAL_A_size)).data) gal_hintlen_(t, &b, "height", v, 0);
        if (gal_attr_get(d, node, GAL_A_noshade).data) gal_bputs_(t, &b, S("border-style:solid;background-color:gray;"));
        if ((v = gal_attr_get(d, node, GAL_A_align)).data) {
            if (gal_strieq_(v, S("left"))) gal_bputs_(t, &b, S("margin-left:0;margin-right:auto;"));
            else if (gal_strieq_(v, S("right"))) gal_bputs_(t, &b, S("margin-left:auto;margin-right:0;"));
        }
        if ((v = gal_attr_get(d, node, GAL_A_color)).data) gal_hintcolor_(t, &b, "color", v);
    }
    if (a == GAL_A_ol || a == GAL_A_ul || a == GAL_A_li) {
        if ((v = gal_trim_(gal_attr_get(d, node, GAL_A_type))).len) {
            char const *ty = 0;
            if (v.len == 1) {
                switch (v.data[0]) {
                case '1': ty = "decimal"; break;
                case 'a': ty = "lower-alpha"; break;
                case 'A': ty = "upper-alpha"; break;
                case 'i': ty = "lower-roman"; break;
                case 'I': ty = "upper-roman"; break;
                }
            } else if (gal_strieq_(v, S("disc"))) ty = "disc";
            else if (gal_strieq_(v, S("circle"))) ty = "circle";
            else if (gal_strieq_(v, S("square"))) ty = "square";
            if (ty) {
                gal_bputs_(t, &b, S("list-style-type:"));
                iz l = 0;
                while (ty[l]) l++;
                gal_bput_(t, &b, ty, l);
                gal_bputc_(t, &b, ';');
            }
        }
    }
    gal_str r = {b.data, b.len};
    return r;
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
    (void)gal_compsheet_job_;   // (for tools that compile one sheet)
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

    // presentational hints
    st->hint = NEW(t, d->nelems + 1, gal_decl *);
    st->nhint = NEW(t, d->nelems + 1, i32);
    for (i32 e = 0; e < d->nelems; e++) {
        gal_str hv = gal_hints_(t, d, d->elems[e]);
        if (!hv.len) continue;
        gal_ctoks *ts = gal_ctokenize_(t, hv, 0);
        gal_cpar p;
        gal_zero_(&p, (iz)sizeof(p));
        p.t = t;
        p.ts = ts;
        gal_cparse_(&p, 0, ts->n - 1, GAL_CP_DECLS);
        gal_declv o = {0, 0, 0};
        for (i32 q = 0; q < p.n; q++) if (p.v[q].kind == GAL_CN_DECL) gal_parsedecl_(t, cx, ts, &p.v[q], &o);
        st->hint[e] = o.v;
        st->nhint[e] = o.n;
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
    // :has() with simple arguments, once for the document (the UA sheet
    // has none, and its selectors are shared between documents)
    for (i32 s0 = 1; s0 < st->nsets; s0++) gal_hasprecompute_(t, d, st->E, &st->sets[s0]->S);
    // registered custom properties: the context's, then @property rules
    // (a later registration of the same name is ignored, as CSS does)
    {
        struct gal_ctxx *XX = cx->x;
        for (i32 s0 = -1; s0 < st->nsets; s0++) {
            gal_extprop const *v = s0 < 0 ? (XX ? XX->props : 0) : st->sets[s0]->props;
            i32 nv = s0 < 0 ? (XX ? XX->nprops : 0) : st->sets[s0]->nprops;
            for (i32 q = 0; q < nv; q++) {
                b32 dup = 0;
                for (i32 r = 0; r < st->nprops && !dup; r++) dup = gal_streq_(st->props[r].name, v[q].name);
                if (!dup) *PUSH(t, st->props, st->nprops, st->cprops) = v[q];
            }
        }
    }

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

// ---- dumping computed values ----

static void gal_outnum_(gal_out *o, f64 v)
{
    char tmp[64];
    i32 n = 0;
    if (v < 0) { tmp[n++] = '-'; v = -v; }
    u64 w = (u64)(v * 1000 + 0.5);
    u64 ip = w / 1000, fp = w % 1000;
    if (n && !w) n = 0;
    char rev[24];
    i32 r = 0;
    do { rev[r++] = (char)('0' + ip % 10); ip /= 10; } while (ip);
    while (r) tmp[n++] = rev[--r];
    if (fp) {
        tmp[n++] = '.';
        tmp[n++] = (char)('0' + fp / 100);
        tmp[n++] = (char)('0' + fp / 10 % 10);
        tmp[n++] = (char)('0' + fp % 10);
        while (tmp[n-1] == '0') n--;
    }
    gal_out_(o, tmp, n);
}

static void gal_outlen_(gal_out *o, gal_len const *l)
{
    switch (l->kind) {
    case GAL_L_AUTO: gal_outz_(o, "auto"); return;
    case GAL_L_NONE: gal_outz_(o, "none"); return;
    case GAL_L_NORMAL: gal_outz_(o, "normal"); return;
    case GAL_L_MIN_CONTENT: gal_outz_(o, "min-content"); return;
    case GAL_L_MAX_CONTENT: gal_outz_(o, "max-content"); return;
    case GAL_L_CONTENT: gal_outz_(o, "content"); return;
    case GAL_L_STRETCH: gal_outz_(o, "stretch"); return;
    case GAL_L_FR: gal_outnum_(o, l->px); gal_outz_(o, "fr"); return;
    case GAL_L_CALC: gal_outz_(o, "calc(...)"); return;
    case GAL_L_FIT_CONTENT:
        if (!l->hasarg) { gal_outz_(o, "fit-content"); return; }
        gal_outz_(o, "fit-content(");
        break;
    }
    if (l->haspct && l->px != 0) {
        gal_outz_(o, "calc(");
        gal_outnum_(o, l->pct);
        gal_outz_(o, "% + ");
        gal_outnum_(o, l->px);
        gal_outz_(o, "px)");
    } else if (l->haspct) {
        gal_outnum_(o, l->pct);
        gal_outz_(o, "%");
    } else {
        gal_outnum_(o, l->px);
        gal_outz_(o, "px");
    }
    if (l->kind == GAL_L_FIT_CONTENT) gal_outz_(o, ")");
}

static void gal_outcolor_(gal_out *o, gal_color c)
{
    b32 a = c.a < 1;
    gal_outz_(o, a ? "rgba(" : "rgb(");
    f32 v[3] = {c.r, c.g, c.b};
    for (i32 q = 0; q < 3; q++) {
        if (q) gal_outz_(o, ", ");
        f64 x = v[q] * 255;
        gal_outnum_(o, (f64)(i64)(x + (x < 0 ? -0.5 : 0.5)));
    }
    if (a) { gal_outz_(o, ", "); gal_outnum_(o, c.a); }
    gal_outz_(o, ")");
}

static void gal_outkw_(gal_out *o, i32 set, i32 v)
{
    if (v >= 0 && v < gal_kwsets_[set].n) gal_outs_(o, gal_kwsets_[set].s[v]);
    else gal_outnum_(o, v);
}

static void gal_outtracks_(gal_doc *d, gal_out *o, gal_tracks const *T)
{
    if (T->subgrid) { gal_outz_(o, "subgrid"); return; }
    if (!T->n) { gal_outz_(o, "none"); return; }
    for (i32 q = 0; q < T->n; q++) {
        if (q) gal_outz_(o, " ");
        if (q == T->rep) gal_outz_(o, T->autorep == 1 ? "repeat(auto-fill, " : "repeat(auto-fit, ");
        if (T->maxnames && T->nnames[q]) {
            gal_outz_(o, "[");
            for (i32 k = 0; k < T->nnames[q]; k++) {
                if (k) gal_outz_(o, " ");
                gal_outs_(o, gal_atom_name(d, T->names[q * T->maxnames + k]));
            }
            gal_outz_(o, "] ");
        }
        gal_track const *t = &T->t[q];
        b32 same = t->min.kind == t->max.kind && t->min.px == t->max.px && t->min.pct == t->max.pct;
        if (t->max.kind == GAL_L_FR && t->min.kind == GAL_L_AUTO) gal_outlen_(o, &t->max);
        else if (same) gal_outlen_(o, &t->min);
        else if (t->max.kind == GAL_L_FIT_CONTENT) gal_outlen_(o, &t->max);
        else {
            gal_outz_(o, "minmax(");
            gal_outlen_(o, &t->min);
            gal_outz_(o, ", ");
            gal_outlen_(o, &t->max);
            gal_outz_(o, ")");
        }
        if (q == T->rep + T->nrep - 1 && T->rep >= 0) gal_outz_(o, ")");
    }
}

// One property's computed value as CSS text.
static void gal_outprop_(gal_doc *d, gal_out *o, gal_cstyle const *s, i32 p)
{
    gal_propdef const *pd = &gal_props_[p];
    char const *f = (char const *)s + pd->off;
    switch (pd->type) {
    case GAL_PT_KW: gal_outkw_(o, pd->arg, *(u8 const *)f); break;
    case GAL_PT_DISPLAY: {
        i32 v = *(u8 const *)f;
        if (v >= GAL_DISPLAY_CUSTOM && d->cx->x && v - GAL_DISPLAY_CUSTOM < d->cx->x->ndisp) gal_outs_(o, d->cx->x->disp[v - GAL_DISPLAY_CUSTOM].name);
        else gal_outkw_(o, GAL_KS_DISPLAY, v);
        break;
    }
    case GAL_PT_ALIGN: {
        i32 v = *(u8 const *)f;
        if (v & GAL_ALIGN_SAFE) gal_outz_(o, "safe ");
        if (v & GAL_ALIGN_UNSAFE) gal_outz_(o, "unsafe ");
        if (v & GAL_ALIGN_LEGACYF) gal_outz_(o, "legacy ");
        gal_outkw_(o, GAL_KS_ALIGN, v & 0x1f);
        break;
    }
    case GAL_PT_LP: gal_outlen_(o, (gal_len const *)f); break;
    case GAL_PT_BWIDTH: case GAL_PT_SPACING: case GAL_PT_RADIUS:
        gal_outnum_(o, *(f32 const *)f); gal_outz_(o, "px"); break;
    case GAL_PT_COLOR: gal_outcolor_(o, *(gal_color const *)f); break;
    case GAL_PT_NUM: gal_outnum_(o, *(f32 const *)f); break;
    case GAL_PT_INT: gal_outnum_(o, *(i32 const *)f); break;
    case GAL_PT_ZINDEX: if (s->z_auto) gal_outz_(o, "auto"); else gal_outnum_(o, s->z_index); break;
    case GAL_PT_OPACITY: gal_outnum_(o, s->opacity); break;
    case GAL_PT_ASPECT:
        if (s->aspect_auto && s->aspect_ratio <= 0) gal_outz_(o, "auto");
        else { if (s->aspect_auto) gal_outz_(o, "auto "); gal_outnum_(o, s->aspect_ratio); gal_outz_(o, " / 1"); }
        break;
    case GAL_PT_FFAMILY:
        for (i32 q = 0; q < s->nfont_family; q++) { if (q) gal_outz_(o, ", "); gal_outs_(o, s->font_family[q]); }
        break;
    case GAL_PT_FSIZE: gal_outnum_(o, s->font_size); gal_outz_(o, "px"); break;
    case GAL_PT_FWEIGHT: gal_outnum_(o, s->font_weight); break;
    case GAL_PT_FSTYLE: gal_outkw_(o, GAL_KS_FONTSTYLE, s->font_style); break;
    case GAL_PT_FSTRETCH: gal_outnum_(o, s->font_stretch); gal_outz_(o, "%"); break;
    case GAL_PT_LHEIGHT:
        if (s->line_height_isnum) gal_outnum_(o, s->line_height_num);
        else gal_outlen_(o, &s->line_height);
        break;
    case GAL_PT_VALIGN:
        if (s->vertical_align == GAL_VALIGN_LENGTH) gal_outlen_(o, &s->vertical_align_len);
        else gal_outkw_(o, GAL_KS_VALIGN, s->vertical_align);
        break;
    case GAL_PT_TABSIZE: gal_outnum_(o, s->tab_size); if (!s->tab_size_isnum) gal_outz_(o, "px"); break;
    case GAL_PT_LISTTYPE:
        if (s->list_style_type_isstr) { gal_outz_(o, "\""); gal_outs_(o, s->list_style_type); gal_outz_(o, "\""); }
        else gal_outs_(o, s->list_style_type);
        break;
    case GAL_PT_IMAGE:
        if (!s->list_style_image.len) gal_outz_(o, "none");
        else { gal_outz_(o, "url(\""); gal_outs_(o, s->list_style_image); gal_outz_(o, "\")"); }
        break;
    case GAL_PT_CONTENT:
        if (s->content_kind == GAL_CONTENT_NORMAL) { gal_outz_(o, "normal"); break; }
        if (s->content_kind == GAL_CONTENT_NONE) { gal_outz_(o, "none"); break; }
        for (i32 q = 0; q < s->ncontent; q++) {
            gal_content const *c = &s->content[q];
            if (q) gal_outz_(o, " ");
            switch (c->kind) {
            case GAL_CONTENT_STRING: gal_outz_(o, "\""); gal_outs_(o, c->s); gal_outz_(o, "\""); break;
            case GAL_CONTENT_ATTR: gal_outz_(o, "attr("); gal_outs_(o, c->s); gal_outz_(o, ")"); break;
            case GAL_CONTENT_COUNTER: gal_outz_(o, "counter("); gal_outs_(o, c->s); gal_outz_(o, ")"); break;
            case GAL_CONTENT_COUNTERS: gal_outz_(o, "counters("); gal_outs_(o, c->s); gal_outz_(o, ")"); break;
            case GAL_CONTENT_OPEN_QUOTE: gal_outz_(o, "open-quote"); break;
            case GAL_CONTENT_CLOSE_QUOTE: gal_outz_(o, "close-quote"); break;
            case GAL_CONTENT_NO_OPEN_QUOTE: gal_outz_(o, "no-open-quote"); break;
            case GAL_CONTENT_NO_CLOSE_QUOTE: gal_outz_(o, "no-close-quote"); break;
            case GAL_CONTENT_URL: gal_outz_(o, "url(\""); gal_outs_(o, c->s); gal_outz_(o, "\")"); break;
            }
        }
        break;
    case GAL_PT_COUNTERS: {
        gal_counter const *v = p == GAL_P_COUNTER_RESET ? s->counter_reset : p == GAL_P_COUNTER_INCREMENT ? s->counter_increment : s->counter_set;
        i32 n = p == GAL_P_COUNTER_RESET ? s->ncounter_reset : p == GAL_P_COUNTER_INCREMENT ? s->ncounter_increment : s->ncounter_set;
        if (!n) gal_outz_(o, "none");
        for (i32 q = 0; q < n; q++) {
            if (q) gal_outz_(o, " ");
            if (v[q].reversed) gal_outz_(o, "reversed(");
            gal_outs_(o, v[q].name);
            if (v[q].reversed) gal_outz_(o, ")");
            gal_outz_(o, " ");
            gal_outnum_(o, v[q].value);
        }
        break;
    }
    case GAL_PT_QUOTES:
        if (s->nquotes < 0) gal_outz_(o, "auto");
        else if (!s->nquotes) gal_outz_(o, "none");
        for (i32 q = 0; q < s->nquotes; q++) { if (q) gal_outz_(o, " "); gal_outz_(o, "\""); gal_outs_(o, s->quotes[q]); gal_outz_(o, "\""); }
        break;
    case GAL_PT_TRACKS: gal_outtracks_(d, o, (gal_tracks const *)f); break;
    case GAL_PT_AREAS:
        if (!s->ngrid_areas) { gal_outz_(o, "none"); break; }
        for (i32 q = 0; q < s->ngrid_areas; q++) {
            gal_area const *a = &s->grid_areas[q];
            if (q) gal_outz_(o, ", ");
            gal_outs_(o, gal_atom_name(d, a->name));
            gal_outz_(o, " ");
            gal_outnum_(o, a->row0); gal_outz_(o, "/"); gal_outnum_(o, a->col0); gal_outz_(o, "/");
            gal_outnum_(o, a->row1); gal_outz_(o, "/"); gal_outnum_(o, a->col1);
        }
        break;
    case GAL_PT_GRIDFLOW: gal_outkw_(o, GAL_KS_GRIDFLOW, s->grid_auto_flow); break;
    case GAL_PT_GRIDLINE: {
        gal_gridline const *g = (gal_gridline const *)f;
        if (g->kind == GAL_GRIDLINE_AUTO) { gal_outz_(o, "auto"); break; }
        if (g->kind == GAL_GRIDLINE_SPAN) gal_outz_(o, "span ");
        if (g->n) gal_outnum_(o, g->n);
        if (g->name) {
            if (g->n) gal_outz_(o, " ");
            if (g->name > 0) gal_outs_(o, gal_atom_name(d, g->name)); else gal_outz_(o, "?");
        }
        break;
    }
    case GAL_PT_BSPACING:
        gal_outnum_(o, s->border_spacing[0]); gal_outz_(o, "px ");
        gal_outnum_(o, s->border_spacing[1]); gal_outz_(o, "px");
        break;
    }
}

ptrdiff_t gal_dump_style(gal_doc *d, int32_t node, int32_t all, char *buf, ptrdiff_t cap)
{
    gal_out o = {buf, cap < 0 ? 0 : cap, 0};
    gal_cstyle const *s = gal_style_of(d, node);
    if (!s) return 0;
    gal_sstate *st = d->x->style;
    for (i32 p = 0; p < GAL_P_COUNT; p++) {
        gal_propdef const *pd = &gal_props_[p];
        if (!all) {
            // differs from the initial value? (border widths: initially
            // zero, as border styles are none)
            gal_cstyle init = st->init;
            for (i32 q = 0; q < 4; q++) init.border_width[q] = 0;
            char const *a = (char const *)s + pd->off, *b = (char const *)&init + pd->off;
            b32 same = 1;
            for (i32 k = 0; k < pd->size && same; k++) same = a[k] == b[k];
            if (same) continue;
        }
        gal_outs_(&o, pd->name);
        gal_outz_(&o, ": ");
        gal_outprop_(d, &o, s, p);
        gal_outz_(&o, ";\n");
    }
    if (s->customs) {
        for (i32 q = 0; q < s->customs->n; q++) {
            gal_outs_(&o, s->customs->names[q]);
            gal_outz_(&o, ": ");
            gal_outs_(&o, s->customs->values[q]);
            gal_outz_(&o, ";\n");
        }
    }
    return o.len;
}
// ----------------------------------------------------------------------
// Layout: the box tree
// ----------------------------------------------------------------------

// Pieces of text: words, spaces and forced breaks, with their widths.
enum { GAL_PK_WORD, GAL_PK_SPACE, GAL_PK_TAB, GAL_PK_BREAK };
typedef struct {
    i32 off, len;        // in the box's processed text
    i32 soff, slen;      // in the node's source text
    f32 w;
    u8  kind;            // GAL_PK_
    u8  brk;             // a line may break before this piece (GAL_BRK_)
    u8  hang;            // a collapsible space: hangs (vanishes) at line end
    u8  pad;
} gal_piece;

// Inline formatting context items, in order.
enum { GAL_II_TEXT, GAL_II_OPEN, GAL_II_CLOSE, GAL_II_ATOMIC, GAL_II_BR,
       GAL_II_FLOAT, GAL_II_ABS, GAL_II_BLOCK };
typedef struct { u8 kind; i32 box; } gal_iitem;

// A collapsing margin: the largest positive and the most negative.
typedef struct { f32 pos, neg; } gal_strut;

// A cached layout result (see gal_lbox_).
typedef struct {
    u8  valid;
    f32 w, h, cbw, cbh;
    f32 outh, baseline, lastbase;
    gal_strut bstrut;
    i32 line0;
} gal_lcache;

// Layout scratch per box.
typedef struct {
    f32 minc, maxc;          // intrinsic border-box inline sizes
    f32 cminc, cmaxc;        // min- and max-content of the content alone (ignoring width)
    u8  hasintr;
    u8  ifc;                 // a block container with inline content
    u8  replaced;
    u8  pad;
    i32 it, nit;             // ifc: items in L->it
    i32 pc, npc;             // text: pieces in L->pc
    gal_str text;            // text: processed text; generated: source text
    i32 relto;               // the box its x, y are relative to
    f32 sx, sy;              // abs: static position, relative to the parent box
    f32 iw, ih, ir;          // replaced: intrinsic width, height, ratio (0: none)
    u8  hasiw, hasih;
    f32 lastbase;            // block containers: the last line's baseline (-1 none)
    u8  wset;                // the caller set the border-box width
    u8  hset;                // ... and the height (flex and grid stretch)
    u8  empty;               // block: no content, margins collapse through
    u8  emptydone;
    i32 srel;                // abs: the box the static position is relative to
    gal_strut bstrut;        // in-flow blocks: margins collapsing at the bottom
    i32 run0, run1, frag0, frag1;   // inline content: runs and fragments of its last layout
    i32 line0;               // the first line made while laying it out (-1 none)
    gal_lcache lc[2];        // measure (height auto) and final (height given)
} gal_lb;

typedef struct gal_flt gal_flt;   // floats (layout_block.c)
typedef struct { b32 valid; i32 font; f32 size; gal_metrics m; } gal_mcache;

struct gal_lctx {
    gal_t *t;
    gal_doc *d;
    gal_ctx *cx;
    gal_media const *m;
    gal_box *B; i32 nb, cbx;
    gal_lb *X;  i32 cxx;
    gal_piece *pc; i32 npc, cpc;
    gal_iitem *it; i32 nit, cit;
    gal_line *ln; i32 nln, cln;
    gal_frag *fr; i32 nfr, cfr;
    gal_run *rn; i32 nrn, crn;
    i32 *abs; i32 nabs, cabs;   // out-of-flow boxes waiting for their containing block
    gal_arena scratch;          // temporaries with stack-like lifetimes (gal_scratch_)
    gal_mcache mcache[64];      // font metrics by (font, size)
    b32 hasscratch;
    f32 icbw, icbh;
};
typedef struct gal_lctx gal_L;

static gal_box *gal_bnew_(gal_L *L, i32 node, i32 kind, gal_cstyle const *s, i32 parent)
{
    if (L->nb >= GAL_MAX_NODES) gal_oom_(L->t);
    i32 b = L->nb;
    gal_box *x = PUSH(L->t, L->B, L->nb, L->cbx);
    GROW(L->t, L->X, L->cxx, L->nb);
    gal_zero_(&L->X[b], (iz)sizeof(gal_lb));
    x->node = node;
    x->kind = (u8)kind;
    x->style = s;
    x->parent = parent;
    x->first = x->last = x->next = x->prev = -1;
    x->baseline = -1;
    L->X[b].relto = parent;
    if (parent >= 0) {
        gal_box *p = &L->B[parent];
        x->prev = p->last;
        if (p->last >= 0) L->B[p->last].next = b; else p->first = b;
        p->last = b;
    }
    return x;
}

// Unlink box b from its parent and append it to np.
static void gal_bmove_(gal_L *L, i32 b, i32 np)
{
    gal_box *x = &L->B[b];
    if (x->parent >= 0) {
        gal_box *p = &L->B[x->parent];
        if (x->prev >= 0) L->B[x->prev].next = x->next; else p->first = x->next;
        if (x->next >= 0) L->B[x->next].prev = x->prev; else p->last = x->prev;
    }
    x->parent = np;
    x->next = -1;
    x->prev = L->B[np].last;
    if (x->prev >= 0) L->B[x->prev].next = b; else L->B[np].first = b;
    L->B[np].last = b;
    L->X[b].relto = np;
}

// Insert box b (unlinked) before ref under parent.
static void gal_binsert_(gal_L *L, i32 parent, i32 b, i32 ref)
{
    gal_box *x = &L->B[b], *p = &L->B[parent];
    x->parent = parent;
    L->X[b].relto = parent;
    if (ref < 0) {
        x->prev = p->last; x->next = -1;
        if (p->last >= 0) L->B[p->last].next = b; else p->first = b;
        p->last = b;
        return;
    }
    x->next = ref;
    x->prev = L->B[ref].prev;
    if (x->prev >= 0) L->B[x->prev].next = b; else p->first = b;
    L->B[ref].prev = b;
}

static b32 gal_isblocklevel_(gal_box const *b) { return !(b->flags & GAL_BF_INLINE); }
static b32 gal_isoof_(gal_box const *b) { return (b->flags & (GAL_BF_FLOAT | GAL_BF_ABS)) != 0; }

// The element is replaced: its content is outside CSS (images, form
// controls, embedded documents).
static b32 gal_isreplaced_(gal_doc *d, i32 node)
{
    gal_node const *n = &d->nodes[node];
    if (n->ns == GAL_NS_SVG) {
        // an outermost <svg>
        i32 p = n->parent;
        return n->name == GAL_A_svg && (!p || d->nodes[p].ns != GAL_NS_SVG);
    }
    if (n->ns != GAL_NS_HTML) return 0;
    gal_atom a = n->name;
    if (a == GAL_A_input) {
        gal_str ty = gal_attr_get(d, node, GAL_A_type);
        return !gal_strieq_(ty, S("hidden"));
    }
    return a == GAL_A_img || a == GAL_A_video || a == GAL_A_canvas || a == GAL_A_iframe ||
           a == GAL_A_embed || a == GAL_A_object || a == GAL_A_textarea || a == GAL_A_select ||
           a == GAL_A_meter || a == GAL_A_progress || a == GAL_A_audio || a == GAL_A_math;
}

// An HTML length attribute ("100", "100px", "50%"): px, or <0 when absent
// or a percentage (not used for intrinsic sizes).
static f32 gal_attrlen_(gal_doc *d, i32 node, gal_atom a)
{
    gal_str v = gal_trim_(gal_attr_get(d, node, a));
    if (!v.len) return -1;
    f64 x = 0;
    iz i = 0;
    b32 dig = 0;
    while (i < v.len && gal_isdigit_((u8)v.data[i])) { x = x * 10 + (v.data[i] - '0'); i++; dig = 1; }
    if (i < v.len && v.data[i] == '.') {
        f64 sc = 0.1;
        i++;
        while (i < v.len && gal_isdigit_((u8)v.data[i])) { x += (v.data[i] - '0') * sc; sc /= 10; i++; dig = 1; }
    }
    if (!dig) return -1;
    if (i < v.len && v.data[i] == '%') return -1;
    return (f32)x;
}

// Intrinsic size of a replaced element.
static void gal_replacedsize_(gal_L *L, i32 b)
{
    gal_doc *d = L->d;
    gal_box *x = &L->B[b];
    gal_lb *X = &L->X[b];
    i32 node = x->node;
    gal_node const *n = &d->nodes[node];
    gal_atom a = n->name;
    f32 w = -1, h = -1;
    gal_host const *host = &d->cx->host;
    gal_str src = gal_attr_get(d, node, a == GAL_A_object ? GAL_A_data : GAL_A_src);
    if (host->image && src.data) {
        f32 iw, ih;
        if (host->image(host->ctx, gal_atom_name(d, a), src, &iw, &ih)) { w = iw; h = ih; }
    }
    f32 aw = gal_attrlen_(d, node, GAL_A_width), ah = gal_attrlen_(d, node, GAL_A_height);
    if (n->ns == GAL_NS_SVG) {
        if (aw >= 0) w = aw;
        if (ah >= 0) h = ah;
        if (w < 0 && h < 0) { w = 300; h = 150; }
    } else if (a == GAL_A_img) {
        if (w < 0 && h < 0 && aw < 0 && ah < 0) { w = 0; h = 0; }
    } else if (a == GAL_A_video || a == GAL_A_canvas || a == GAL_A_iframe || a == GAL_A_embed || a == GAL_A_object) {
        if (w < 0) w = 300;
        if (h < 0) h = 150;
    } else if (a == GAL_A_input || a == GAL_A_select || a == GAL_A_textarea || a == GAL_A_meter || a == GAL_A_progress) {
        // form controls: their size from their font, roughly as browsers
        f32 fs = x->style->font_size;
        if (a == GAL_A_textarea) { w = fs * 10.f; h = fs * 2.4f; }
        else if (a == GAL_A_meter) { w = 80; h = 16; }
        else if (a == GAL_A_progress) { w = 160; h = 16; }
        else {
            gal_str ty = gal_attr_get(d, node, GAL_A_type);
            if (gal_strieq_(ty, S("checkbox")) || gal_strieq_(ty, S("radio"))) { w = 13; h = 13; }
            else { w = fs * 9.5f; h = fs * 1.15f; }
        }
    } else if (a == GAL_A_audio) {
        w = 300; h = 54;
    } else {
        w = h = 0;
    }
    // width and height attributes give the size (presentational hints
    // are not yet applied as CSS); the ratio comes from the image
    f32 ratio = (w > 0 && h > 0) ? w / h : 0;
    if (n->ns == GAL_NS_HTML && (a == GAL_A_img || a == GAL_A_video || a == GAL_A_canvas || a == GAL_A_iframe ||
                                 a == GAL_A_embed || a == GAL_A_object)) {
        if (aw >= 0 && ah >= 0 && !ratio) ratio = ah > 0 ? aw / ah : 0;
        if (aw >= 0) w = aw;
        if (ah >= 0) h = ah;
        if (aw >= 0 && ah < 0 && ratio > 0) h = aw / ratio;
        if (ah >= 0 && aw < 0 && ratio > 0) w = ah * ratio;
    }
    X->iw = w < 0 ? 0 : w;
    X->ih = h < 0 ? 0 : h;
    X->hasiw = w >= 0;
    X->hasih = h >= 0;
    X->ir = ratio;
}

// ---- counters and generated text ----

typedef struct { gal_str name; i32 value; i32 ownerparent; } gal_ctr;

typedef struct {
    gal_ctr *v; i32 n, cap;
    i32 quotedepth;
} gal_ctrs;

static i32 gal_ctrfind_(gal_ctrs *C, gal_str name)
{
    for (i32 i = C->n - 1; i >= 0; i--) if (gal_streq_(C->v[i].name, name)) return i;
    return -1;
}

static void gal_ctrreset_(gal_t *t, gal_ctrs *C, gal_str name, i32 value, i32 ownerparent)
{
    // a reset on an element whose sibling already made one replaces it
    for (i32 i = C->n - 1; i >= 0 && C->v[i].ownerparent == ownerparent; i--) {
        if (gal_streq_(C->v[i].name, name)) { C->v[i].value = value; return; }
    }
    gal_ctr *c = PUSH(t, C->v, C->n, C->cap);
    c->name = name;
    c->value = value;
    c->ownerparent = ownerparent;
}

// Append a counter value in a list style.
static void gal_ctrfmt_(gal_t *t, gal_buf *b, i32 v, gal_str style)
{
    char tmp[64];
    i32 n = 0;
    if (gal_strieq_(style, S("none"))) return;
    if (gal_strieq_(style, S("disc"))) { gal_bputs_(t, b, S("\xe2\x80\xa2")); return; }
    if (gal_strieq_(style, S("circle"))) { gal_bputs_(t, b, S("\xe2\x97\xa6")); return; }
    if (gal_strieq_(style, S("square"))) { gal_bputs_(t, b, S("\xe2\x96\xaa")); return; }
    if (gal_strieq_(style, S("disclosure-open"))) { gal_bputs_(t, b, S("\xe2\x96\xbe")); return; }
    if (gal_strieq_(style, S("disclosure-closed"))) { gal_bputs_(t, b, S("\xe2\x96\xb8")); return; }
    b32 lroman = gal_strieq_(style, S("lower-roman")), uroman = gal_strieq_(style, S("upper-roman"));
    if ((lroman || uroman) && v > 0 && v < 4000) {
        static char const *const r[] = {"m", "cm", "d", "cd", "c", "xc", "l", "xl", "x", "ix", "v", "iv", "i"};
        static i32 const rv[] = {1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1};
        for (i32 k = 0; k < 13; k++) {
            while (v >= rv[k]) {
                for (char const *c = r[k]; *c; c++) gal_bputc_(t, b, uroman ? (char)gal_upper_((u8)*c) : *c);
                v -= rv[k];
            }
        }
        return;
    }
    b32 la = gal_strieq_(style, S("lower-alpha")) || gal_strieq_(style, S("lower-latin"));
    b32 ua = gal_strieq_(style, S("upper-alpha")) || gal_strieq_(style, S("upper-latin"));
    if ((la || ua) && v > 0) {
        while (v > 0 && n < 60) { v--; tmp[n++] = (char)((ua ? 'A' : 'a') + v % 26); v /= 26; }
        while (n) gal_bputc_(t, b, tmp[--n]);
        return;
    }
    if (gal_strieq_(style, S("lower-greek")) && v > 0) {
        while (v > 0 && n < 60) { v--; tmp[n++] = (char)(v % 24); v /= 24; }
        while (n) {
            char u[4];
            i32 cp = 0x3b1 + tmp[--n];
            if (cp >= 0x3c2) cp++;   // skip final sigma
            gal_bput_(t, b, u, gal_utf8enc_(cp, u));
        }
        return;
    }
    if (gal_strieq_(style, S("decimal-leading-zero")) && v >= 0 && v < 10) gal_bputc_(t, b, '0');
    gal_bputint_(t, b, v);
}

// The marker text of a list item.
static gal_str gal_markertext_(gal_t *t, gal_cstyle const *s, gal_ctrs *C)
{
    gal_buf b = {0, 0, 0};
    gal_str ty = s->list_style_type;
    if (s->list_style_type_isstr) { gal_bputs_(t, &b, ty); goto done; }
    if (gal_strieq_(ty, S("none"))) goto done;
    i32 k = gal_ctrfind_(C, S("list-item"));
    i32 v = k >= 0 ? C->v[k].value : 0;
    gal_ctrfmt_(t, &b, v, ty);
    b32 symbol = gal_strieq_(ty, S("disc")) || gal_strieq_(ty, S("circle")) || gal_strieq_(ty, S("square")) ||
                 gal_strieq_(ty, S("disclosure-open")) || gal_strieq_(ty, S("disclosure-closed"));
    gal_bputs_(t, &b, symbol ? S(" ") : S(". "));
done:;
    gal_str r = {b.data ? b.data : "", b.len};
    return r;
}

// The text of a ::before or ::after's content.
static gal_str gal_contenttext_(gal_t *t, gal_doc *d, i32 elnode, gal_cstyle const *s, gal_ctrs *C)
{
    gal_buf b = {0, 0, 0};
    for (i32 q = 0; q < s->ncontent; q++) {
        gal_content const *c = &s->content[q];
        switch (c->kind) {
        case GAL_CONTENT_STRING: gal_bputs_(t, &b, c->s); break;
        case GAL_CONTENT_ATTR: {
            gal_atom a = gal_atom_find(d, c->s);
            if (a) gal_bputs_(t, &b, gal_attr_get(d, elnode, a));
            break;
        }
        case GAL_CONTENT_COUNTER: {
            i32 k = gal_ctrfind_(C, c->s);
            gal_ctrfmt_(t, &b, k >= 0 ? C->v[k].value : 0, c->style);
            break;
        }
        case GAL_CONTENT_COUNTERS: {
            b32 first = 1;
            for (i32 k = 0; k < C->n; k++) {
                if (!gal_streq_(C->v[k].name, c->s)) continue;
                if (!first) gal_bputs_(t, &b, c->sep);
                gal_ctrfmt_(t, &b, C->v[k].value, c->style);
                first = 0;
            }
            if (first) gal_ctrfmt_(t, &b, 0, c->style);
            break;
        }
        case GAL_CONTENT_OPEN_QUOTE: case GAL_CONTENT_CLOSE_QUOTE: {
            b32 open = c->kind == GAL_CONTENT_OPEN_QUOTE;
            if (!open && C->quotedepth > 0) C->quotedepth--;
            i32 depth = C->quotedepth;
            if (s->nquotes > 0) {
                i32 pair = depth < s->nquotes / 2 ? depth : s->nquotes / 2 - 1;
                gal_bputs_(t, &b, s->quotes[pair * 2 + (open ? 0 : 1)]);
            } else if (s->nquotes < 0) {
                static char const *const q4[] = {"\xe2\x80\x9c", "\xe2\x80\x9d", "\xe2\x80\x98", "\xe2\x80\x99"};
                char const *z = q4[(depth ? 2 : 0) + (open ? 0 : 1)];
                gal_bputs_(t, &b, (gal_str){z, 3});
            }
            if (open) C->quotedepth++;
            break;
        }
        case GAL_CONTENT_NO_OPEN_QUOTE: C->quotedepth++; break;
        case GAL_CONTENT_NO_CLOSE_QUOTE: if (C->quotedepth > 0) C->quotedepth--; break;
        }
    }
    gal_str r = {b.data ? b.data : "", b.len};
    return r;
}

// Counter operations of an element (counter-reset, -set, -increment,
// and list-item's implicit ones).
static void gal_ctrapply_(gal_t *t, gal_doc *d, i32 node, gal_cstyle const *s, gal_ctrs *C, i32 parentnode)
{
    gal_node const *n = &d->nodes[node];
    b32 html = n->ns == GAL_NS_HTML;
    b32 hasreset = 0;
    for (i32 q = 0; q < s->ncounter_reset; q++) {
        gal_counter const *c = &s->counter_reset[q];
        if (gal_streq_(c->name, S("list-item"))) hasreset = 1;
        gal_ctrreset_(t, C, c->name, c->value, parentnode);
    }
    if (html && !hasreset && (n->name == GAL_A_ol || n->name == GAL_A_ul || n->name == GAL_A_menu || n->name == GAL_A_dir)) {
        i32 start = 1;
        if (n->name == GAL_A_ol) {
            gal_str st = gal_trim_(gal_attr_get(d, node, GAL_A_start));
            if (st.len) {
                b32 neg = st.data[0] == '-';
                i64 v = 0;
                for (iz i = neg; i < st.len && gal_isdigit_((u8)st.data[i]); i++) if (v < 1000000000) v = v * 10 + (st.data[i] - '0');
                start = (i32)(neg ? -v : v);
            }
        }
        gal_ctrreset_(t, C, S("list-item"), start - 1, parentnode);
    }
    b32 listitem = s->display == GAL_DISPLAY_LIST_ITEM || s->display == GAL_DISPLAY_INLINE_LIST_ITEM;
    b32 hasinc = 0;
    for (i32 q = 0; q < s->ncounter_increment; q++) {
        gal_counter const *c = &s->counter_increment[q];
        if (gal_streq_(c->name, S("list-item"))) hasinc = 1;
        i32 k = gal_ctrfind_(C, c->name);
        if (k < 0) { gal_ctrreset_(t, C, c->name, 0, parentnode); k = C->n - 1; }
        C->v[k].value += c->value;
    }
    if (listitem && !hasinc) {
        i32 k = gal_ctrfind_(C, S("list-item"));
        if (k < 0) { gal_ctrreset_(t, C, S("list-item"), 0, parentnode); k = C->n - 1; }
        gal_str vv = gal_trim_(gal_attr_get(d, node, GAL_A_value));
        if (html && n->name == GAL_A_li && vv.len) {
            b32 neg = vv.data[0] == '-';
            i64 v = 0;
            for (iz i = neg; i < vv.len && gal_isdigit_((u8)vv.data[i]); i++) if (v < 1000000000) v = v * 10 + (vv.data[i] - '0');
            C->v[k].value = (i32)(neg ? -v : v);
        } else C->v[k].value += 1;
    }
    for (i32 q = 0; q < s->ncounter_set; q++) {
        gal_counter const *c = &s->counter_set[q];
        i32 k = gal_ctrfind_(C, c->name);
        if (k < 0) { gal_ctrreset_(t, C, c->name, 0, parentnode); k = C->n - 1; }
        C->v[k].value = c->value;
    }
}

// The box kind for a display value.
static i32 gal_boxkind_(i32 display)
{
    switch (display) {
    case GAL_DISPLAY_INLINE: case GAL_DISPLAY_RUBY: case GAL_DISPLAY_RUBY_TEXT: return GAL_BOX_INLINE;
    case GAL_DISPLAY_FLEX: case GAL_DISPLAY_INLINE_FLEX: return GAL_BOX_FLEX;
    case GAL_DISPLAY_GRID: case GAL_DISPLAY_INLINE_GRID: return GAL_BOX_GRID;
    case GAL_DISPLAY_TABLE: case GAL_DISPLAY_INLINE_TABLE: case GAL_DISPLAY_TABLE_ROW_GROUP:
    case GAL_DISPLAY_TABLE_HEADER_GROUP: case GAL_DISPLAY_TABLE_FOOTER_GROUP: case GAL_DISPLAY_TABLE_ROW:
    case GAL_DISPLAY_TABLE_COLUMN: case GAL_DISPLAY_TABLE_COLUMN_GROUP:
        return GAL_BOX_TABLE;
    }
    if (display >= GAL_DISPLAY_CUSTOM) return GAL_BOX_CUSTOM;
    return GAL_BOX_BLOCK;
}

static b32 gal_isinlinedisplay_(i32 d)
{
    return d == GAL_DISPLAY_INLINE || d == GAL_DISPLAY_INLINE_BLOCK || d == GAL_DISPLAY_INLINE_FLEX ||
           d == GAL_DISPLAY_INLINE_GRID || d == GAL_DISPLAY_INLINE_TABLE || d == GAL_DISPLAY_INLINE_LIST_ITEM ||
           d == GAL_DISPLAY_RUBY || d == GAL_DISPLAY_RUBY_TEXT;
}

// Set a box's flags from its style.
static void gal_boxflags_(gal_box *x)
{
    gal_cstyle const *s = x->style;
    if (s->position == GAL_POSITION_ABSOLUTE || s->position == GAL_POSITION_FIXED) x->flags |= GAL_BF_ABS;
    else if (s->float_ != GAL_FLOAT_NONE) x->flags |= GAL_BF_FLOAT;
    if (gal_isinlinedisplay_(s->display) && !(x->flags & (GAL_BF_ABS | GAL_BF_FLOAT))) x->flags |= GAL_BF_INLINE;
    if (s->overflow_x != GAL_OVERFLOW_VISIBLE && s->overflow_x != GAL_OVERFLOW_CLIP) x->flags |= GAL_BF_SCROLL;
}

// A generated box (::before, ::after, ::marker) with its text.
static i32 gal_genbox_(gal_L *L, i32 elbox, i32 elnode, gal_cstyle const *ps, i32 pseudo, gal_str text)
{
    i32 kind = pseudo == GAL_PSEUDO_MARKER ? GAL_BOX_MARKER : gal_boxkind_(ps->display);
    gal_box *g = gal_bnew_(L, elnode, kind, ps, elbox);
    i32 gb = L->nb - 1;
    g->pseudo = (u8)pseudo;
    g->flags |= GAL_BF_ANON;
    if (pseudo == GAL_PSEUDO_MARKER) {
        g->flags |= GAL_BF_INLINE;
        L->X[gb].text = text;
        return gb;
    }
    gal_boxflags_(g);
    if (text.len) {
        gal_box *tx = gal_bnew_(L, -1, GAL_BOX_TEXT, ps, gb);
        tx->flags |= GAL_BF_INLINE | GAL_BF_ANON;
        tx->pseudo = (u8)pseudo;
        L->X[L->nb - 1].text = text;
    }
    return gb;
}

// Build the box tree from the styled document. Iterative: a stack of
// DOM nodes to visit, with exit markers for counters and ::after.
typedef struct { i32 node, pbox, exit; } gal_bstk;

static void gal_buildboxes_(gal_L *L)
{
    gal_t *t = L->t;
    gal_doc *d = L->d;
    gal_node const *N = d->nodes;
    gal_ctrs C;
    gal_zero_(&C, (iz)sizeof(C));
    gal_bstk *stk = 0;
    i32 ns = 0, cs = 0;
    // the root element
    i32 root = 0;
    for (i32 c = N[0].first; c; c = N[c].next) if (N[c].type == GAL_ELEMENT) { root = c; break; }
    if (!root) return;
    gal_bstk *s0 = PUSH(t, stk, ns, cs);
    s0->node = root; s0->pbox = -1; s0->exit = 0;
    while (ns) {
        gal_bstk e = stk[--ns];
        if (e.exit) {
            // leaving an element: ::after, then counters scoped to its children
            i32 node = e.node;
            gal_node const *n = &N[node];
            if (e.exit == 2) {
                gal_cstyle const *ps = gal_pseudo_style(d, node, GAL_PSEUDO_AFTER);
                if (ps) gal_genbox_(L, e.pbox, node, ps, GAL_PSEUDO_AFTER, gal_contenttext_(t, d, node, ps, &C));
            }
            while (C.n && C.v[C.n - 1].ownerparent == node) C.n--;
            (void)n;
            continue;
        }
        i32 node = e.node;
        gal_node const *n = &N[node];
        if (n->type == GAL_TEXT) {
            if (e.pbox < 0 || !n->text.len) continue;
            gal_box *pb = &L->B[e.pbox];
            if (pb->kind == GAL_BOX_REPLACED) continue;
            gal_box *tx = gal_bnew_(L, node, GAL_BOX_TEXT, pb->style, e.pbox);
            tx->flags |= GAL_BF_INLINE;
            L->X[L->nb - 1].text = n->text;
            continue;
        }
        if (n->type != GAL_ELEMENT || n->elem < 0) continue;
        gal_cstyle const *s = &d->styles[n->elem];
        if (s->display == GAL_DISPLAY_NONE) continue;
        i32 parentnode = n->parent;
        gal_ctrapply_(t, d, node, s, &C, parentnode);
        // exit marker (counters), pushed before children
        gal_bstk *x = PUSH(t, stk, ns, cs);
        x->node = node; x->exit = 1; x->pbox = e.pbox;
        if (s->display == GAL_DISPLAY_CONTENTS) {
            for (i32 c = n->last; c; c = N[c].prev) {
                gal_bstk *y = PUSH(t, stk, ns, cs);
                y->node = c; y->pbox = e.pbox; y->exit = 0;
            }
            continue;
        }
        b32 rep = gal_isreplaced_(d, node);
        b32 br = n->ns == GAL_NS_HTML && n->name == GAL_A_br;
        i32 kind = rep ? GAL_BOX_REPLACED : br ? GAL_BOX_BR : gal_boxkind_(s->display);
        gal_box *b = gal_bnew_(L, node, kind, s, e.pbox);
        i32 bi = L->nb - 1;
        gal_boxflags_(b);
        if (rep) { L->X[bi].replaced = 1; gal_replacedsize_(L, bi); }
        if (br) { b->flags |= GAL_BF_INLINE; b->flags &= (u16)~(GAL_BF_FLOAT | GAL_BF_ABS); }
        if (rep || br) continue;
        // ::marker, ::before, children, ::after
        b32 listitem = s->display == GAL_DISPLAY_LIST_ITEM || s->display == GAL_DISPLAY_INLINE_LIST_ITEM;
        if (listitem) {
            gal_cstyle const *ms = gal_pseudo_style(d, node, GAL_PSEUDO_MARKER);
            if (ms) {
                gal_str mt;
                if (ms->content_kind == GAL_CONTENT_LIST) mt = gal_contenttext_(t, d, node, ms, &C);
                else mt = gal_markertext_(t, s, &C);
                if (mt.len && ms->content_kind != GAL_CONTENT_NONE) gal_genbox_(L, bi, node, ms, GAL_PSEUDO_MARKER, mt);
            }
        }
        gal_cstyle const *bs = gal_pseudo_style(d, node, GAL_PSEUDO_BEFORE);
        if (bs) gal_genbox_(L, bi, node, bs, GAL_PSEUDO_BEFORE, gal_contenttext_(t, d, node, bs, &C));
        b32 after = gal_pseudo_style(d, node, GAL_PSEUDO_AFTER) != 0;
        gal_bstk *y = PUSH(t, stk, ns, cs);
        y->node = node; y->pbox = bi; y->exit = after ? 2 : 1;
        // the exit marker above handles counters for the parent scope;
        // this one handles ::after and the element's own children scope
        stk[ns - 2].exit = 1;
        for (i32 c = n->last; c; c = N[c].prev) {
            if (N[c].type != GAL_ELEMENT && N[c].type != GAL_TEXT) continue;
            gal_bstk *z = PUSH(t, stk, ns, cs);
            z->node = c; z->pbox = bi; z->exit = 0;
        }
    }
}

// ---- white space ----

// Is the text all collapsible white space (for the style)?
static b32 gal_allcollapsible_(gal_str s, gal_cstyle const *st)
{
    if (st->ws_collapse != GAL_WSCOLLAPSE_COLLAPSE && st->ws_collapse != GAL_WSCOLLAPSE_PRESERVE_BREAKS) return s.len == 0;
    for (iz i = 0; i < s.len; i++) {
        u8 c = (u8)s.data[i];
        if (c == '\n' && st->ws_collapse == GAL_WSCOLLAPSE_PRESERVE_BREAKS) return 0;
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\f') return 0;
    }
    return 1;
}

// A style for an anonymous box inside a box with style ps.
static gal_cstyle const *gal_anonstyle_(gal_L *L, gal_cstyle const *ps, i32 display)
{
    gal_sstate *st = L->d->x->style;
    gal_cstyle *s = NEW(L->t, 1, gal_cstyle);
    *s = st->init;
    for (i32 p = 0; p < GAL_P_COUNT; p++) if (gal_props_[p].inherited) gal_copyprop_(s, ps, p);
    s->font = ps->font;
    s->lang = ps->lang;
    s->customs = ps->customs;
    for (i32 q = 0; q < 4; q++) s->border_width[q] = 0;
    s->display = (u8)display;
    return s;
}

// Wrap runs of inline-level children of a block container in anonymous
// blocks when it also has block-level children. Runs of collapsible
// white space are dropped. Flex and grid containers wrap every run.
static void gal_fixkids_(gal_L *L, i32 b)
{
    gal_box *x = &L->B[b];
    b32 flexgrid = x->kind == GAL_BOX_FLEX || x->kind == GAL_BOX_GRID;
    b32 anyblock = 0;
    for (i32 c = x->first; c >= 0; c = L->B[c].next) {
        gal_box *y = &L->B[c];
        if (y->kind == GAL_BOX_MARKER) continue;
        if (gal_isblocklevel_(y) && !gal_isoof_(y)) anyblock = 1;
    }
    if (!anyblock && !flexgrid) return;
    i32 c = x->first;
    while (c >= 0) {
        gal_box *y = &L->B[c];
        b32 inl = (y->flags & GAL_BF_INLINE) || y->kind == GAL_BOX_TEXT || y->kind == GAL_BOX_BR;
        if (flexgrid && (y->flags & GAL_BF_INLINE) && y->kind != GAL_BOX_TEXT) inl = 0;   // items are blockified
        if (!inl || y->kind == GAL_BOX_MARKER) { c = y->next; continue; }
        // a run of inline-level boxes (floats and abs boxes in between join it)
        i32 r0 = c, r1 = c;
        b32 content = 0;
        for (i32 q = c; q >= 0; q = L->B[q].next) {
            gal_box *z = &L->B[q];
            b32 zi = (z->flags & GAL_BF_INLINE) || z->kind == GAL_BOX_TEXT || z->kind == GAL_BOX_BR;
            if (flexgrid && (z->flags & GAL_BF_INLINE) && z->kind != GAL_BOX_TEXT) zi = 0;
            if (!zi && !(gal_isoof_(z) && !flexgrid)) break;
            r1 = q;
            if (z->kind == GAL_BOX_TEXT) { if (!gal_allcollapsible_(L->X[q].text, z->style)) content = 1; }
            else if (zi) content = 1;
        }
        i32 after = L->B[r1].next;
        if (!content) {
            // only collapsible white space (and out-of-flow boxes): drop the
            // text, keep the rest where it is
            for (i32 q = r0; q != after;) {
                i32 nx = L->B[q].next;
                if (L->B[q].kind == GAL_BOX_TEXT) {
                    gal_box *z = &L->B[q];
                    if (z->prev >= 0) L->B[z->prev].next = z->next; else x->first = z->next;
                    if (z->next >= 0) L->B[z->next].prev = z->prev; else x->last = z->prev;
                    z->parent = -1;
                }
                q = nx;
            }
            c = after;
            continue;
        }
        // wrap [r0, r1] in an anonymous block, with an anonymous style:
        // the container's inherited values, initial values for the rest
        gal_box *a = gal_bnew_(L, x->node, GAL_BOX_BLOCK, gal_anonstyle_(L, x->style, GAL_DISPLAY_BLOCK), -1);
        i32 ab = L->nb - 1;
        x = &L->B[b];
        a->flags |= GAL_BF_ANON;
        gal_binsert_(L, b, ab, r0);
        // anonymous boxes inherit from the container; their own non-inherited
        // values are initial: use an anonymous style
        L->X[ab].relto = b;
        for (i32 q = r0; q != after;) {
            i32 nx = L->B[q].next;
            gal_bmove_(L, q, ab);
            q = nx;
        }
        c = after;
    }
}

// Scratch memory for temporaries freed in reverse order (line layout):
// a separate arena when the document's can grow, else the document's
// (then never reset, as other allocations may follow).
static gal_mark gal_scratchmark_(gal_L *L)
{
    gal_mark m = {0, 0, 0};
    if (L->hasscratch) m = gal_save(&L->scratch);
    return m;
}
static void gal_scratchreset_(gal_L *L, gal_mark m)
{
    if (L->hasscratch) gal_reset(&L->scratch, m);
}
static void *gal_scratch_(gal_L *L, iz n)
{
    void *p = L->hasscratch ? gal_alloc(&L->scratch, n, 16) : gal_alloc(L->t->arena, n, 16);
    if (!p) gal_oom_(L->t);
    return p;
}
// ----------------------------------------------------------------------
// Layout: text into pieces, and measuring
// ----------------------------------------------------------------------

// Simple case mapping for text-transform: ASCII and Latin-1. (Full
// Unicode case mapping needs tables the core does not carry.)
static i32 gal_toupper_cp_(i32 c)
{
    if (c >= 'a' && c <= 'z') return c - 32;
    if (c >= 0xe0 && c <= 0xfe && c != 0xf7) return c - 32;
    if (c == 0xff) return 0x178;
    return c;
}
static i32 gal_tolower_cp_(i32 c)
{
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0xc0 && c <= 0xde && c != 0xd7) return c + 32;
    return c;
}
static b32 gal_isletter_cp_(i32 c) { return gal_isalpha_(c) || gal_isdigit_(c) || c >= 0xc0; }

// Ideographs and other characters between which lines may break.
static b32 gal_isideo_(i32 c)
{
    return (c >= 0x2e80 && c <= 0x9fff) || (c >= 0xac00 && c <= 0xd7af) || (c >= 0xf900 && c <= 0xfaff) ||
           (c >= 0x20000 && c <= 0x3ffff) || (c >= 0x3040 && c <= 0x30ff);
}

// The default break classes for a word (no spaces in it): breaks after
// hyphens between letters, and around ideographs.
static void gal_defaultbreaks_(gal_str w, u8 *out, i32 wordbreak)
{
    i32 prev = 0;
    iz i = 0;
    while (i < w.len) {
        iz j = i;
        i32 c = gal_utf8_((u8 const *)w.data, w.len, &j);
        u8 cls = GAL_BRK_NONE;
        if (i > 0) {
            if ((prev == '-' || prev == 0x2010) && gal_isletter_cp_(c)) cls = GAL_BRK_ALLOW;
            else if (wordbreak != GAL_WORDBREAK_KEEP_ALL && (gal_isideo_(c) || gal_isideo_(prev))) cls = GAL_BRK_ALLOW;
            else if (wordbreak == GAL_WORDBREAK_BREAK_ALL && gal_isletter_cp_(c) && gal_isletter_cp_(prev)) cls = GAL_BRK_ALLOW;
            else if (prev == 0xad) cls = GAL_BRK_HYPHEN;   // soft hyphen
            else if (prev == 0x200b) cls = GAL_BRK_ALLOW;   // zero width space
        }
        for (iz k = i; k < j; k++) out[k] = k == i ? cls : GAL_BRK_NONE;
        prev = c;
        i = j;
    }
}

typedef struct {
    gal_buf out;          // processed text of the box being built
    b32 prevspace;        // the last character emitted in the context was a collapsible space
    b32 prevword;         // ... was part of a word (no break between boxes)
    b32 capnext;          // capitalize: next letter starts a word
} gal_wsstate;

// Append one piece to L->pc.
static gal_piece *gal_pcpush_(gal_L *L, i32 kind, i32 off, i32 len, i32 soff, i32 slen, u8 brk)
{
    gal_piece *p = PUSH(L->t, L->pc, L->npc, L->cpc);
    p->kind = (u8)kind;
    p->off = off; p->len = len; p->soff = soff; p->slen = slen;
    p->brk = brk;
    return p;
}

// Append text to the processed buffer, applying text-transform.
static void gal_emit_(gal_L *L, gal_wsstate *W, gal_cstyle const *s, char const *p, iz n)
{
    i32 tt = s->text_transform;
    if (tt == GAL_TEXTTRANSFORM_NONE || tt == GAL_TEXTTRANSFORM_FULL_WIDTH) { gal_bput_(L->t, &W->out, p, n); return; }
    iz i = 0;
    while (i < n) {
        iz j = i;
        i32 c = gal_utf8_((u8 const *)p, n, &j);
        if (tt == GAL_TEXTTRANSFORM_UPPERCASE) c = gal_toupper_cp_(c);
        else if (tt == GAL_TEXTTRANSFORM_LOWERCASE) c = gal_tolower_cp_(c);
        else if (tt == GAL_TEXTTRANSFORM_CAPITALIZE) {
            if (W->capnext && gal_isletter_cp_(c)) c = gal_toupper_cp_(c);
            W->capnext = !gal_isletter_cp_(c);
        }
        char u[4];
        gal_bput_(L->t, &W->out, u, gal_utf8enc_(c, u));
        i = j;
    }
}

// Process a text box's source text into pieces (white-space, transform,
// break opportunities). W carries state across the context's boxes.
static void gal_textpieces_(gal_L *L, i32 b, gal_wsstate *W)
{
    gal_box *x = &L->B[b];
    gal_lb *X = &L->X[b];
    gal_cstyle const *s = x->style;
    gal_str src = X->text;
    u8 const *u = (u8 const *)src.data;
    iz n = src.len;
    i32 ws = s->ws_collapse;
    b32 collapse = ws == GAL_WSCOLLAPSE_COLLAPSE || ws == GAL_WSCOLLAPSE_PRESERVE_BREAKS;
    b32 keepbreaks = ws != GAL_WSCOLLAPSE_COLLAPSE;
    b32 wrap = s->text_wrap != GAL_TEXTWRAP_NOWRAP;
    W->out.data = 0; W->out.len = 0; W->out.cap = 0;
    X->pc = L->npc;
    if (x->kind == GAL_BOX_MARKER) {
        // marker text is kept as written (white-space: pre)
        collapse = 0;
        keepbreaks = 0;
        wrap = 0;
    }
    u8 *brk = 0;
    iz i = 0;
    while (i < n) {
        u8 c = u[i];
        b32 isws = c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
        if (isws) {
            if (collapse) {
                // a run of white space: a forced break for preserved newlines
                iz j = i;
                b32 nl = 0;
                while (j < n && (u[j] == ' ' || u[j] == '\t' || u[j] == '\n' || u[j] == '\r' || u[j] == '\f')) {
                    if (u[j] == '\n' && keepbreaks) nl = 1;
                    j++;
                }
                if (nl) {
                    // spaces around the newline go; each newline breaks
                    if (L->npc > X->pc && L->pc[L->npc - 1].kind == GAL_PK_SPACE && L->pc[L->npc - 1].hang) {
                        L->pc[L->npc - 1].w = 0;
                        L->pc[L->npc - 1].len = 0;
                    }
                    for (iz k = i; k < j; k++) {
                        if (u[k] != '\n') continue;
                        gal_pcpush_(L, GAL_PK_BREAK, W->out.len, 0, (i32)k, 1, GAL_BRK_MUST);
                    }
                    W->prevspace = 1;
                    W->prevword = 0;
                } else if (!W->prevspace) {
                    i32 off = W->out.len;
                    gal_bputc_(L->t, &W->out, ' ');
                    gal_piece *p = gal_pcpush_(L, GAL_PK_SPACE, off, 1, (i32)i, (i32)(j - i), GAL_BRK_NONE);
                    p->hang = 1;
                    W->prevspace = 1;
                    W->prevword = 0;
                } else {
                    // collapsed into the previous space (keep the source span)
                    if (L->npc > X->pc && L->pc[L->npc - 1].kind == GAL_PK_SPACE) L->pc[L->npc - 1].slen = (i32)(j - L->pc[L->npc - 1].soff);
                }
                W->capnext = 1;
                i = j;
                continue;
            }
            // preserved
            if (c == '\n' || c == '\r' || c == '\f') {
                if (c == '\r' && i + 1 < n && u[i + 1] == '\n') { i++; continue; }
                gal_pcpush_(L, GAL_PK_BREAK, W->out.len, 0, (i32)i, 1, GAL_BRK_MUST);
                W->prevspace = 0;
                W->prevword = 0;
                i++;
                continue;
            }
            i32 off = W->out.len;
            gal_bputc_(L->t, &W->out, (char)c);
            gal_piece *p = gal_pcpush_(L, c == '\t' ? GAL_PK_TAB : GAL_PK_SPACE, off, 1, (i32)i, 1, GAL_BRK_NONE);
            // pre-wrap spaces hang at the end of a line; break-spaces do not
            p->hang = (u8)(ws == GAL_WSCOLLAPSE_PRESERVE && wrap);
            W->prevspace = 0;
            W->prevword = 0;
            W->capnext = 1;
            i++;
            continue;
        }
        // a word: up to the next white space
        iz j = i;
        while (j < n && !(u[j] == ' ' || u[j] == '\t' || u[j] == '\n' || u[j] == '\r' || u[j] == '\f')) j++;
        gal_str w = {(char const *)u + i, j - i};
        // break opportunities within the word
        if (!brk || 1) {
            gal_mark mk = gal_save(L->t->arena);
            brk = NEWRAW(L->t, w.len, u8);
            gal_host const *h = &L->cx->host;
            if (h->breaks) h->breaks(h->ctx, w, s->lang, brk);
            else gal_defaultbreaks_(w, brk, s->word_break);
            // split the word at its opportunities into pieces
            iz a = 0;
            for (iz k = 1; k <= w.len; k++) {
                if (k < w.len && (brk[k] == GAL_BRK_NONE || !wrap)) continue;
                i32 off = W->out.len;
                gal_emit_(L, W, s, w.data + a, k - a);
                u8 pb;
                if (a == 0) pb = (W->prevspace || !W->prevword) && wrap && L->npc > 0 ? GAL_BRK_ALLOW : GAL_BRK_NONE;
                else pb = brk[a];
                if (a == 0 && !W->prevspace && W->prevword) pb = GAL_BRK_NONE;
                if (!wrap) pb = GAL_BRK_NONE;
                gal_pcpush_(L, GAL_PK_WORD, off, W->out.len - off, (i32)(i + a), (i32)(k - a), pb);
                a = k;
            }
            (void)mk;
        }
        W->prevspace = 0;
        W->prevword = 1;
        i = j;
    }
    X->npc = L->npc - X->pc;
    X->text.data = W->out.data ? W->out.data : "";
    X->text.len = W->out.len;
}

// The processed text of a piece.
static gal_str gal_pctext_(gal_L *L, i32 b, gal_piece const *p)
{
    gal_str r = {L->X[b].text.data + p->off, p->len};
    return r;
}

static i32 gal_cpcount_(gal_str s)
{
    i32 n = 0;
    for (iz i = 0; i < s.len; i++) n += ((u8)s.data[i] & 0xc0) != 0x80;
    return n;
}

static void gal_hostmeasure_(gal_ctx *cx, i32 font, f32 size, gal_str const *runs, i32 n, f32 *w)
{
    if (cx->host.measure) { cx->host.measure(cx->host.ctx, font, size, runs, n, w); return; }
    for (i32 i = 0; i < n; i++) w[i] = (f32)gal_cpcount_(runs[i]) * size;
}

// Measure the pieces of text boxes [b0, b1) of the list: words and spaces
// in one host call per box (a batch), plus letter- and word-spacing.
typedef struct { gal_L *L; i32 *boxes; i32 n; gal_t *wt; } gal_measurejob;

static void gal_measurebox_(gal_L *L, gal_t *t, i32 b)
{
    gal_box *x = &L->B[b];
    gal_lb *X = &L->X[b];
    gal_cstyle const *s = x->style;
    i32 n = X->npc;
    if (!n) return;
    gal_mark mk = gal_save(t->arena);
    gal_str *runs = NEWRAW(t, n, gal_str);
    f32 *w = NEWRAW(t, n, f32);
    i32 k = 0;
    for (i32 q = 0; q < n; q++) {
        gal_piece *p = &L->pc[X->pc + q];
        if (p->kind == GAL_PK_WORD || p->kind == GAL_PK_SPACE) runs[k++] = gal_pctext_(L, b, p);
    }
    gal_hostmeasure_(L->cx, s->font, s->font_size, runs, k, w);
    k = 0;
    for (i32 q = 0; q < n; q++) {
        gal_piece *p = &L->pc[X->pc + q];
        if (p->kind == GAL_PK_WORD || p->kind == GAL_PK_SPACE) {
            f32 v = w[k++];
            gal_str tx = gal_pctext_(L, b, p);
            v += s->letter_spacing * (f32)gal_cpcount_(tx);
            if (p->kind == GAL_PK_SPACE) v += s->word_spacing;
            p->w = p->len ? v : 0;
        }
    }
    gal_reset(t->arena, mk);
}

static void gal_measurejob_(void *arg, i32 i, i32 w)
{
    gal_measurejob *J = (gal_measurejob *)arg;
    (void)w;
    i32 b0 = i * 256, b1 = b0 + 256 < J->n ? b0 + 256 : J->n;
    // scratch only: a thread-local arena on the stack
    char buf[1 << 14];
    gal_arena a;
    gal_zero_(&a, (iz)sizeof(a));
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = J->L->cx;
    t.arena = &a;
    for (i32 q = b0; q < b1; q++) {
        i32 b = J->boxes[q];
        // big boxes may need more scratch than the stack buffer: then the
        // pieces are measured in slices
        gal_lb *X = &J->L->X[b];
        i32 total = X->npc, first = X->pc;
        i32 slice = (i32)((sizeof(buf) - 64) / (sizeof(gal_str) + sizeof(f32) + 16));
        for (i32 s0 = 0; s0 < total; s0 += slice) {
            a.beg = buf;
            a.end = buf + sizeof(buf);
            X->pc = first + s0;
            X->npc = total - s0 < slice ? total - s0 : slice;
            gal_measurebox_(J->L, &t, b);
        }
        X->pc = first;
        X->npc = total;
    }
}
// ----------------------------------------------------------------------
// Layout: block and inline formatting, floats
// ----------------------------------------------------------------------

// Coordinates during layout: a box's x, y are relative to the border box
// of the box named by its relto (its parent, or its containing block for
// absolutely positioned boxes); lines, fragments and runs are relative to
// their block container. gal_finish_ makes everything absolute.

static void gal_sadd_(gal_strut *s, f32 m) { if (m > s->pos) s->pos = m; if (m < s->neg) s->neg = m; }
static f32 gal_sres_(gal_strut s) { return s.pos + s.neg; }
static void gal_sjoin_(gal_strut *s, gal_strut o) { gal_sadd_(s, o.pos); gal_sadd_(s, o.neg); }

// Floats of a block formatting context: margin boxes in the coordinates
// of the BFC root's border box.
struct gal_flt { f32 x0, y0, x1, y1; u8 right; };
typedef struct {
    struct gal_flt *f; i32 n, cap;
    f32 lasttop;        // floats may not be placed above an earlier float's top
    // queries mostly move down the page: floats before start all end at or
    // above watermark, so queries below it skip them (others scan all)
    i32 start;
    f32 watermark;
    f32 maxbot[2];      // the lowest bottom of left and right floats (clearance)
} gal_bfc;

// The first float a query at y0 needs to look at.
static i32 gal_fstart_(gal_bfc *F, f32 y0)
{
    if (y0 < F->watermark) return 0;
    while (F->start < F->n && F->f[F->start].y1 <= y0) F->start++;
    F->watermark = y0;
    return F->start;
}

// The constraints a box is laid out under.
typedef struct {
    f32 cbw, cbh;       // containing block size (cbh < 0: indefinite)
    gal_bfc *bfc;       // the block formatting context (in-flow blocks)
    f32 bx, by;         // the box's border-box offset in the BFC
} gal_lc;

#define GAL_INF 1e30f

// ---- floats ----

// The free band [*l, *r) for content at BFC y range [y0, y1) inside the
// container's [cl, cr).
static void gal_band_(gal_bfc *F, f32 y0, f32 y1, f32 cl, f32 cr, f32 *l, f32 *r)
{
    *l = cl;
    *r = cr;
    if (!F) return;
    if (y1 <= y0) y1 = y0 + 0.001f;
    for (i32 i = gal_fstart_(F, y0); i < F->n; i++) {
        struct gal_flt const *f = &F->f[i];
        if (f->y1 <= y0 || f->y0 >= y1) continue;
        if (f->x1 <= f->x0) continue;   // zero-width floats take no room
        if (!f->right) { if (f->x1 > *l) *l = f->x1; }
        else { if (f->x0 < *r) *r = f->x0; }
    }
}

// The lowest bottom of floats overlapping [y0, y1) that is below y0, or
// GAL_INF when none.
static f32 gal_nextfloatbottom_(gal_bfc *F, f32 y0, f32 y1)
{
    f32 best = GAL_INF;
    if (!F) return best;
    if (y1 <= y0) y1 = y0 + 0.001f;
    for (i32 i = gal_fstart_(F, y0); i < F->n; i++) {
        struct gal_flt const *f = &F->f[i];
        if (f->y1 <= y0 || f->y0 >= y1) continue;
        if (f->y1 > y0 && f->y1 < best) best = f->y1;
    }
    return best;
}

// The y below the floats a clear value clears.
static f32 gal_clearance_(gal_bfc const *F, i32 clear)
{
    f32 y = -GAL_INF;
    if (!F || !F->n || clear == GAL_CLEAR_NONE) return y;
    if (clear == GAL_CLEAR_BOTH || clear == GAL_CLEAR_LEFT) if (F->maxbot[0] > y) y = F->maxbot[0];
    if (clear == GAL_CLEAR_BOTH || clear == GAL_CLEAR_RIGHT) if (F->maxbot[1] > y) y = F->maxbot[1];
    return y;
}

// Place a float's margin box (w, h) at or below y in [cl, cr); returns
// its top left in BFC coordinates.
static void gal_placefloat_(gal_L *L, gal_bfc *F, f32 w, f32 h, b32 right, f32 y, f32 cl, f32 cr, f32 *ox, f32 *oy)
{
    if (y < F->lasttop) y = F->lasttop;
    for (i32 guard = 0; guard < 100000; guard++) {
        f32 l, r;
        gal_band_(F, y, y + (h > 0 ? h : 0.001f), cl, cr, &l, &r);
        // fits, or nothing is in the way (a float wider than the container
        // goes where there are no floats)
        b32 any = l > cl || r < cr;
        if (r - l >= w - 0.001f || !any) {
            *ox = right ? r - w : l;
            *oy = y;
            break;
        }
        f32 nb = gal_nextfloatbottom_(F, y, y + (h > 0 ? h : 0.001f));
        if (nb >= GAL_INF) { *ox = right ? r - w : l; *oy = y; break; }
        y = nb;
    }
    struct gal_flt *f = PUSH(L->t, F->f, F->n, F->cap);
    f->x0 = *ox; f->y0 = *oy; f->x1 = *ox + w; f->y1 = *oy + h;
    f->right = (u8)right;
    F->lasttop = *oy;
    if (F->n == 1) F->maxbot[0] = F->maxbot[1] = -GAL_INF;
    if (f->y1 > F->maxbot[right ? 1 : 0]) F->maxbot[right ? 1 : 0] = f->y1;
}

// ---- sizes ----

static f32 gal_lenpx_(gal_len const *l, f32 basis)
{
    if (l->kind == GAL_L_LEN) return l->px + (l->haspct ? l->pct * (basis > 0 && basis < GAL_INF ? basis : 0) / 100 : 0);
    if (l->kind == GAL_L_CALC) return gal_len_resolve(l, basis > 0 && basis < GAL_INF ? basis : 0, 0);
    return 0;
}

// Is a length definite against a basis (percentages need a definite one)?
static b32 gal_lendef_(gal_len const *l, f32 basis)
{
    if (l->kind == GAL_L_LEN) return !l->haspct || basis >= 0;
    if (l->kind == GAL_L_CALC) return basis >= 0;
    return 0;
}

// Resolve margins (auto as 0), borders and paddings into the box.
static void gal_edges_(gal_box *x, f32 cbw)
{
    gal_cstyle const *s = x->style;
    for (i32 q = 0; q < 4; q++) {
        x->margin[q] = s->margin[q].kind == GAL_L_AUTO ? 0 : gal_lenpx_(&s->margin[q], cbw);
        x->border[q] = s->border_width[q];
        x->padding[q] = gal_lenpx_(&s->padding[q], cbw);
        if (x->padding[q] < 0) x->padding[q] = 0;
    }
}

static f32 gal_pbh_(gal_box const *x) { return x->padding[1] + x->padding[3] + x->border[1] + x->border[3]; }
static f32 gal_pbv_(gal_box const *x) { return x->padding[0] + x->padding[2] + x->border[0] + x->border[2]; }

// A size property (width, min-width ...) as a border-box size, or -1 when
// it is auto or not definite. basis is the containing block size.
static f32 gal_boxsize_(gal_box const *x, gal_len const *l, f32 basis, b32 horiz)
{
    if (!gal_lendef_(l, basis)) return -1;
    f32 v = gal_lenpx_(l, basis);
    if (v < 0) v = 0;
    if (x->style->box_sizing == GAL_BOXSIZING_CONTENT_BOX) v += horiz ? gal_pbh_(x) : gal_pbv_(x);
    else { f32 pb = horiz ? gal_pbh_(x) : gal_pbv_(x); if (v < pb) v = pb; }
    return v;
}

static f32 gal_clampw_(gal_L *L, i32 b, f32 w, f32 cbw);
static f32 gal_clamph_(gal_box const *x, f32 h, f32 cbh);
static void gal_intrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc);

// A width property's border-box size, with the sizing keywords resolved:
// min-content, max-content, fit-content (against avail, the space for the
// margin box) and stretch. -1 for auto and for what is not definite.
static f32 gal_wsize_(gal_L *L, i32 b, gal_len const *l, f32 cbw, f32 avail)
{
    gal_box *x = &L->B[b];
    switch (l->kind) {
    case GAL_L_MIN_CONTENT: case GAL_L_MAX_CONTENT: case GAL_L_FIT_CONTENT: case GAL_L_STRETCH: {
        f32 mn, mx;
        gal_intrinsic_(L, b, &mn, &mx);
        if (L->X[b].hasintr & 1) { mn = L->X[b].cminc; mx = L->X[b].cmaxc; }
        f32 av = avail - x->margin[1] - x->margin[3];
        if (l->kind == GAL_L_MIN_CONTENT) return mn;
        if (l->kind == GAL_L_MAX_CONTENT) return mx;
        if (l->kind == GAL_L_STRETCH) return av > gal_pbh_(x) ? av : gal_pbh_(x);
        if (l->hasarg) {
            f32 cap = gal_len_resolve(l, cbw, 0) + (x->style->box_sizing == GAL_BOXSIZING_CONTENT_BOX ? gal_pbh_(x) : 0);
            if (av > cap) av = cap;
        }
        f32 w = mx < av ? mx : av;
        return w < mn ? mn : w;
    }
    }
    return gal_boxsize_(x, l, cbw, 1);
}

static void gal_intrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc);
static void gal_lbox_(gal_L *L, i32 b, gal_lc const *c);

// ---- the inline formatting context ----

// Collect the items of a block container's inline content, processing
// text into pieces on the way (white space collapses across boxes).
static void gal_ifcitems_(gal_L *L, i32 b)
{
    gal_lb *X = &L->X[b];
    X->it = L->nit;
    gal_wsstate W;
    gal_zero_(&W, (iz)sizeof(W));
    W.prevspace = 1;   // leading white space of a block collapses away
    W.capnext = 1;
    // iterative walk: descend into inline boxes
    i32 c = L->B[b].first;
    while (c >= 0) {
        gal_box *y = &L->B[c];
        i32 kind = -1;
        b32 descend = 0;
        if (y->kind == GAL_BOX_MARKER) {
            if (y->style && y->style->list_style_position == GAL_LISTPOS_INSIDE) kind = GAL_II_TEXT;
            else {
                // outside markers are laid out with the first line
                kind = -1;
            }
        } else if (y->flags & GAL_BF_ABS) kind = GAL_II_ABS;
        else if (y->flags & GAL_BF_FLOAT) kind = GAL_II_FLOAT;
        else if (y->kind == GAL_BOX_TEXT) kind = GAL_II_TEXT;
        else if (y->kind == GAL_BOX_BR) kind = GAL_II_BR;
        else if (y->kind == GAL_BOX_INLINE) { kind = GAL_II_OPEN; descend = 1; }
        else if (y->flags & GAL_BF_INLINE) kind = GAL_II_ATOMIC;
        else kind = GAL_II_BLOCK;   // block-level inside inline content
        if (kind == GAL_II_TEXT) {
            gal_textpieces_(L, c, &W);
        } else if (kind == GAL_II_ATOMIC || kind == GAL_II_BLOCK) {
            W.prevspace = kind == GAL_II_BLOCK;
            W.prevword = 0;
        } else if (kind == GAL_II_BR) {
            W.prevspace = 1;
            W.prevword = 0;
        }
        if (kind >= 0) {
            gal_iitem *it = PUSH(L->t, L->it, L->nit, L->cit);
            it->kind = (u8)kind;
            it->box = c;
        }
        if (descend && y->first >= 0) { c = y->first; continue; }
        if (descend) {
            gal_iitem *it = PUSH(L->t, L->it, L->nit, L->cit);
            it->kind = GAL_II_CLOSE;
            it->box = c;
        }
        // next: sibling, or close the inline boxes we leave
        while (c >= 0 && L->B[c].next < 0) {
            c = L->B[c].parent;
            if (c == b || c < 0) { c = -1; break; }
            gal_iitem *it = PUSH(L->t, L->it, L->nit, L->cit);
            it->kind = GAL_II_CLOSE;
            it->box = c;
        }
        if (c >= 0) c = L->B[c].next;
    }
    X->nit = L->nit - X->it;
}

// Font metrics of a box's style, cached on nothing (the host is asked).
static void gal_boxmetrics_(gal_L *L, gal_cstyle const *s, f32 *a, f32 *d, f32 *lh)
{
    // a small direct-mapped cache of the host's answers by (font, size)
    u32 h = ((u32)s->font * 2654435761u) ^ (u32)(s->font_size * 64);
    gal_mcache *e = &L->mcache[(h ^ h >> 13) & 63];
    gal_metrics m;
    if (e->valid && e->font == s->font && e->size == s->font_size) m = e->m;
    else {
        gal_zero_(&m, (iz)sizeof(m));
        gal_hostmetrics_(L->cx, s->font, s->font_size, &m);
        e->valid = 1;
        e->font = s->font;
        e->size = s->font_size;
        e->m = m;
    }
    *a = m.ascent;
    *d = m.descent;
    if (s->line_height.kind == GAL_L_LEN) *lh = s->line_height_isnum ? s->line_height_num * s->font_size : s->line_height.px;
    else *lh = m.ascent + m.descent + m.linegap;
}

// A position in the item stream: item k, piece p (text items).
typedef struct { i32 k, p; } gal_ipos;

// Inline-start and -end sizes (margin, border, padding) of an inline box.
static f32 gal_istart_(gal_box const *x) { return x->margin[3] + x->border[3] + x->padding[3]; }
static f32 gal_iend_(gal_box const *x) { return x->margin[1] + x->border[1] + x->padding[1]; }

// The margin-box width of an atomic inline (laid out on demand).
static f32 gal_atomicw_(gal_L *L, i32 b, f32 cbw)
{
    gal_box *x = &L->B[b];
    gal_lc c;
    gal_zero_(&c, (iz)sizeof(c));
    c.cbw = cbw;
    c.cbh = -1;
    if (!(x->w > 0 || x->h > 0 || L->X[b].hasintr == 2)) {
        gal_lbox_(L, b, &c);
        L->X[b].hasintr = 2;   // laid out
    }
    return x->margin[3] + x->w + x->margin[1];
}

// Lay out a block container's inline content into line boxes starting at
// content-relative y; returns the content height used. bfc and (bx, by)
// place the container in its BFC for floats. cl, cr: content box x range
// relative to the container's border box.
typedef struct {
    gal_L *L;
    i32 b;               // the block container
    gal_lc const *c;
    f32 cl, cr;          // content box, container coordinates
    f32 y;               // the next line's top, container coordinates
    f32 firstbaseline, lastbaseline;
    i32 nlines;
    b32 first;           // the first line is next (text-indent, marker)
} gal_ifc;

// One inline box's vertical extent on a line, relative to the root
// baseline (negative up).
typedef struct { i32 box; f32 base, top, bot; f32 ctop, cbot; i32 va; f32 lb, lt; } gal_vbox;

static void gal_layoutline_(gal_ifc *I, gal_ipos s, gal_ipos e, f32 avl, f32 avr, b32 last, b32 forcedend,
                            i32 *openstk, i32 nopen);

// Advance over an item stream; returns 1 while items remain.
static b32 gal_ipos_ok_(gal_L *L, i32 b, gal_ipos p) { return p.k < L->X[b].nit; }

static gal_iitem *gal_iat_(gal_L *L, i32 b, i32 k) { return &L->it[L->X[b].it + k]; }

// Is anything on the line [s, e) that makes it a real line box (text,
// atomic inlines, inline boxes with edges, preserved space)?
static b32 gal_linehascontent_(gal_L *L, i32 b, gal_ipos s, gal_ipos e)
{
    for (i32 k = s.k; k <= e.k && k < L->X[b].nit; k++) {
        gal_iitem *it = gal_iat_(L, b, k);
        if (it->kind == GAL_II_TEXT) {
            gal_lb *X = &L->X[it->box];
            i32 p0 = k == s.k ? s.p : 0, p1 = k == e.k ? e.p : X->npc;
            for (i32 p = p0; p < p1; p++) {
                gal_piece *pc = &L->pc[X->pc + p];
                if (pc->kind == GAL_PK_WORD || pc->kind == GAL_PK_TAB || (pc->kind == GAL_PK_SPACE && !pc->hang)) return 1;
            }
        } else if (it->kind == GAL_II_ATOMIC || it->kind == GAL_II_BR || it->kind == GAL_II_BLOCK) {
            if (k < e.k || (k == e.k && e.p > 0)) return 1;
        } else if (it->kind == GAL_II_OPEN || it->kind == GAL_II_CLOSE) {
            gal_box *x = &L->B[it->box];
            if (k < e.k && (x->margin[1] + x->margin[3] + x->padding[1] + x->padding[3] + x->border[1] + x->border[3] != 0)) return 1;
        }
    }
    return 0;
}

// Lay out the inline content of block container b.
static void gal_lifc_(gal_L *L, i32 b, gal_lc const *c, f32 *contenth)
{
    gal_box *x = &L->B[b];
    gal_lb *X = &L->X[b];
    gal_ifc I;
    gal_zero_(&I, (iz)sizeof(I));
    I.L = L;
    I.b = b;
    I.c = c;
    I.cl = x->border[3] + x->padding[3];
    I.cr = x->w - x->border[1] - x->padding[1];
    I.y = x->border[0] + x->padding[0];
    I.firstbaseline = I.lastbaseline = -1;
    I.first = 1;
    x->line = L->nln;
    i32 run0 = L->nrn, frag0 = L->nfr;
    f32 y0 = I.y;
    f32 cw = I.cr - I.cl;
    f32 indent = gal_lenpx_(&x->style->text_indent, cw);
    // inline boxes: resolve their edges (percentages against the container)
    for (i32 k = 0; k < X->nit; k++) {
        gal_iitem *it = gal_iat_(L, b, k);
        if (it->kind == GAL_II_OPEN) {
            gal_box *y = &L->B[it->box];
            gal_edges_(y, cw);
            y->frag = -1;
        }
    }
    // the open inline boxes at each line's start, and a copy for breaking;
    // in the scratch arena (nested inline blocks would otherwise need deep
    // stacks)
    gal_mark smark = gal_scratchmark_(L);
    i32 *openstk = (i32 *)gal_scratch_(L, (iz)sizeof(i32) * GAL_MAX_DEPTH);
    i32 *openst2 = (i32 *)gal_scratch_(L, (iz)sizeof(i32) * GAL_MAX_DEPTH);
    i32 nopen = 0;
    gal_ipos pos = {0, 0};
    gal_bfc *F = c->bfc;
    while (gal_ipos_ok_(L, b, pos)) {
        // the band for this line (a first guess of its height: the strut)
        f32 a, d, lh;
        gal_boxmetrics_(L, x->style, &a, &d, &lh);
        f32 guessh = lh > 0 ? lh : a + d;
        f32 avl, avr;
        gal_band_(F, c->by + I.y, c->by + I.y + guessh, c->bx + I.cl, c->bx + I.cr, &avl, &avr);
        avl -= c->bx;
        avr -= c->bx;
        f32 startx = avl + (I.first ? indent : 0);
        f32 avail = avr - startx;
        // find the end of the line
        i32 pendf[64], npend = 0;   // floats that wait for the next line
        gal_ipos s = pos, brk = {-1, -1};
        f32 w = 0, wbrk = 0, wnohang = 0;
        b32 any = 0, forced = 0;
        i32 nopen0 = nopen;
        for (i32 q = 0; q < nopen; q++) openst2[q] = openstk[q];
        i32 nopen2 = nopen;
        gal_ipos p = pos;
        b32 blockline = 0;
        while (gal_ipos_ok_(L, b, p)) {
            gal_iitem *it = gal_iat_(L, b, p.k);
            if (it->kind == GAL_II_TEXT) {
                gal_lb *TX = &L->X[it->box];
                if (p.p >= TX->npc) { p.k++; p.p = 0; continue; }
                gal_piece *pc = &L->pc[TX->pc + p.p];
                if (pc->kind == GAL_PK_BREAK) { p.p++; forced = 1; break; }
                if (!any && pc->kind == GAL_PK_SPACE && pc->hang) { p.p++; if (p.k == s.k) s = p; continue; }
                if (pc->brk && any) { brk = p; wbrk = wnohang; }
                f32 pw = pc->w;
                if (pc->kind == GAL_PK_TAB) {
                    gal_cstyle const *ts = L->B[it->box].style;
                    f32 sp = ts->font_size;   // the space advance (Ahem: 1em)
                    {
                        gal_str one = {" ", 1};
                        f32 sw;
                        gal_hostmeasure_(L->cx, ts->font, ts->font_size, &one, 1, &sw);
                        sp = sw + ts->letter_spacing + ts->word_spacing;
                    }
                    f32 tab = ts->tab_size_isnum ? ts->tab_size * sp : ts->tab_size;
                    if (tab > 0) {
                        f32 at = startx + w - avl;
                        f32 next = ((f32)(i32)(at / tab) + 1) * tab;
                        if (next - at < sp / 2) next += tab;
                        pw = next - at;
                    }
                    pc->w = pw;
                }
                if (pc->kind == GAL_PK_WORD && w + pw > avail + 0.01f && any && brk.k >= 0) break;
                if (pc->kind == GAL_PK_WORD && w + pw > avail + 0.01f && !any) {
                    // a word wider than the line: it overflows, unless
                    // overflow-wrap lets it break anywhere
                    gal_cstyle const *ts = L->B[it->box].style;
                    if (ts->overflow_wrap != GAL_OVERFLOWWRAP_NORMAL || ts->word_break == GAL_WORDBREAK_BREAK_WORD) {
                        // keep what fits (at least one code point)
                        gal_str tx = gal_pctext_(L, it->box, pc);
                        iz cut = 0, i2 = 0;
                        f32 acc = 0;
                        while (i2 < tx.len) {
                            iz j2 = i2;
                            gal_utf8_((u8 const *)tx.data, tx.len, &j2);
                            gal_str one = {tx.data + i2, j2 - i2};
                            f32 cwid;
                            gal_hostmeasure_(L->cx, ts->font, ts->font_size, &one, 1, &cwid);
                            cwid += ts->letter_spacing;
                            if (cut && wnohang + acc + cwid > avail + 0.01f) break;
                            acc += cwid;
                            i2 = j2;
                            cut = i2;
                        }
                        if (cut < tx.len) {
                            // split the piece in two
                            gal_piece rest = *pc;
                            i32 at = TX->pc + p.p;
                            pc->len = (i32)cut;
                            pc->w = acc;
                            i32 scut = pc->slen > (i32)cut ? (i32)cut : pc->slen;
                            pc->slen = scut;
                            rest.off += (i32)cut;
                            rest.len -= (i32)cut;
                            rest.soff += scut;
                            rest.slen -= scut;
                            rest.w = rest.w - acc;
                            if (rest.w < 0) rest.w = 0;
                            rest.brk = GAL_BRK_ALLOW;
                            // insert rest after pc: pieces are per box, so
                            // move the box's later pieces up by one
                            GROW(L->t, L->pc, L->cpc, L->npc + 1);
                            gal_move_(&L->pc[at + 2], &L->pc[at + 1], (iz)(L->npc - at - 1) * (iz)sizeof(gal_piece));
                            L->npc++;
                            L->pc[at + 1] = rest;
                            // boxes after this one shift their first piece
                            for (i32 q = 0; q < L->nb; q++) if (L->X[q].pc > at && L->B[q].kind != GAL_BOX_BLOCK) L->X[q].pc++;
                            TX->npc++;
                            pc = &L->pc[at];
                        }
                    }
                }
                w += pw;
                if (!(pc->kind == GAL_PK_SPACE && pc->hang)) wnohang = w;
                if (pc->kind == GAL_PK_WORD || pc->kind == GAL_PK_TAB || !pc->hang) any = 1;
                p.p++;
                continue;
            }
            if (it->kind == GAL_II_OPEN) {
                gal_box *y = &L->B[it->box];
                w += gal_istart_(y);
                wnohang = w;
                if (gal_istart_(y) != 0) any = 1;
                if (nopen2 < GAL_MAX_DEPTH) openst2[nopen2++] = it->box;
                p.k++; p.p = 0;
                continue;
            }
            if (it->kind == GAL_II_CLOSE) {
                gal_box *y = &L->B[it->box];
                w += gal_iend_(y);
                wnohang = w;
                if (gal_iend_(y) != 0) any = 1;
                if (nopen2) nopen2--;
                p.k++; p.p = 0;
                continue;
            }
            if (it->kind == GAL_II_ATOMIC) {
                f32 aw = gal_atomicw_(L, it->box, cw);
                gal_cstyle const *ps = L->B[L->B[it->box].parent].style;
                b32 wrap = ps->text_wrap != GAL_TEXTWRAP_NOWRAP;
                if (any && wrap) { brk = p; wbrk = wnohang; }
                if (any && wrap && wnohang + aw > avail + 0.01f) break;
                w += aw;
                wnohang = w;
                any = 1;
                p.k++; p.p = 0;
                if (wrap) { brk = p; wbrk = wnohang; }
                continue;
            }
            if (it->kind == GAL_II_BR) {
                p.k++; p.p = 0;
                forced = 1;
                any = 1;
                break;
            }
            if (it->kind == GAL_II_FLOAT) {
                // place it now if it fits on this line, else after the line
                i32 fb = it->box;
                gal_box *fx = &L->B[fb];
                if (!fx->w && !fx->h && !(L->X[fb].hasintr & 4)) {
                    gal_lc fc;
                    gal_zero_(&fc, (iz)sizeof(fc));
                    fc.cbw = cw;
                    fc.cbh = c->cbh;
                    gal_lbox_(L, fb, &fc);
                    L->X[fb].hasintr |= 4;
                }
                f32 fw = fx->margin[3] + fx->w + fx->margin[1], fh = fx->margin[0] + fx->h + fx->margin[2];
                b32 fits = !any || wnohang + fw <= avail + 0.01f;
                f32 fy = fits ? I.y : -1;
                if (!fits && !(L->X[fb].hasintr & 8) && npend < 64) pendf[npend++] = fb;
                if (!(L->X[fb].hasintr & 8)) {
                    if (fits) {
                        f32 ox, oy;
                        f32 cl0 = c->bx + I.cl, cr0 = c->bx + I.cr;
                        f32 clr = gal_clearance_(F, fx->style->clear);
                        f32 yy = c->by + fy;
                        if (clr > yy) yy = clr;
                        gal_placefloat_(L, F, fw, fh, fx->style->float_ == GAL_FLOAT_RIGHT, yy, cl0, cr0, &ox, &oy);
                        fx->x = ox - c->bx + fx->margin[3];
                        fx->y = oy - c->by + fx->margin[0];
                        L->X[fb].hasintr |= 8;
                        // the line's band shrinks
                        gal_band_(F, c->by + I.y, c->by + I.y + guessh, c->bx + I.cl, c->bx + I.cr, &avl, &avr);
                        avl -= c->bx;
                        avr -= c->bx;
                        f32 nstart = avl + (I.first ? indent : 0);
                        avail = avr - nstart;
                        startx = nstart;
                    }
                }
                p.k++; p.p = 0;
                continue;
            }
            if (it->kind == GAL_II_ABS) {
                // the static position: where it would be on this line
                gal_box *ax = &L->B[it->box];
                L->X[it->box].sx = startx + w;
                L->X[it->box].sy = I.y;
                L->X[it->box].srel = b;
                (void)ax;
                p.k++; p.p = 0;
                continue;
            }
            if (it->kind == GAL_II_BLOCK) {
                if (any) break;   // ends the current line first
                blockline = 1;
                p.k++; p.p = 0;
                break;
            }
        }
        if (blockline) {
            // a block-level box inside inline content: on its own, full width
            i32 bb = gal_iat_(L, b, s.k)->box;
            gal_box *bx = &L->B[bb];
            gal_lc bc;
            gal_zero_(&bc, (iz)sizeof(bc));
            bc.cbw = cw;
            bc.cbh = -1;
            bc.bfc = F;
            gal_edges_(bx, cw);
            bx->x = I.cl + bx->margin[3];
            bx->y = I.y + bx->margin[0];
            bc.bx = c->bx + bx->x;
            bc.by = c->by + bx->y;
            gal_lbox_(L, bb, &bc);
            I.y = bx->y + bx->h + bx->margin[2];
            // the inline boxes open around it span it
            L->X[bb].relto = b;
            pos = p;
            I.first = 0;
            continue;
        }
        gal_ipos e = p;
        b32 atend = !gal_ipos_ok_(L, b, p);
        if (!forced && !atend && brk.k >= 0 && (p.k != brk.k || p.p != brk.p)) {
            // break at the last opportunity: rewind the open stack
            e = brk;
            w = wbrk;
            nopen2 = nopen0;
            for (i32 q = 0; q < nopen0; q++) openst2[q] = openstk[q];
            for (i32 k = s.k; k < e.k; k++) {
                gal_iitem *it = gal_iat_(L, b, k);
                if (it->kind == GAL_II_OPEN && nopen2 < GAL_MAX_DEPTH) openst2[nopen2++] = it->box;
                else if (it->kind == GAL_II_CLOSE && nopen2) nopen2--;
            }
        }
        (void)w;
        b32 last = !gal_ipos_ok_(L, b, e) || forced;
        // a line with nothing but collapsed space and empty inlines takes
        // no height (but still carries floats and static positions)
        if (gal_linehascontent_(L, b, s, e) || forced) {
            gal_layoutline_(&I, s, e, startx, avr, last && !forced ? 1 : forced ? 2 : 0, forced, openstk, nopen);
        } else {
            gal_layoutline_(&I, s, e, startx, avr, 3, 0, openstk, nopen);   // empty: fragments only
        }
        for (i32 q = 0; q < nopen2; q++) openstk[q] = openst2[q];
        nopen = nopen2;
        // floats that did not fit on this line go below it (only those
        // before the break: later ones are met again on the next line)
        for (i32 q = 0; q < npend; q++) {
            i32 fb = pendf[q];
            b32 before = 0;
            for (i32 k = s.k; k < e.k && !before; k++) before = gal_iat_(L, b, k)->box == fb;
            if (!before || (L->X[fb].hasintr & 8)) continue;
            gal_box *fx = &L->B[fb];
            f32 fw = fx->margin[3] + fx->w + fx->margin[1], fh = fx->margin[0] + fx->h + fx->margin[2];
            f32 ox, oy, yy = c->by + I.y, clr = gal_clearance_(F, fx->style->clear);
            if (clr > yy) yy = clr;
            gal_placefloat_(L, F, fw, fh, fx->style->float_ == GAL_FLOAT_RIGHT, yy, c->bx + I.cl, c->bx + I.cr, &ox, &oy);
            fx->x = ox - c->bx + fx->margin[3];
            fx->y = oy - c->by + fx->margin[0];
            L->X[fb].hasintr |= 8;
        }
        pos = e;
        // a line that ended at a float that did not fit: move below it
        if (!(pos.k > s.k || pos.p > s.p)) {
            // no progress: skip one item to guarantee termination
            if (gal_iat_(L, b, pos.k)->kind == GAL_II_TEXT) pos.p++;
            else { pos.k++; pos.p = 0; }
        }
    }
    // floats that did not fit anywhere on a line yet
    for (i32 k = 0; k < X->nit; k++) {
        gal_iitem *it = gal_iat_(L, b, k);
        if (it->kind != GAL_II_FLOAT || (L->X[it->box].hasintr & 8)) continue;
        gal_box *fx = &L->B[it->box];
        f32 fw = fx->margin[3] + fx->w + fx->margin[1], fh = fx->margin[0] + fx->h + fx->margin[2];
        f32 ox, oy;
        f32 yy = c->by + I.y, clr = gal_clearance_(F, fx->style->clear);
        if (clr > yy) yy = clr;
        gal_placefloat_(L, F, fw, fh, fx->style->float_ == GAL_FLOAT_RIGHT, yy, c->bx + I.cl, c->bx + I.cr, &ox, &oy);
        fx->x = ox - c->bx + fx->margin[3];
        fx->y = oy - c->by + fx->margin[0];
        L->X[it->box].hasintr |= 8;
    }
    gal_scratchreset_(L, smark);
    x->nlines = L->nln - x->line;
    x->baseline = I.firstbaseline;
    X->run0 = run0; X->run1 = L->nrn; X->frag0 = frag0; X->frag1 = L->nfr;
    L->X[b].lastbase = I.lastbaseline;   // the last baseline (inline-block alignment)
    *contenth = I.y - y0;
}

// The vertical shift of vertical-align for a box in a parent inline box:
// how far its baseline is below the parent's (CSS 2.1 10.8.1, with the
// sub and super shifts Blink uses).
static f32 gal_vshift_(gal_L *L, gal_cstyle const *s, gal_cstyle const *ps, f32 a, f32 d, f32 lh)
{
    f32 pa, pd, plh;
    switch (s->vertical_align) {
    case GAL_VALIGN_SUB: return ps->font_size / 5 + 1;
    case GAL_VALIGN_SUPER: return -(ps->font_size / 3 + 1);
    case GAL_VALIGN_TEXT_TOP:
        gal_boxmetrics_(L, ps, &pa, &pd, &plh);
        return -pa + a;
    case GAL_VALIGN_TEXT_BOTTOM:
        gal_boxmetrics_(L, ps, &pa, &pd, &plh);
        return pd - d;
    case GAL_VALIGN_MIDDLE: {
        gal_metrics m;
        gal_zero_(&m, (iz)sizeof(m));
        gal_hostmetrics_(L->cx, ps->font, ps->font_size, &m);
        // the box's middle at the parent's baseline + x-height/2
        return -m.xheight / 2 + (a - d) / 2;
    }
    case GAL_VALIGN_LENGTH:
        return -gal_lenpx_(&s->vertical_align_len, lh);
    }
    (void)d;
    return 0;
}

// Lay out one line: items [s, e). startx and avr bound the line (container
// coordinates); mode 1: the last line, 2: ends at a forced break, 3: an
// empty line (no line box). openstk: inline boxes open at the start.
static void gal_layoutline_(gal_ifc *I, gal_ipos s, gal_ipos e, f32 startx, f32 avr, b32 mode, b32 forcedend,
                            i32 *openstk, i32 nopen)
{
    gal_L *L = I->L;
    i32 b = I->b;
    gal_box *x = &L->B[b];
    gal_cstyle const *bs = x->style;
    (void)forcedend;
    // pass A: the content width (no trailing hanging space), spaces
    f32 w = 0, wcontent = 0;
    i32 nspaces = 0, nspacesbefore = 0;
    b32 started = 0;
    {
        b32 st = 0;
        for (i32 k = s.k; k <= e.k && k < L->X[b].nit; k++) {
            gal_iitem *it = gal_iat_(L, b, k);
            if (it->kind == GAL_II_TEXT) {
                gal_lb *TX = &L->X[it->box];
                i32 p0 = k == s.k ? s.p : 0, p1 = k == e.k ? e.p : TX->npc;
                for (i32 p = p0; p < p1; p++) {
                    gal_piece *pc = &L->pc[TX->pc + p];
                    if (pc->kind == GAL_PK_BREAK) continue;
                    if (!st && pc->kind == GAL_PK_SPACE && pc->hang) continue;
                    st = 1;
                    w += pc->w;
                    if (pc->kind == GAL_PK_SPACE) nspacesbefore++;
                    if (!(pc->kind == GAL_PK_SPACE && pc->hang)) { wcontent = w; nspaces = nspacesbefore; }
                    else if (pc->kind == GAL_PK_SPACE) {}
                }
            } else if (k < e.k || (k == e.k && e.p > 0 && it->kind != GAL_II_TEXT)) {
                if (k == e.k) break;
                if (it->kind == GAL_II_OPEN) { w += gal_istart_(&L->B[it->box]); wcontent = w; nspaces = nspacesbefore; }
                else if (it->kind == GAL_II_CLOSE) { w += gal_iend_(&L->B[it->box]); wcontent = w; nspaces = nspacesbefore; }
                else if (it->kind == GAL_II_ATOMIC) {
                    gal_box *y = &L->B[it->box];
                    w += y->margin[3] + y->w + y->margin[1];
                    wcontent = w;
                    nspaces = nspacesbefore;
                    st = 1;
                }
            }
        }
        // the space before trailing content counts only up to the content
        (void)nspaces;
    }
    // alignment
    f32 avail = avr - startx;
    i32 ta = bs->text_align;
    if (mode && bs->text_align_last != GAL_TEXTALIGNLAST_AUTO) {
        static u8 const map[] = {GAL_TEXTALIGN_START, GAL_TEXTALIGN_START, GAL_TEXTALIGN_END, GAL_TEXTALIGN_LEFT,
                                 GAL_TEXTALIGN_RIGHT, GAL_TEXTALIGN_CENTER, GAL_TEXTALIGN_JUSTIFY, GAL_TEXTALIGN_START};
        ta = map[bs->text_align_last];
    } else if (mode && ta == GAL_TEXTALIGN_JUSTIFY) ta = GAL_TEXTALIGN_START;
    b32 rtl = bs->direction == GAL_DIRECTION_RTL;
    f32 slack = avail - wcontent, off = 0, extra = 0;
    switch (ta) {
    case GAL_TEXTALIGN_START: case GAL_TEXTALIGN_MATCH_PARENT: off = rtl ? slack : 0; break;
    case GAL_TEXTALIGN_END: off = rtl ? 0 : slack; break;
    case GAL_TEXTALIGN_LEFT: case GAL_TEXTALIGN_WEBKIT_LEFT: off = 0; break;
    case GAL_TEXTALIGN_RIGHT: case GAL_TEXTALIGN_WEBKIT_RIGHT: off = slack; break;
    case GAL_TEXTALIGN_CENTER: case GAL_TEXTALIGN_WEBKIT_CENTER: off = slack / 2; break;
    case GAL_TEXTALIGN_JUSTIFY: if (nspaces > 0 && slack > 0) extra = slack / (f32)nspaces; break;
    }
    if (off < 0 && ta != GAL_TEXTALIGN_LEFT) off = rtl ? off : 0;   // overflowing lines start at the start edge
    if (slack < 0) off = rtl ? slack : 0;

    // vertical metrics: the root inline box and every inline box met
    // per line scratch: vertical boxes (the root, open boxes, boxes met)
    i32 cnt = nopen + 2;
    for (i32 k = s.k; k <= e.k && k < L->X[b].nit; k++) cnt++;
    gal_mark lmark = gal_scratchmark_(L);
    i32 vcap = cnt + 4;
    gal_vbox *vb = (gal_vbox *)gal_scratch_(L, (iz)sizeof(gal_vbox) * vcap);
    i32 *vstk = (i32 *)gal_scratch_(L, (iz)sizeof(i32) * vcap);
    f32 *fx0 = (f32 *)gal_scratch_(L, (iz)sizeof(f32) * vcap);
    i32 *atom = (i32 *)gal_scratch_(L, (iz)sizeof(i32) * vcap);
    i32 *atomvb = (i32 *)gal_scratch_(L, (iz)sizeof(i32) * vcap);
    i32 *absb = (i32 *)gal_scratch_(L, (iz)sizeof(i32) * vcap);
    i32 nvb = 0;
    f32 ra, rd, rlh;
    gal_boxmetrics_(L, bs, &ra, &rd, &rlh);
    vb[0].box = b;
    vb[0].base = 0;
    vb[0].ctop = -ra;
    vb[0].cbot = rd;
    vb[0].top = -ra - (rlh - ra - rd) / 2;
    vb[0].bot = vb[0].top + rlh;
    vb[0].va = 0;
    nvb = 1;
    i32 nv = 1;
    vstk[0] = 0;
    // open boxes continuing from earlier lines
    for (i32 q = 0; q < nopen && nvb < vcap; q++) {
        gal_box *y = &L->B[openstk[q]];
        f32 a, d, lh;
        gal_boxmetrics_(L, y->style, &a, &d, &lh);
        gal_vbox *pv = &vb[vstk[nv - 1]];
        gal_vbox *v = &vb[nvb];
        v->box = openstk[q];
        v->va = y->style->vertical_align;
        v->base = pv->base + gal_vshift_(L, y->style, L->B[pv->box].style, a, d, lh);
        v->ctop = v->base - a;
        v->cbot = v->base + d;
        v->top = v->base - a - (lh - a - d) / 2;
        v->bot = v->top + lh;
        vstk[nv++] = nvb++;
    }

    // pass B: horizontal placement
    i32 line = L->nln;
    gal_line *ln = PUSH(L->t, L->ln, L->nln, L->cln);
    ln->box = b;
    f32 cx = startx + off;
    for (i32 q = 1; q < nv; q++) fx0[q] = cx;
    i32 run0 = L->nrn, frag0 = L->nfr;
    started = 0;
    i32 lastcontentrun = -1;
    f32 cend = cx;   // the end of the content placed so far (no hanging space)
    (void)lastcontentrun;
    // atomics placed on this line, for the vertical pass
    i32 natom = 0;
    i32 nabsb = 0;   // block-level abs boxes: below this line
    for (i32 k = s.k; k <= e.k && k < L->X[b].nit; k++) {
        gal_iitem *it = gal_iat_(L, b, k);
        if (k == e.k && !(it->kind == GAL_II_TEXT && e.p > 0)) break;
        if (it->kind == GAL_II_TEXT) {
            i32 tb = it->box;
            gal_lb *TX = &L->X[tb];
            i32 p0 = k == s.k ? s.p : 0, p1 = k == e.k ? e.p : TX->npc;
            gal_run *r = 0;
            f32 rx = cx;
            for (i32 p = p0; p < p1; p++) {
                gal_piece *pc = &L->pc[TX->pc + p];
                if (pc->kind == GAL_PK_BREAK) continue;
                if (!started && pc->kind == GAL_PK_SPACE && pc->hang) continue;
                started = 1;
                f32 pw = pc->w + (pc->kind == GAL_PK_SPACE ? extra : 0);
                // tabs are fragments of their own (as Blink makes them)
                if (pc->kind == GAL_PK_TAB || (r && r->hyphen == 2)) r = 0;
                if (!r) {
                    r = PUSH(L->t, L->rn, L->nrn, L->crn);
                    r->box = tb;
                    r->line = line;
                    r->node = L->B[tb].kind == GAL_BOX_TEXT ? L->B[tb].node : -1;
                    r->off = pc->soff;
                    r->text.data = TX->text.data + pc->off;
                    r->x = cx;
                    r->font = L->B[tb].style->font;
                    r->size = L->B[tb].style->font_size;
                    rx = cx;
                }
                r->len = pc->soff + pc->slen - r->off;
                r->text.len = TX->text.data + pc->off + pc->len - r->text.data;
                cx += pw;
                r->w = cx - rx;
                if (!(pc->kind == GAL_PK_SPACE && pc->hang)) cend = cx;
                if (pc->kind == GAL_PK_TAB) r->hyphen = 2;   // (marks the run closed)
                if (p + 1 < TX->npc && L->pc[TX->pc + p + 1].brk == GAL_BRK_HYPHEN && p + 1 == p1) r->hyphen = 1;
            }
            if (r && !r->w && !r->text.len) { L->nrn--; }
            continue;
        }
        if (it->kind == GAL_II_OPEN) {
            gal_box *y = &L->B[it->box];
            started = 1;
            f32 a, d, lh;
            gal_boxmetrics_(L, y->style, &a, &d, &lh);
            if (nvb < vcap && nv < vcap) {
                gal_vbox *pv = &vb[vstk[nv - 1]];
                gal_vbox *v = &vb[nvb];
                v->box = it->box;
                v->va = y->style->vertical_align;
                v->base = pv->base + gal_vshift_(L, y->style, L->B[pv->box].style, a, d, lh);
                v->ctop = v->base - a;
                v->cbot = v->base + d;
                v->top = v->base - a - (lh - a - d) / 2;
                v->bot = v->top + lh;
                fx0[nv] = cx + y->margin[3];
                vstk[nv++] = nvb++;
            }
            cx += gal_istart_(y);
            cend = cx;
            continue;
        }
        if (it->kind == GAL_II_CLOSE) {
            gal_box *y = &L->B[it->box];
            cx += y->border[1] + y->padding[1];
            // close the fragment
            if (nv > 1) {
                gal_vbox *v = &vb[vstk[nv - 1]];
                gal_frag *f = PUSH(L->t, L->fr, L->nfr, L->cfr);
                f->box = it->box;
                f->line = line;
                f->x = fx0[nv - 1];
                f->w = cx - fx0[nv - 1];
                f->y = v->ctop - y->padding[0] - y->border[0];   // relative to the baseline for now
                f->h = (v->cbot - v->ctop) + y->padding[0] + y->border[0] + y->padding[2] + y->border[2];
                nv--;
            }
            cx += y->margin[1];
            cend = cx;
            continue;
        }
        if (it->kind == GAL_II_ATOMIC) {
            gal_box *y = &L->B[it->box];
            started = 1;
            y->x = cx + y->margin[3];
            cx += y->margin[3] + y->w + y->margin[1];
            cend = cx;
            if (natom < vcap) {
                atom[natom] = it->box;
                atomvb[natom] = vstk[nv - 1];
                natom++;
            }
            continue;
        }
        if (it->kind == GAL_II_BR) {
            gal_box *y = &L->B[it->box];
            y->x = cx;
            y->w = 0;
            if (natom < vcap) { atom[natom] = it->box; atomvb[natom] = vstk[nv - 1]; natom++; }
            continue;
        }
        if (it->kind == GAL_II_ABS) {
            gal_box *y = &L->B[it->box];
            // an originally inline-level box sits where it is on the line; a
            // block-level one at the start of the next line
            b32 inl = y->style->blockified && y->style->display != GAL_DISPLAY_LIST_ITEM;
            L->X[it->box].sx = inl ? cx : I->cl;
            L->X[it->box].sy = I->y;
            L->X[it->box].srel = b;
            if (!inl && nabsb < vcap) absb[nabsb++] = it->box;
            continue;
        }
    }
    // boxes still open at the line end: their fragments end here
    for (i32 q = nv - 1; q >= 1; q--) {
        gal_vbox *v = &vb[vstk[q]];
        gal_box *y = &L->B[v->box];
        gal_frag *f = PUSH(L->t, L->fr, L->nfr, L->cfr);
        f->box = v->box;
        f->line = line;
        f->x = fx0[q];
        f->w = (cend > fx0[q] ? cend : fx0[q]) - fx0[q];
        f->y = v->ctop - y->padding[0] - y->border[0];
        f->h = (v->cbot - v->ctop) + y->padding[0] + y->border[0] + y->padding[2] + y->border[2];
    }
    // trailing hanging spaces at the end of the line take no room; when
    // preserved (pre-wrap) they keep their width as a fragment of their own
    i32 nrn = L->nrn;
    for (i32 r = run0; r < nrn; r++) {
        gal_run *rn = &L->rn[r];
        if (rn->hyphen == 2) rn->hyphen = 0;
        if (rn->x + rn->w <= cend + 0.001f) continue;
        b32 keep = L->B[rn->box].style->ws_collapse == GAL_WSCOLLAPSE_PRESERVE;
        f32 tail = rn->x + rn->w - (cend > rn->x ? cend : rn->x);
        if (!keep) { rn->w -= tail; continue; }
        if (rn->x >= cend - 0.001f) continue;   // all trailing space: keep as is
        // split: content, then the spaces
        i32 cut = 0;
        {
            // bytes of trailing spaces in the run's text
            iz k = rn->text.len;
            while (k > 0 && rn->text.data[k-1] == ' ') k--;
            cut = (i32)k;
        }
        gal_run sp = *rn;
        sp.x = cend;
        sp.w = tail;
        sp.text.data = rn->text.data + cut;
        sp.text.len = rn->text.len - cut;
        sp.off = rn->off + (rn->len - (i32)sp.text.len > 0 ? rn->len - (i32)sp.text.len : rn->len);
        sp.len = (i32)sp.text.len;
        rn->w -= tail;
        rn->text.len = cut;
        rn->len -= sp.len;
        *PUSH(L->t, L->rn, L->nrn, L->crn) = sp;
    }
    // atomic inlines: their extents around their baselines
    for (i32 q = 0; q < natom; q++) {
        gal_box *y = &L->B[atom[q]];
        gal_vbox *pv = &vb[atomvb[q]];
        if (y->kind == GAL_BOX_BR) {
            // a <br> is as tall as its font's content area, on the baseline
            f32 a, d, lh;
            gal_boxmetrics_(L, y->style, &a, &d, &lh);
            y->y = pv->base - a;   // relative to the baseline for now
            y->h = a + d;
            continue;
        }
        f32 mh = y->margin[0] + y->h + y->margin[2];
        // the baseline: the last line's (inline-block with visible
        // overflow), else the bottom margin edge
        f32 asc;
        gal_lb *YX = &L->X[atom[q]];
        b32 hasbase = y->kind == GAL_BOX_BLOCK && !(y->flags & GAL_BF_SCROLL) && YX->lastbase >= 0;
        if (y->kind == GAL_BOX_FLEX || y->kind == GAL_BOX_GRID) hasbase = y->baseline >= 0, asc = y->margin[0] + y->baseline;
        if (hasbase && y->kind == GAL_BOX_BLOCK) asc = y->margin[0] + YX->lastbase;
        else if (!hasbase) asc = mh;
        else asc = y->margin[0] + y->baseline;
        f32 a, d, lh;
        gal_boxmetrics_(L, y->style, &a, &d, &lh);
        f32 shift = 0;
        i32 va = y->style->vertical_align;
        if (va == GAL_VALIGN_MIDDLE) {
            gal_metrics m;
            gal_zero_(&m, (iz)sizeof(m));
            gal_hostmetrics_(L->cx, L->B[pv->box].style->font, L->B[pv->box].style->font_size, &m);
            shift = -m.xheight / 2 + mh / 2 - asc + asc;   // center at baseline - xheight/2
            f32 top = pv->base - m.xheight / 2 - mh / 2;
            if (nvb < vcap) {
                gal_vbox *v = &vb[nvb++];
                v->box = atom[q];
                v->va = va;
                v->top = top;
                v->bot = top + mh;
                v->base = top + asc;
                v->ctop = v->top;
                v->cbot = v->bot;
            }
            y->y = top + y->margin[0];
            continue;
        } else if (va == GAL_VALIGN_TEXT_TOP) {
            f32 pa, pd, plh;
            gal_boxmetrics_(L, L->B[pv->box].style, &pa, &pd, &plh);
            shift = -pa + asc;
        } else if (va == GAL_VALIGN_TEXT_BOTTOM) {
            f32 pa, pd, plh;
            gal_boxmetrics_(L, L->B[pv->box].style, &pa, &pd, &plh);
            shift = pd - (mh - asc);
        } else if (va == GAL_VALIGN_LENGTH) shift = -gal_lenpx_(&y->style->vertical_align_len, lh);
        else if (va == GAL_VALIGN_SUB || va == GAL_VALIGN_SUPER) shift = gal_vshift_(L, y->style, L->B[pv->box].style, a, d, lh);
        f32 base = pv->base + shift;
        if (nvb < vcap) {
            gal_vbox *v = &vb[nvb++];
            v->box = atom[q];
            v->va = va;
            v->base = base;
            v->top = base - asc;
            v->bot = v->top + mh;
            v->ctop = v->top;
            v->cbot = v->bot;
        }
        y->y = base - asc + y->margin[0];
    }
    // the line box: from the highest top to the lowest bottom (top- and
    // bottom-aligned boxes are placed after)
    f32 top = 0, bot = 0;
    b32 have = 0;
    for (i32 q = 0; q < nvb; q++) {
        if (vb[q].va == GAL_VALIGN_TOP || vb[q].va == GAL_VALIGN_BOTTOM) continue;
        if (!have || vb[q].top < top) top = vb[q].top;
        if (!have || vb[q].bot > bot) bot = vb[q].bot;
        have = 1;
    }
    for (i32 q = 0; q < nvb; q++) {
        if (vb[q].va != GAL_VALIGN_TOP && vb[q].va != GAL_VALIGN_BOTTOM) continue;
        f32 h = vb[q].bot - vb[q].top;
        if (h > bot - top) {
            if (vb[q].va == GAL_VALIGN_TOP) bot = top + h; else top = bot - h;
        }
        f32 nt = vb[q].va == GAL_VALIGN_TOP ? top : bot - h;
        f32 dy = nt - vb[q].top;
        vb[q].top += dy; vb[q].bot += dy; vb[q].base += dy; vb[q].ctop += dy; vb[q].cbot += dy;
        gal_box *y = &L->B[vb[q].box];
        if (vb[q].box != b && (y->kind != GAL_BOX_INLINE)) y->y += dy;
        // fragments of a top/bottom-aligned inline box move with it
        for (i32 f = frag0; f < L->nfr; f++) if (L->fr[f].box == vb[q].box) L->fr[f].y += dy;
    }
    f32 lineh = bot - top;
    if (mode == 3) lineh = 0;
    f32 basey = I->y - top;   // the root baseline, container coordinates
    if (mode == 3) basey = I->y;
    ln->x = startx;
    ln->y = I->y;
    ln->w = avr - startx;
    ln->h = lineh;
    ln->baseline = basey;
    // make vertical positions container-relative
    for (i32 r = run0; r < L->nrn; r++) {
        gal_run *rn = &L->rn[r];
        gal_box *tb = &L->B[rn->box];
        // the text's inline box: its parent (or the container)
        i32 owner = tb->kind == GAL_BOX_MARKER ? b : tb->parent;
        f32 base = 0;
        for (i32 q = 0; q < nvb; q++) if (vb[q].box == owner) { base = vb[q].base; break; }
        f32 a, d, lh;
        gal_boxmetrics_(L, tb->style, &a, &d, &lh);
        rn->y = basey + base - a;
        rn->h = a + d;
        rn->baseline = basey + base;
    }
    for (i32 f = frag0; f < L->nfr; f++) {
        if (mode == 3) { L->fr[f].y = 0; L->fr[f].h = 0; L->fr[f].w = 0; }   // an empty line: nothing has extent
        L->fr[f].y += basey;
    }
    for (i32 q = 0; q < natom; q++) L->B[atom[q]].y += basey;
    for (i32 q = 0; q < nabsb; q++) L->X[absb[q]].sy = I->y + (mode == 3 ? 0 : lineh);
    if (mode != 3) {
        if (I->firstbaseline < 0) I->firstbaseline = basey;
        I->lastbaseline = basey;
        I->y += lineh;
    }
    if (mode == 3 && L->nrn == run0 && L->nfr == frag0) L->nln--;   // nothing on it
    else if (mode == 3) ln->h = 0;
    I->first = 0;
    gal_scratchreset_(L, lmark);
}

// ---- block layout ----

static b32 gal_isbfc_(gal_L *L, i32 b)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    if (x->parent < 0) return 1;
    if (x->flags & (GAL_BF_FLOAT | GAL_BF_ABS | GAL_BF_INLINE | GAL_BF_SCROLL)) return 1;
    if (x->kind != GAL_BOX_BLOCK) return 1;
    if (s->display == GAL_DISPLAY_FLOW_ROOT || s->display == GAL_DISPLAY_TABLE_CELL ||
        s->display == GAL_DISPLAY_TABLE_CAPTION || s->display == GAL_DISPLAY_INLINE_BLOCK ||
        s->display == GAL_DISPLAY_TABLE || s->display == GAL_DISPLAY_INLINE_TABLE) return 1;
    i32 p = x->parent;
    if (p >= 0 && (L->B[p].kind == GAL_BOX_FLEX || L->B[p].kind == GAL_BOX_GRID)) return 1;
    if (s->overflow_x == GAL_OVERFLOW_CLIP || s->overflow_y == GAL_OVERFLOW_CLIP) return 0;
    return 0;
}

// The content width a block will get from a containing block width
// (for margin look-ahead: percentages in its children's margins).
static f32 gal_estcontentw_(gal_box *x, f32 cbw)
{
    f32 w = gal_boxsize_(x, &x->style->width, cbw, 1);
    if (w < 0) w = cbw - x->margin[1] - x->margin[3];
    w -= gal_pbh_(x);
    return w < 0 ? 0 : w;
}

static b32 gal_isempty_(gal_L *L, i32 b, f32 cbw);

// Margins collapsing at the top of in-flow block b (its own and, through
// it, its first children's), and whether it is empty (margins collapse
// through it).
static gal_strut gal_topstrut_(gal_L *L, i32 b, f32 cbw, i32 depth)
{
    gal_box *x = &L->B[b];
    gal_edges_(x, cbw);
    gal_strut s = {0, 0};
    gal_sadd_(&s, x->margin[0]);
    if (depth > 64 || gal_isbfc_(L, b) || x->border[0] || x->padding[0] || L->X[b].ifc || x->kind != GAL_BOX_BLOCK) return s;
    f32 inner = gal_estcontentw_(x, cbw);
    for (i32 c = x->first; c >= 0; c = L->B[c].next) {
        gal_box *y = &L->B[c];
        if (gal_isoof_(y) || y->kind == GAL_BOX_MARKER) continue;
        if (y->style->clear != GAL_CLEAR_NONE) {
            // clearance past an earlier float keeps its margin inside
            b32 fl = 0;
            for (i32 q = y->prev; q >= 0 && !fl; q = L->B[q].prev) fl = (L->B[q].flags & GAL_BF_FLOAT) != 0;
            if (fl) break;
        }
        gal_sjoin_(&s, gal_topstrut_(L, c, inner, depth + 1));
        if (y->style->clear != GAL_CLEAR_NONE) break;
        if (!gal_isempty_(L, c, inner)) break;
        // an empty child: its bottom margin joins too, then the next child
        gal_sadd_(&s, y->margin[2]);
    }
    gal_edges_(x, cbw);
    return s;
}

static b32 gal_isempty_(gal_L *L, i32 b, f32 cbw)
{
    gal_lb *X = &L->X[b];
    if (X->emptydone) return X->empty;
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    b32 e = x->kind == GAL_BOX_BLOCK && !gal_isbfc_(L, b) && !x->border[0] && !x->border[2] &&
            !x->padding[0] && !x->padding[2];
    if (e) {
        gal_len const *h = &s->height, *mh = &s->min_height;
        if (h->kind == GAL_L_LEN && (h->px != 0 || (h->haspct && h->pct != 0))) e = 0;
        if (mh->kind == GAL_L_LEN && (mh->px != 0 || (mh->haspct && mh->pct != 0))) e = 0;
    }
    if (e && X->ifc) {
        for (i32 k = 0; k < X->nit && e; k++) {
            gal_iitem *it = gal_iat_(L, b, k);
            if (it->kind == GAL_II_TEXT) {
                gal_lb *TX = &L->X[it->box];
                for (i32 p = 0; p < TX->npc; p++) {
                    gal_piece *pc = &L->pc[TX->pc + p];
                    if (pc->kind != GAL_PK_SPACE || !pc->hang) { e = 0; break; }
                }
            } else if (it->kind == GAL_II_ATOMIC || it->kind == GAL_II_BR || it->kind == GAL_II_BLOCK) e = 0;
            else if (it->kind == GAL_II_OPEN) {
                gal_box *y = &L->B[it->box];
                gal_edges_(y, cbw);
                if (y->margin[1] || y->margin[3] || y->border[1] || y->border[3] || y->padding[1] || y->padding[3]) e = 0;
            }
        }
    } else if (e) {
        f32 inner = gal_estcontentw_(x, cbw);
        for (i32 c = x->first; c >= 0 && e; c = L->B[c].next) {
            gal_box *y = &L->B[c];
            if (gal_isoof_(y)) continue;
            if (y->kind == GAL_BOX_MARKER) { e = 0; break; }
            gal_edges_(y, inner);
            if (!gal_isempty_(L, c, inner)) e = 0;
        }
    }
    X->empty = (u8)e;
    X->emptydone = 1;
    return e;
}

// The used width of an in-flow block-level box in a block container
// (CSS 2.1 10.3.3), and its horizontal margins. avail is the width of the
// space it goes in (the containing block, or less beside floats).
static void gal_blockwidth_(gal_L *L, i32 b, f32 cbw, f32 avail)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    gal_edges_(x, cbw);
    b32 ml = s->margin[3].kind == GAL_L_AUTO, mr = s->margin[1].kind == GAL_L_AUTO;
    f32 w = gal_wsize_(L, b, &s->width, cbw, avail);
    b32 shrink = s->display == GAL_DISPLAY_TABLE || L->X[b].replaced;
    if (w < 0) {
        if (shrink) {
            f32 mn, mx;
            gal_intrinsic_(L, b, &mn, &mx);
            f32 av = avail - x->margin[1] - x->margin[3];
            w = mx < av ? mx : av;
            if (w < mn) w = mn;
        } else {
            w = avail - x->margin[1] - x->margin[3];
            if (w < gal_pbh_(x)) w = gal_pbh_(x);
            ml = mr = 0;
        }
    }
    w = gal_clampw_(L, b, w, cbw);
    f32 rest = avail - w - (ml ? 0 : x->margin[3]) - (mr ? 0 : x->margin[1]);
    if (ml && mr) { x->margin[3] = rest > 0 ? rest / 2 : 0; x->margin[1] = rest > 0 ? rest - x->margin[3] : rest; }
    else if (ml) x->margin[3] = rest;
    else if (mr) x->margin[1] = rest;
    else if (s->direction == GAL_DIRECTION_RTL) x->margin[3] = avail - w - x->margin[1];
    else x->margin[1] = avail - w - x->margin[3];
    x->w = w;
    L->X[b].wset = 1;
}

// min-width and max-width applied to a border-box width.
static f32 gal_clampw_(gal_L *L, i32 b, f32 w, f32 cbw)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    f32 mx = gal_wsize_(L, b, &s->max_width, cbw, cbw);
    if (mx >= 0 && w > mx) w = mx;
    f32 mn = gal_wsize_(L, b, &s->min_width, cbw, cbw);
    if (mn >= 0 && w < mn) w = mn;
    if (w < gal_pbh_(x)) w = gal_pbh_(x);
    return w;
}

static f32 gal_clamph_(gal_box const *x, f32 h, f32 cbh)
{
    gal_cstyle const *s = x->style;
    f32 mx = gal_boxsize_(x, &s->max_height, cbh, 0);
    if (mx >= 0 && h > mx) h = mx;
    f32 mn = gal_boxsize_(x, &s->min_height, cbh, 0);
    if (mn >= 0 && h < mn) h = mn;
    if (h < gal_pbv_(x)) h = gal_pbv_(x);
    return h;
}

// Shrink-to-fit width (floats, absolutely positioned boxes, inline
// blocks): min(max(min-content, available), max-content), clamped.
static void gal_shrinkwidth_(gal_L *L, i32 b, f32 cbw, f32 avail)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    gal_edges_(x, cbw);
    f32 w = gal_wsize_(L, b, &s->width, cbw, avail);
    if (w < 0) {
        f32 mn, mx;
        gal_intrinsic_(L, b, &mn, &mx);
        f32 av = avail - x->margin[1] - x->margin[3];
        w = mx < av ? mx : av;
        if (w < mn) w = mn;
    }
    x->w = gal_clampw_(L, b, w, cbw);
    L->X[b].wset = 1;
}

// Replaced elements: CSS 2.1 10.3.2 and 10.6.2 with min and max.
static void gal_replacedsizes_(gal_L *L, i32 b, f32 cbw, f32 cbh, f32 *ow, f32 *oh)
{
    gal_box *x = &L->B[b];
    gal_lb *X = &L->X[b];
    gal_cstyle const *s = x->style;
    f32 pbh = gal_pbh_(x), pbv = gal_pbv_(x);
    f32 w = gal_boxsize_(x, &s->width, cbw, 1), h = gal_boxsize_(x, &s->height, cbh, 0);
    if (w >= 0) w -= pbh;
    if (h >= 0) h -= pbv;
    f32 ratio = X->ir;
    if (!s->aspect_auto && s->aspect_ratio > 0) ratio = s->aspect_ratio;
    else if (s->aspect_ratio > 0 && ratio <= 0) ratio = s->aspect_ratio;
    if (w < 0 && h < 0) {
        if (X->hasiw) w = X->iw;
        if (X->hasih) h = X->ih;
        if (w < 0 && h >= 0 && ratio > 0) w = h * ratio;
        if (h < 0 && w >= 0 && ratio > 0) h = w / ratio;
        if (w < 0) w = 300;
        if (h < 0) h = ratio > 0 ? w / ratio : 150;
        // min and max with the ratio kept (CSS 2.1 10.4 table, simplified)
        f32 mxw = gal_boxsize_(x, &s->max_width, cbw, 1), mnw = gal_boxsize_(x, &s->min_width, cbw, 1);
        f32 mxh = gal_boxsize_(x, &s->max_height, cbh, 0), mnh = gal_boxsize_(x, &s->min_height, cbh, 0);
        if (mxw >= 0) mxw -= pbh;
        if (mnw >= 0) mnw -= pbh;
        if (mxh >= 0) mxh -= pbv;
        if (mnh >= 0) mnh -= pbv;
        if (mxw >= 0 && w > mxw) { if (ratio > 0) h = mxw / ratio; w = mxw; }
        if (mxh >= 0 && h > mxh) { if (ratio > 0) w = mxh * ratio; h = mxh; }
        if (mnw > 0 && w < mnw) { if (ratio > 0) h = mnw / ratio; w = mnw; }
        if (mnh > 0 && h < mnh) { if (ratio > 0) w = mnh * ratio; h = mnh; }
    } else if (w < 0) {
        w = ratio > 0 ? h * ratio : X->hasiw ? X->iw : 300;
    } else if (h < 0) {
        h = ratio > 0 ? w / ratio : X->hasih ? X->ih : 150;
    }
    *ow = w + pbh;
    *oh = h + pbv;
}

// ---- intrinsic sizes ----

static void gal_ifcintrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc)
{
    gal_lb *X = &L->X[b];
    f32 mn = 0, mx = 0, line = 0, word = 0;
    b32 started = 0;
    for (i32 k = 0; k < X->nit; k++) {
        gal_iitem *it = gal_iat_(L, b, k);
        if (it->kind == GAL_II_TEXT) {
            gal_lb *TX = &L->X[it->box];
            for (i32 p = 0; p < TX->npc; p++) {
                gal_piece *pc = &L->pc[TX->pc + p];
                if (pc->kind == GAL_PK_BREAK) {
                    if (line > mx) mx = line;
                    if (word > mn) mn = word;
                    line = word = 0;
                    started = 0;
                    continue;
                }
                if (pc->kind == GAL_PK_SPACE && pc->hang) {
                    if (word > mn) mn = word;
                    word = 0;
                    if (started) line += pc->w;
                    continue;
                }
                if (pc->brk && word > mn) { mn = word; word = 0; }
                if (pc->brk) word = 0;
                word += pc->w;
                line += pc->w;
                started = 1;
            }
        } else if (it->kind == GAL_II_OPEN || it->kind == GAL_II_CLOSE) {
            gal_box *y = &L->B[it->box];
            gal_edges_(y, 0);
            f32 e = it->kind == GAL_II_OPEN ? gal_istart_(y) : gal_iend_(y);
            line += e;
            word += e;
        } else if (it->kind == GAL_II_ATOMIC || it->kind == GAL_II_FLOAT || it->kind == GAL_II_BLOCK) {
            f32 a, c;
            gal_intrinsic_(L, it->box, &a, &c);
            gal_box *y = &L->B[it->box];
            gal_edges_(y, 0);
            f32 m = y->margin[1] + y->margin[3];
            if (word > mn) mn = word;
            word = 0;
            if (a + m > mn) mn = a + m;
            if (it->kind == GAL_II_BLOCK) { if (line > mx) mx = line; if (c + m > mx) mx = c + m; line = 0; started = 0; }
            else { line += c + m; started = 1; }
        } else if (it->kind == GAL_II_BR) {
            if (line > mx) mx = line;
            if (word > mn) mn = word;
            line = word = 0;
            started = 0;
        }
    }
    if (line > mx) mx = line;
    if (word > mn) mn = word;
    // trailing spaces do not count
    *minc = mn;
    *maxc = mx < mn ? mn : mx;
}

static void gal_flexintrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc);
static void gal_tableintrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc);
static void gal_gridintrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc);

// The min-content and max-content border-box widths of a box. Memoized;
// recursion is bounded by the tree depth.
static void gal_intrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc)
{
    gal_lb *X = &L->X[b];
    if (X->hasintr & 1) { *minc = X->minc; *maxc = X->maxc; return; }
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    gal_edges_(x, 0);
    f32 pb = gal_pbh_(x), mn = 0, mx = 0;
    if (X->replaced) {
        f32 w, h;
        gal_replacedsizes_(L, b, 0, -1, &w, &h);
        mn = mx = w - pb;
        if (s->width.haspct || s->max_width.haspct) mn = 0;   // percentages: compressible
    } else if (x->kind == GAL_BOX_FLEX) {
        gal_flexintrinsic_(L, b, &mn, &mx);
    } else if (x->kind == GAL_BOX_GRID) {
        gal_gridintrinsic_(L, b, &mn, &mx);
    } else if (x->kind == GAL_BOX_TABLE) {
        gal_tableintrinsic_(L, b, &mn, &mx);

    } else if (X->ifc) {
        gal_ifcintrinsic_(L, b, &mn, &mx);
    } else {
        f32 fl = 0;   // floats side by side add up
        for (i32 c = x->first; c >= 0; c = L->B[c].next) {
            gal_box *y = &L->B[c];
            if ((y->flags & GAL_BF_ABS) || y->kind == GAL_BOX_MARKER) continue;
            f32 a, cc;
            gal_intrinsic_(L, c, &a, &cc);
            gal_edges_(y, 0);
            f32 m = (y->style->margin[1].kind == GAL_L_AUTO ? 0 : y->margin[1]) + (y->style->margin[3].kind == GAL_L_AUTO ? 0 : y->margin[3]);
            if (y->style->margin[1].haspct) m -= y->margin[1];
            if (y->style->margin[3].haspct) m -= y->margin[3];
            if (a + m > mn) mn = a + m;
            if (y->flags & GAL_BF_FLOAT) {
                if (y->style->clear != GAL_CLEAR_NONE) fl = 0;
                fl += cc + m;
                if (fl > mx) mx = fl;
            } else {
                fl = 0;
                if (cc + m > mx) mx = cc + m;
            }
        }
    }
    X->cminc = mn + pb;
    X->cmaxc = mx + pb;
    // a definite width is the intrinsic size
    gal_len const *w = &s->width;
    if (w->kind == GAL_L_LEN && !w->haspct) {
        f32 v = w->px - (s->box_sizing == GAL_BOXSIZING_BORDER_BOX ? pb : 0);
        if (v < 0) v = 0;
        mn = mx = v;
    }
    mn += pb;
    mx += pb;
    // min-width and max-width (lengths only)
    gal_len const *mw = &s->max_width, *nw = &s->min_width;
    if (mw->kind == GAL_L_LEN && !mw->haspct) {
        f32 v = mw->px + (s->box_sizing == GAL_BOXSIZING_CONTENT_BOX ? pb : 0);
        if (mx > v) mx = v;
        if (mn > v) mn = v;
    }
    if (nw->kind == GAL_L_LEN && !nw->haspct) {
        f32 v = nw->px + (s->box_sizing == GAL_BOXSIZING_CONTENT_BOX ? pb : 0);
        if (mx < v) mx = v;
        if (mn < v) mn = v;
    }
    if (mx < mn) mx = mn;
    X->minc = mn;
    X->maxc = mx;
    X->hasintr |= 1;
    *minc = mn;
    *maxc = mx;
}

// ---- flow layout ----

// Lay out the children of block container b (block children, or inline
// content). Returns the content height; sets the box's bottom strut.
static f32 gal_lflow_(gal_L *L, i32 b, gal_lc const *c, b32 *collapsebottom)
{
    gal_box *x = &L->B[b];
    gal_lb *X = &L->X[b];
    f32 cw = x->w - gal_pbh_(x);
    f32 top = x->border[0] + x->padding[0];
    f32 cl = x->border[3] + x->padding[3];
    if (X->ifc) {
        f32 h;
        gal_lifc_(L, b, c, &h);
        *collapsebottom = 0;
        X->bstrut.pos = X->bstrut.neg = 0;
        if (X->nit && L->B[b].nlines == 0 && h == 0) *collapsebottom = 1;
        return h;
    }
    b32 bfc = gal_isbfc_(L, b);
    b32 collapsetop = !bfc && !x->border[0] && !x->padding[0];
    b32 seen = 0;
    f32 cursor = top;
    gal_strut pend = {0, 0};
    i32 pendfloats[64], npf = 0;
    f32 lastbase = -1;
    f32 cbh = c->cbh;
    // the content box height, for percentages of children
    f32 h0 = gal_boxsize_(x, &x->style->height, cbh, 0);
    f32 ccbh = h0 >= 0 ? h0 - gal_pbv_(x) : (X->hset ? x->h - gal_pbv_(x) : -1);
    for (i32 ch = x->first; ch >= 0; ch = L->B[ch].next) {
        gal_box *y = &L->B[ch];
        if (y->kind == GAL_BOX_MARKER) continue;
        if (y->flags & GAL_BF_ABS) {
            L->X[ch].sx = cl;
            L->X[ch].sy = cursor + gal_sres_(pend);
            L->X[ch].srel = b;
            continue;
        }
        if (y->flags & GAL_BF_FLOAT) {
            gal_lc fc;
            gal_zero_(&fc, (iz)sizeof(fc));
            fc.cbw = cw;
            fc.cbh = ccbh;
            gal_lbox_(L, ch, &fc);
            if (npf < 64) pendfloats[npf++] = ch;
            else {
                // too many waiting: place now
                f32 fw = y->margin[3] + y->w + y->margin[1], fh = y->margin[0] + y->h + y->margin[2];
                f32 ox, oy, yy = c->by + cursor + gal_sres_(pend), clr = gal_clearance_(c->bfc, y->style->clear);
                if (clr > yy) yy = clr;
                gal_placefloat_(L, c->bfc, fw, fh, y->style->float_ == GAL_FLOAT_RIGHT, yy, c->bx + cl, c->bx + cl + cw, &ox, &oy);
                y->x = ox - c->bx + y->margin[3];
                y->y = oy - c->by + y->margin[0];
            }
            continue;
        }
        // an in-flow block-level child
        gal_strut ts = gal_topstrut_(L, ch, cw, 0);
        gal_strut s = pend;
        if (!(collapsetop && !seen)) gal_sjoin_(&s, ts);
        f32 yy = cursor + gal_sres_(s);
        // floats waiting for this position
        for (i32 q = 0; q < npf; q++) {
            gal_box *f = &L->B[pendfloats[q]];
            f32 fw = f->margin[3] + f->w + f->margin[1], fh = f->margin[0] + f->h + f->margin[2];
            f32 ox, oy, fy = c->by + yy, clr = gal_clearance_(c->bfc, f->style->clear);
            if (clr > fy) fy = clr;
            gal_placefloat_(L, c->bfc, fw, fh, f->style->float_ == GAL_FLOAT_RIGHT, fy, c->bx + cl, c->bx + cl + cw, &ox, &oy);
            f->x = ox - c->bx + f->margin[3];
            f->y = oy - c->by + f->margin[0];
        }
        npf = 0;
        // clearance
        if (y->style->clear != GAL_CLEAR_NONE) {
            f32 clr = gal_clearance_(c->bfc, y->style->clear) - c->by;
            // the hypothetical position (top border edge) is below the floats?
            if (clr > yy) {
                // clearance: no collapsing with what comes before
                f32 withown = cursor + gal_sres_(pend);   // margins before it, resolved
                (void)withown;
                yy = clr;
                seen = 1;
            }
        }
        b32 cbfc = gal_isbfc_(L, ch) || L->X[ch].replaced;
        f32 avail = cw;
        f32 xoff = 0;
        if (cbfc && c->bfc && c->bfc->n) {
            // a BFC root (or replaced box) goes beside floats, moving down
            // until it fits
            gal_blockwidth_(L, ch, cw, cw);
            f32 need = y->w;
            if (y->style->margin[3].kind != GAL_L_AUTO) need += gal_lenpx_(&y->style->margin[3], cw);
            if (y->style->margin[1].kind != GAL_L_AUTO) need += gal_lenpx_(&y->style->margin[1], cw);
            b32 autow = y->style->width.kind == GAL_L_AUTO;
            for (i32 guard = 0; guard < 10000; guard++) {
                f32 l, r;
                gal_band_(c->bfc, c->by + yy, c->by + yy + 0.01f, c->bx + cl, c->bx + cl + cw, &l, &r);
                if (r - l >= need - 0.01f || (autow && r - l > 0) || (l <= c->bx + cl && r >= c->bx + cl + cw)) {
                    avail = r - l;
                    xoff = l - (c->bx + cl);
                    break;
                }
                f32 nb = gal_nextfloatbottom_(c->bfc, c->by + yy, c->by + yy + 0.01f);
                if (nb >= GAL_INF) break;
                yy = nb - c->by;
            }
        }
        gal_blockwidth_(L, ch, cw, avail);
        y->x = cl + xoff + y->margin[3];
        y->y = yy;
        gal_lc cc;
        gal_zero_(&cc, (iz)sizeof(cc));
        cc.cbw = cw;
        cc.cbh = ccbh;
        cc.bfc = c->bfc;
        cc.bx = c->bx + y->x;
        cc.by = c->by + y->y;
        gal_lbox_(L, ch, &cc);
        y = &L->B[ch];
        if (!cbfc && y->h == 0 && gal_isempty_(L, ch, cw)) {
            // margins collapse through it
            pend = s;
            gal_sjoin_(&pend, ts);
            gal_sadd_(&pend, y->margin[2]);
            if (collapsetop && !seen) y->y = cursor;
            continue;
        }
        if (y->baseline >= 0 && y->kind == GAL_BOX_BLOCK) {
            if (x->baseline < 0) x->baseline = y->y + y->baseline;
            if (L->X[ch].lastbase >= 0) lastbase = y->y + L->X[ch].lastbase;
        } else if (y->baseline >= 0 && x->baseline < 0) x->baseline = y->y + y->baseline;
        seen = 1;
        cursor = y->y + y->h;
        pend = L->X[ch].bstrut;
    }
    // floats still waiting
    for (i32 q = 0; q < npf; q++) {
        gal_box *f = &L->B[pendfloats[q]];
        f32 fw = f->margin[3] + f->w + f->margin[1], fh = f->margin[0] + f->h + f->margin[2];
        f32 ox, oy, fy = c->by + cursor + gal_sres_(pend), clr = gal_clearance_(c->bfc, f->style->clear);
        if (clr > fy) fy = clr;
        gal_placefloat_(L, c->bfc, fw, fh, f->style->float_ == GAL_FLOAT_RIGHT, fy, c->bx + cl, c->bx + cl + cw, &ox, &oy);
        f->x = ox - c->bx + f->margin[3];
        f->y = oy - c->by + f->margin[0];
    }
    X->lastbase = lastbase;
    b32 hauto = x->style->height.kind == GAL_L_AUTO || !gal_lendef_(&x->style->height, cbh);
    gal_len const *mnh = &x->style->min_height;
    b32 minh = mnh->kind == GAL_L_LEN && (mnh->px != 0 || (mnh->haspct && mnh->pct != 0));
    b32 cb = !bfc && !x->border[2] && !x->padding[2] && hauto && !X->hset && !minh;
    *collapsebottom = cb;
    f32 end;
    if (cb && seen) {
        end = cursor;
        X->bstrut = pend;
    } else if (cb && !seen) {
        end = cursor;   // empty: margins collapse through (the parent joins them)
        X->bstrut = pend;
    } else {
        end = cursor + gal_sres_(pend);
        X->bstrut.pos = X->bstrut.neg = 0;
    }
    if (end < top) end = top;
    return end - top;
}
// ----------------------------------------------------------------------
// Layout: the dispatcher, positioning, finishing, queries
// ----------------------------------------------------------------------

static void gal_lflex_(gal_L *L, i32 b, gal_lc const *c, f32 *contenth);
static void gal_ltable_(gal_L *L, i32 b, gal_lc const *c, f32 *contenth);
static void gal_tablefix_(gal_L *L, i32 b);
static void gal_tablecollapse_(gal_L *L, i32 b);
static void gal_lgrid_(gal_L *L, i32 b, gal_lc const *c, f32 *contenth);

// Lay out box b: its width (unless the caller set it), its content, its
// height. Children are positioned relative to b.
static void gal_lbox2_(gal_L *L, i32 b, gal_lc const *c);

// Lay out box b, reusing an earlier result when the same box was laid out
// under the same sizes. Flex, grid and table layouts measure an item (at
// its width, height auto) and then lay it out for real (at a definite
// height); nested containers would repeat that at every level, doubling
// the work per level. Each formatting context root (which floats outside
// cannot affect) keeps one result for each of the two kinds of call, so
// every box is laid out at most twice per distinct size. The box's
// subtree holds the state of its latest actual layout; a cached measure
// only reports sizes.
static void gal_lbox_(gal_L *L, i32 b, gal_lc const *c)
{
    gal_box *x = &L->B[b];
    gal_lb *X = &L->X[b];
    if (!X->wset || X->replaced || !gal_isbfc_(L, b)) {
        X->lc[0].valid = X->lc[1].valid = 0;
        gal_lbox2_(L, b, c);
        return;
    }
    i32 slot = X->hset ? 1 : 0;
    gal_lcache *k = &X->lc[slot];
    f32 h = X->hset ? x->h : 0;
    if (k->valid && k->w == x->w && k->h == h && k->cbw == c->cbw && k->cbh == c->cbh) {
        x->h = k->outh;
        x->baseline = k->baseline;
        X->lastbase = k->lastbase;
        X->bstrut = k->bstrut;
        X->line0 = k->line0;
        X->wset = X->hset = 0;
        return;
    }
    f32 w = x->w;
    gal_lbox2_(L, b, c);
    x = &L->B[b];
    k = &L->X[b].lc[slot];
    k->valid = 1;
    k->w = w;
    k->h = h;
    k->cbw = c->cbw;
    k->cbh = c->cbh;
    k->outh = x->h;
    k->baseline = x->baseline;
    k->lastbase = L->X[b].lastbase;
    k->bstrut = L->X[b].bstrut;
    k->line0 = L->X[b].line0;
}

static void gal_lbox2_(gal_L *L, i32 b, gal_lc const *c)
{
    gal_box *x = &L->B[b];
    gal_lb *X = &L->X[b];
    gal_cstyle const *s = x->style;
    if (!X->wset) {
        gal_edges_(x, c->cbw);
        if (X->replaced) {}
        else if ((x->flags & (GAL_BF_FLOAT | GAL_BF_ABS | GAL_BF_INLINE)) || x->parent < 0 ||
                 (x->parent >= 0 && (L->B[x->parent].kind == GAL_BOX_FLEX || L->B[x->parent].kind == GAL_BOX_GRID ||
                                     L->B[x->parent].kind == GAL_BOX_CUSTOM))) {
            if (x->parent < 0) gal_blockwidth_(L, b, c->cbw, c->cbw);
            else gal_shrinkwidth_(L, b, c->cbw, c->cbw);
        } else gal_blockwidth_(L, b, c->cbw, c->cbw);
    }
    x = &L->B[b];
    if (X->replaced) {
        f32 w, h;
        gal_replacedsizes_(L, b, c->cbw, c->cbh, &w, &h);
        if (X->wset) w = x->w;
        if (X->hset) h = x->h;
        x->w = w;
        x->h = h;
        x->baseline = -1;
        X->bstrut.pos = X->bstrut.neg = 0;
        gal_sadd_(&X->bstrut, x->margin[2]);
        X->wset = X->hset = 0;
        return;
    }
    f32 contenth = 0;
    b32 cbottom = 0;
    gal_bfc own;
    gal_zero_(&own, (iz)sizeof(own));
    own.lasttop = -GAL_INF;
    gal_lc cc = *c;
    b32 bfc = gal_isbfc_(L, b);
    if (bfc) {
        cc.bfc = &own;
        cc.bx = cc.by = 0;
    }
    x->baseline = -1;
    X->lastbase = -1;
    i32 nln0 = L->nln;
    switch (x->kind) {
    case GAL_BOX_FLEX: gal_lflex_(L, b, &cc, &contenth); break;
    case GAL_BOX_GRID: gal_lgrid_(L, b, &cc, &contenth); break;
    case GAL_BOX_TABLE: gal_ltable_(L, b, &cc, &contenth); break;
    case GAL_BOX_CUSTOM: {
        struct gal_ctxx *XX = L->cx->x;
        i32 k = s->display - GAL_DISPLAY_CUSTOM;
        f32 h0 = gal_boxsize_(x, &s->height, c->cbh, 0);
        f32 w = x->w - gal_pbh_(x), h = 0;
        if (XX && k >= 0 && k < XX->ndisp) XX->disp[k].fn(XX->disp[k].ctx, L, b, w, h0 >= 0 ? h0 - gal_pbv_(x) : -1, &w, &h);
        contenth = h;
        break;
    }
    default:
        contenth = gal_lflow_(L, b, &cc, &cbottom);
        break;
    }
    x = &L->B[b];
    // the first line laid out inside (list markers sit beside it): the
    // first of the new lines still current for its container
    X->line0 = -1;
    for (i32 l = nln0; l < L->nln; l++) {
        gal_box *o = &L->B[L->ln[l].box];
        if (l >= o->line && l < o->line + o->nlines) { X->line0 = l; break; }
    }
    // the height
    f32 h;
    if (X->hset) h = x->h;
    else {
        h = gal_boxsize_(x, &s->height, c->cbh, 0);
        if (h < 0 && s->aspect_ratio > 0 && !s->aspect_auto) {
            h = (x->w - gal_pbh_(x)) / s->aspect_ratio + gal_pbv_(x);
            if (s->box_sizing == GAL_BOXSIZING_BORDER_BOX) h = x->w / s->aspect_ratio;
        }
        if (h < 0) {
            f32 ch = contenth;
            if (bfc && x->kind == GAL_BOX_BLOCK) {
                // a BFC root's auto height includes its floats
                f32 top = x->border[0] + x->padding[0];
                for (i32 q = 0; q < own.n; q++) if (own.f[q].y1 - top > ch) ch = own.f[q].y1 - top;
            }
            h = ch + gal_pbv_(x);
        }
        h = gal_clamph_(x, h, c->cbh);
    }
    x->h = h;
    if (cbottom) gal_sadd_(&X->bstrut, x->margin[2]);
    else { X->bstrut.pos = X->bstrut.neg = 0; gal_sadd_(&X->bstrut, x->margin[2]); }
    X->wset = X->hset = 0;
}

// ---- absolute positioning ----

// Position of box b's border box relative to box a (an ancestor through
// relto links, all already final).
static void gal_relpos_(gal_L *L, i32 b, i32 a, f32 *ox, f32 *oy)
{
    f32 x = 0, y = 0;
    i32 q = b;
    for (i32 guard = 0; q >= 0 && q != a && guard < GAL_MAX_DEPTH * 4; guard++) {
        x += L->B[q].x;
        y += L->B[q].y;
        q = L->X[q].relto;
    }
    *ox = x;
    *oy = y;
}

// The containing block of an absolutely positioned box: the nearest
// positioned ancestor (-1: the initial containing block).
static i32 gal_abscb_(gal_L *L, i32 b)
{
    if (L->B[b].style->position == GAL_POSITION_FIXED) return -1;
    for (i32 p = L->B[b].parent; p >= 0; p = L->B[p].parent) {
        if (L->B[p].style->position != GAL_POSITION_STATIC && L->B[p].kind != GAL_BOX_TEXT) return p;
    }
    return -1;
}

static void gal_labs_(gal_L *L, i32 b)
{
    gal_box *x = &L->B[b];
    gal_lb *X = &L->X[b];
    gal_cstyle const *s = x->style;
    i32 cb = gal_abscb_(L, b);
    // the containing block: the padding box of cb, or the viewport
    f32 cbx = 0, cby = 0, cbw = L->icbw, cbh = L->icbh;
    i32 root = 0;
    if (cb >= 0) {
        gal_box *y = &L->B[cb];
        if (y->kind == GAL_BOX_INLINE) {
            // an inline containing block: the box around its first and last
            // fragments (enough for the common single-line case)
            if (y->nfrags > 0) {
                gal_frag *f0 = &L->fr[y->frag], *f1 = &L->fr[y->frag + y->nfrags - 1];
                cbx = f0->x + y->border[3];
                cby = f0->y + y->border[0];
                cbw = f1->x + f1->w - f0->x - y->border[3] - y->border[1];
                cbh = f0->h - y->border[0] - y->border[2];
            }
        } else {
            cbx = y->border[3];
            cby = y->border[0];
            cbw = y->w - y->border[1] - y->border[3];
            cbh = y->h - y->border[0] - y->border[2];
        }
    }
    (void)root;
    // the static position in the containing block's coordinates
    f32 sx = X->sx, sy = X->sy;
    i32 srel = X->srel >= 0 ? X->srel : x->parent;
    if (srel >= 0) {
        f32 ax, ay, bx2 = 0, by2 = 0;
        gal_relpos_(L, srel, -1, &ax, &ay);
        if (cb >= 0) gal_relpos_(L, cb, -1, &bx2, &by2);
        sx += ax - bx2;
        sy += ay - by2;
        if (cb >= 0 && L->B[cb].kind == GAL_BOX_INLINE) { sx -= 0; }
    }
    sx -= cbx;
    sy -= cby;
    gal_edges_(x, cbw);
    b32 la = s->inset[3].kind == GAL_L_AUTO, ra = s->inset[1].kind == GAL_L_AUTO;
    b32 ta = s->inset[0].kind == GAL_L_AUTO, ba = s->inset[2].kind == GAL_L_AUTO;
    f32 left = la ? 0 : gal_lenpx_(&s->inset[3], cbw), right = ra ? 0 : gal_lenpx_(&s->inset[1], cbw);
    f32 top = ta ? 0 : gal_lenpx_(&s->inset[0], cbh), bottom = ba ? 0 : gal_lenpx_(&s->inset[2], cbh);
    b32 mla = s->margin[3].kind == GAL_L_AUTO, mra = s->margin[1].kind == GAL_L_AUTO;
    b32 mta = s->margin[0].kind == GAL_L_AUTO, mba = s->margin[2].kind == GAL_L_AUTO;
    // horizontal (CSS 2.1 10.3.7)
    f32 w;
    if (X->replaced) {
        f32 rw, rh;
        gal_replacedsizes_(L, b, cbw, cbh, &rw, &rh);
        w = rw;
    } else {
        w = gal_boxsize_(x, &s->width, cbw, 1);
        if (w < 0 && !la && !ra && s->width.kind == GAL_L_AUTO) {
            w = cbw - left - right - x->margin[1] - x->margin[3];
            w = gal_clampw_(L, b, w, cbw);
        } else if (w < 0) {
            f32 av = cbw - (la ? 0 : left) - (ra ? 0 : right);
            if (la && !ra) av = cbw - right - (sx > 0 ? 0 : 0);
            gal_shrinkwidth_(L, b, cbw, av);
            w = x->w;
        } else w = gal_clampw_(L, b, w, cbw);
    }
    f32 xx;
    if (la && ra) xx = sx + x->margin[3];
    else if (la) xx = cbw - right - x->margin[1] - w;
    else if (ra || (!mla && !mra)) xx = left + x->margin[3];
    else {
        f32 rest = cbw - left - right - w;
        if (mla && mra) {
            f32 m = rest / 2;
            if (m < 0) m = 0;
            x->margin[3] = m;
            x->margin[1] = rest - m;
        } else if (mla) x->margin[3] = rest - x->margin[1];
        else x->margin[1] = rest - x->margin[3];
        xx = left + x->margin[3];
    }
    x->w = w;
    X->wset = 1;
    // lay out the content at that width, then the vertical placement
    gal_lc c;
    gal_zero_(&c, (iz)sizeof(c));
    c.cbw = cbw;
    c.cbh = cbh;
    f32 hspec = X->replaced ? -1 : gal_boxsize_(x, &s->height, cbh, 0);
    if (hspec < 0 && !ta && !ba && s->height.kind == GAL_L_AUTO && !X->replaced) {
        hspec = cbh - top - bottom - x->margin[0] - x->margin[2];
        hspec = gal_clamph_(x, hspec, cbh);
        x->h = hspec;
        X->hset = 1;
    }
    gal_lbox_(L, b, &c);
    x = &L->B[b];
    f32 h = x->h, yy;
    if (ta && ba) yy = sy + x->margin[0];
    else if (ta) yy = cbh - bottom - x->margin[2] - h;
    else if (ba || (!mta && !mba)) yy = top + x->margin[0];
    else {
        f32 rest = cbh - top - bottom - h;
        if (mta && mba) { x->margin[0] = rest / 2; x->margin[2] = rest - rest / 2; }
        else if (mta) x->margin[0] = rest - x->margin[2];
        else x->margin[2] = rest - x->margin[0];
        yy = top + x->margin[0];
    }
    x->x = xx + cbx;
    x->y = yy + cby;
    X->relto = cb;
}

// ---- finishing ----

// Relative and sticky offsets (sticky: as at scroll 0, which mostly means
// none; galley documents it as relative positioning with no offset).
static void gal_reloffset_(gal_L *L, i32 b)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    if (s->position != GAL_POSITION_RELATIVE) return;
    i32 p = x->parent;
    f32 cbw = p >= 0 ? L->B[p].w - gal_pbh_(&L->B[p]) : L->icbw;
    f32 cbh = p >= 0 ? L->B[p].h - gal_pbv_(&L->B[p]) : L->icbh;
    f32 dx = 0, dy = 0;
    if (s->inset[3].kind != GAL_L_AUTO) dx = gal_lenpx_(&s->inset[3], cbw);
    else if (s->inset[1].kind != GAL_L_AUTO) dx = -gal_lenpx_(&s->inset[1], cbw);
    if (s->inset[0].kind != GAL_L_AUTO) {
        if (gal_lendef_(&s->inset[0], p >= 0 && L->B[p].style->height.kind == GAL_L_AUTO ? -1 : cbh)) dy = gal_lenpx_(&s->inset[0], cbh);
    } else if (s->inset[2].kind != GAL_L_AUTO) {
        if (gal_lendef_(&s->inset[2], p >= 0 && L->B[p].style->height.kind == GAL_L_AUTO ? -1 : cbh)) dy = -gal_lenpx_(&s->inset[2], cbh);
    }
    if (x->kind == GAL_BOX_INLINE) {
        for (i32 f = x->frag; f < x->frag + x->nfrags; f++) { L->fr[f].x += dx; L->fr[f].y += dy; }
        // its content moves with it: runs and atomics inside it
        L->X[b].sx = dx;
        L->X[b].sy = dy;
        return;
    }
    x->x += dx;
    x->y += dy;
}

// Make every position absolute (page coordinates), in tree order.
static void gal_finish_(gal_L *L)
{
    // drop lines (and their runs and fragments) left by earlier layouts of
    // boxes laid out again (flex and grid measure, then lay out)
    {
        i32 *map = NEW(L->t, L->nln + 1, i32), k = 0;
        for (i32 l = 0; l < L->nln; l++) {
            gal_box *o = &L->B[L->ln[l].box];
            b32 keep = l >= o->line && l < o->line + o->nlines;
            map[l] = keep ? k : -1;
            if (keep) L->ln[k++] = L->ln[l];
        }
        for (i32 b = 0; b < L->nb; b++) {
            gal_box *o = &L->B[b];
            if (o->nlines > 0) o->line = map[o->line];
        }
        L->nln = k;
        k = 0;
        for (i32 r = 0; r < L->nrn; r++) {
            i32 l = L->rn[r].line;
            if (l < 0 || map[l] < 0) continue;
            L->rn[k] = L->rn[r];
            L->rn[k++].line = map[l];
        }
        L->nrn = k;
        k = 0;
        for (i32 f = 0; f < L->nfr; f++) {
            i32 l = L->fr[f].line;
            if (l < 0 || map[l] < 0) continue;
            L->fr[k] = L->fr[f];
            L->fr[k++].line = map[l];
        }
        L->nfr = k;
    }
    // fragments per inline box, runs per text box
    for (i32 f = 0; f < L->nfr; f++) {
        gal_box *y = &L->B[L->fr[f].box];
        if (y->nfrags == 0) y->frag = f;
        y->nfrags++;
    }
    for (i32 r = 0; r < L->nrn; r++) {
        gal_box *y = &L->B[L->rn[r].box];
        if (y->nruns == 0) y->run = r;
        y->nruns++;
    }
    // relative offsets (inline boxes shift their fragments)
    for (i32 b = 0; b < L->nb; b++) {
        L->X[b].sx = L->X[b].sy = 0;
        if (L->B[b].parent >= 0 || b == 0) gal_reloffset_(L, b);
    }
    // absolute positions: preorder walk with an explicit stack
    i32 *stk = NEW(L->t, L->nb + 1, i32);
    f32 *ax = NEW(L->t, L->nb + 1, f32), *ay = NEW(L->t, L->nb + 1, f32);
    u8 *done = NEW(L->t, L->nb + 1, u8);
    // inline boxes' relative shifts apply to everything inside them
    f32 *ix = NEW(L->t, L->nb + 1, f32), *iy = NEW(L->t, L->nb + 1, f32);
    i32 sp = 0;
    if (L->nb) stk[sp++] = 0;
    while (sp) {
        i32 b = stk[--sp];
        gal_box *x = &L->B[b];
        i32 r = L->X[b].relto;
        f32 px = 0, py = 0, sx = 0, sy = 0;
        if (r >= 0) { px = ax[r]; py = ay[r]; }
        if (x->parent >= 0) { sx = ix[x->parent]; sy = iy[x->parent]; }
        if (x->flags & GAL_BF_ABS) { sx = sy = 0; }
        ix[b] = sx + (x->kind == GAL_BOX_INLINE ? L->X[b].sx : 0);
        iy[b] = sy + (x->kind == GAL_BOX_INLINE ? L->X[b].sy : 0);
        if (x->kind == GAL_BOX_INLINE || x->kind == GAL_BOX_TEXT) {
            // positioned by fragments; children are relative to the block
            ax[b] = px;
            ay[b] = py;
        } else {
            x->x += px + sx;
            x->y += py + sy;
            ax[b] = x->x;
            ay[b] = x->y;
        }
        done[b] = 1;
        // children in reverse so they pop in order
        for (i32 c = x->last; c >= 0; c = L->B[c].prev) {
            // inline and text boxes are relative to their block container
            if (L->B[c].kind == GAL_BOX_INLINE || L->B[c].kind == GAL_BOX_TEXT || L->B[c].kind == GAL_BOX_BR ||
                ((L->B[c].flags & GAL_BF_INLINE) && x->kind == GAL_BOX_INLINE)) {
                // relative to the nearest block ancestor
                i32 blk = b;
                while (blk >= 0 && (L->B[blk].kind == GAL_BOX_INLINE)) blk = L->B[blk].parent;
                if (!(L->B[c].flags & GAL_BF_ABS) && !(L->B[c].flags & GAL_BF_FLOAT)) L->X[c].relto = blk;
            }
            if ((L->B[c].flags & GAL_BF_FLOAT) && x->kind == GAL_BOX_INLINE) {
                i32 blk = b;
                while (blk >= 0 && L->B[blk].kind == GAL_BOX_INLINE) blk = L->B[blk].parent;
                L->X[c].relto = blk;
            }
            stk[sp++] = c;
        }
    }
    // lines, fragments, runs: relative to their block container
    for (i32 l = 0; l < L->nln; l++) {
        gal_line *ln = &L->ln[l];
        ln->x += ax[ln->box];
        ln->y += ay[ln->box];
        ln->baseline += ay[ln->box];
    }
    for (i32 f = 0; f < L->nfr; f++) {
        gal_frag *fr = &L->fr[f];
        i32 blk = L->ln[fr->line].box;
        fr->x += ax[blk];
        fr->y += ay[blk];
        // nested relative inline offsets of the box's ancestors
        i32 pb = L->B[fr->box].parent;
        if (pb >= 0) { fr->x += ix[pb]; fr->y += iy[pb]; }
    }
    for (i32 r = 0; r < L->nrn; r++) {
        gal_run *rn = &L->rn[r];
        i32 blk = L->ln[rn->line].box;
        f32 dx = ax[blk], dy = ay[blk];
        i32 pb = L->B[rn->box].parent;
        if (pb >= 0 && L->B[rn->box].kind != GAL_BOX_MARKER) { dx += ix[pb]; dy += iy[pb]; }
        rn->x += dx;
        rn->y += dy;
        rn->baseline += dy;
    }
    // inline, text and br boxes: the union of their pieces
    for (i32 b = L->nb - 1; b >= 0; b--) {
        gal_box *x = &L->B[b];
        if (x->kind == GAL_BOX_BR) continue;
        if (x->kind != GAL_BOX_INLINE && x->kind != GAL_BOX_TEXT) continue;
        f32 x0 = GAL_INF, y0 = GAL_INF, x1 = -GAL_INF, y1 = -GAL_INF;
        if (x->kind == GAL_BOX_INLINE) {
            for (i32 f = x->frag; f < x->frag + x->nfrags; f++) {
                gal_frag *fr = &L->fr[f];
                if (fr->x < x0) x0 = fr->x;
                if (fr->y < y0) y0 = fr->y;
                if (fr->x + fr->w > x1) x1 = fr->x + fr->w;
                if (fr->y + fr->h > y1) y1 = fr->y + fr->h;
            }
            // block-level boxes inside it make it span them
            for (i32 c = x->first; c >= 0; c = L->B[c].next) {
                gal_box *y = &L->B[c];
                if (!(y->flags & GAL_BF_INLINE) && !(y->flags & (GAL_BF_ABS | GAL_BF_FLOAT)) && y->kind != GAL_BOX_TEXT) {
                    if (y->x - y->margin[3] < x0) x0 = y->x - y->margin[3];
                    if (y->y < y0) y0 = y->y;
                    if (y->x + y->w + y->margin[1] > x1) x1 = y->x + y->w + y->margin[1];
                    if (y->y + y->h > y1) y1 = y->y + y->h;
                }
            }
        } else {
            for (i32 r = x->run; r < x->run + x->nruns; r++) {
                gal_run *rn = &L->rn[r];
                if (rn->x < x0) x0 = rn->x;
                if (rn->y < y0) y0 = rn->y;
                if (rn->x + rn->w > x1) x1 = rn->x + rn->w;
                if (rn->y + rn->h > y1) y1 = rn->y + rn->h;
            }
        }
        if (x0 > x1) { x->x = x->y = x->w = x->h = 0; continue; }
        x->x = x0; x->y = y0; x->w = x1 - x0; x->h = y1 - y0;
    }
    (void)done;
}

// Scrollable overflow: each box's padding box united with its
// descendants' border boxes (in reverse tree order, children first).
static void gal_overflow_(gal_L *L)
{
    for (i32 b = 0; b < L->nb; b++) {
        gal_box *x = &L->B[b];
        x->ox = x->x + x->border[3];
        x->oy = x->y + x->border[0];
        x->ow = x->w - x->border[1] - x->border[3];
        x->oh = x->h - x->border[0] - x->border[2];
    }
    for (i32 b = L->nb - 1; b > 0; b--) {
        gal_box *x = &L->B[b];
        i32 p = x->parent;
        if (p < 0) continue;
        gal_box *y = &L->B[p];
        f32 x0 = x->x, y0 = x->y, x1 = x->x + x->w, y1 = x->y + x->h;
        if (!(x->flags & GAL_BF_SCROLL)) {
            if (x->ox < x0) x0 = x->ox;
            if (x->oy < y0) y0 = x->oy;
            if (x->ox + x->ow > x1) x1 = x->ox + x->ow;
            if (x->oy + x->oh > y1) y1 = x->oy + x->oh;
        }
        if (x0 < y->ox) { y->ow += y->ox - x0; y->ox = x0; }
        if (y0 < y->oy) { y->oh += y->oy - y0; y->oy = y0; }
        if (x1 > y->ox + y->ow) y->ow = x1 - y->ox;
        if (y1 > y->oy + y->oh) y->oh = y1 - y->oy;
    }
}

// Renumber boxes in tree order (preorder), fixing every reference.
static void gal_renumber_(gal_L *L)
{
    i32 n = L->nb;
    i32 *map = NEW(L->t, n + 1, i32), *order = NEW(L->t, n + 1, i32);
    for (i32 q = 0; q < n; q++) map[q] = -1;
    i32 k = 0;
    // preorder via links
    i32 c = n ? 0 : -1;
    while (c >= 0) {
        map[c] = k;
        order[k++] = c;
        if (L->B[c].first >= 0) { c = L->B[c].first; continue; }
        while (c >= 0 && L->B[c].next < 0) c = L->B[c].parent;
        if (c >= 0) c = L->B[c].next;
    }
    gal_box *nb = NEW(L->t, k + 1, gal_box);
    for (i32 q = 0; q < k; q++) {
        gal_box y = L->B[order[q]];
        y.parent = y.parent >= 0 ? map[y.parent] : -1;
        y.first = y.first >= 0 ? map[y.first] : -1;
        y.last = y.last >= 0 ? map[y.last] : -1;
        y.next = y.next >= 0 ? map[y.next] : -1;
        y.prev = y.prev >= 0 ? map[y.prev] : -1;
        nb[q] = y;
    }
    for (i32 q = 0; q < L->nln; q++) L->ln[q].box = map[L->ln[q].box];
    for (i32 q = 0; q < L->nfr; q++) L->fr[q].box = map[L->fr[q].box];
    for (i32 q = 0; q < L->nrn; q++) L->rn[q].box = map[L->rn[q].box];
    L->B = nb;
    L->nb = k;
}

// ---- the entry point ----

typedef struct { gal_t *t; gal_doc *d; gal_media const *m; gal_L *L; } gal_layoutarg;

// Mark block containers with inline content, wrap mixed content in
// anonymous blocks, and collect inline items (processing text).
static void gal_prepare_(gal_L *L)
{
    i32 n = L->nb;
    for (i32 b = 0; b < n; b++) {
        gal_box *x = &L->B[b];
        if (x->kind == GAL_BOX_BLOCK || x->kind == GAL_BOX_FLEX || x->kind == GAL_BOX_GRID || x->kind == GAL_BOX_CUSTOM) gal_fixkids_(L, b);
        else if (x->kind == GAL_BOX_TABLE && (x->style->display == GAL_DISPLAY_TABLE || x->style->display == GAL_DISPLAY_INLINE_TABLE)) {
            gal_tablefix_(L, b);
            gal_tablecollapse_(L, b);
        }
    }
    for (i32 b = 0; b < L->nb; b++) {
        gal_box *x = &L->B[b];
        if (x->kind != GAL_BOX_BLOCK || x->parent < -1) continue;
        if (x->parent < 0 && b != 0) continue;   // dropped boxes
        b32 inl = 0;
        for (i32 c = x->first; c >= 0; c = L->B[c].next) {
            gal_box *y = &L->B[c];
            if (y->kind == GAL_BOX_MARKER) continue;
            if ((y->flags & GAL_BF_INLINE) || y->kind == GAL_BOX_TEXT || y->kind == GAL_BOX_BR) { inl = 1; break; }
        }
        if (!inl) {
            // block containers with only floats and abs boxes, or inside
            // marker only: no inline content
            b32 onlyoof = 1, any = 0;
            for (i32 c = x->first; c >= 0; c = L->B[c].next) {
                if (L->B[c].kind == GAL_BOX_MARKER) continue;
                any = 1;
                if (!gal_isoof_(&L->B[c])) onlyoof = 0;
            }
            if (!(any && onlyoof)) {
                // an inside marker alone still makes a line
                b32 im = 0;
                for (i32 c = x->first; c >= 0; c = L->B[c].next)
                    if (L->B[c].kind == GAL_BOX_MARKER && L->B[c].style->list_style_position == GAL_LISTPOS_INSIDE) im = 1;
                if (!im) continue;
            }
        }
        L->X[b].ifc = 1;
        gal_ifcitems_(L, b);
    }
}

// Measure all text: one job per 256 text boxes, in parallel.
static void gal_measureall_(gal_L *L)
{
    i32 *list = NEW(L->t, L->nb + 1, i32), n = 0;
    for (i32 b = 0; b < L->nb; b++) if (L->X[b].npc && (L->B[b].kind == GAL_BOX_TEXT || L->B[b].kind == GAL_BOX_MARKER)) list[n++] = b;
    gal_measurejob J = {L, list, n, 0};
    i32 nj = (n + 255) / 256;
    gal_ctx *cx = L->cx;
    if (cx->workers.run && nj > 1) cx->workers.run(cx->workers.ctx, nj, gal_measurejob_, &J);
    else for (i32 q = 0; q < nj; q++) gal_measurejob_(&J, q, 0);
}

// Outside list markers: beside the first line of the list item.
static void gal_markers_(gal_L *L, i32 b, i32 lines0, i32 lines1)
{
    gal_box *li = &L->B[b];
    i32 m = -1;
    for (i32 c = li->first; c >= 0; c = L->B[c].next) if (L->B[c].kind == GAL_BOX_MARKER) { m = c; break; }
    if (m < 0 || L->B[m].style->list_style_position == GAL_LISTPOS_INSIDE) return;
    gal_box *mk = &L->B[m];
    gal_lb *MX = &L->X[m];
    f32 w = 0;
    for (i32 p = 0; p < MX->npc; p++) w += L->pc[MX->pc + p].w;
    f32 a, d, lh;
    gal_boxmetrics_(L, mk->style, &a, &d, &lh);
    // the first line inside the item, in the item's coordinates
    f32 basey = li->border[0] + li->padding[0] + a, lx = li->border[3] + li->padding[3];
    i32 line = -1;
    if (lines1 > lines0) {
        line = lines0;
        gal_line *ln = &L->ln[line];
        f32 ox, oy;
        gal_relpos_(L, ln->box, b, &ox, &oy);
        basey = ln->baseline + oy;
        (void)ox;
    }
    mk->x = lx - w;
    mk->y = basey - a;
    mk->w = w;
    mk->h = a + d;
    if (line < 0) return;
    // a run for its text, relative to the first line's container
    gal_run *r = PUSH(L->t, L->rn, L->nrn, L->crn);
    f32 ox, oy;
    gal_relpos_(L, L->ln[line].box, b, &ox, &oy);
    r->box = m;
    r->line = line;
    r->node = -1;
    r->text = MX->text;
    r->x = mk->x - ox;
    r->y = mk->y - oy;
    r->w = w;
    r->h = a + d;
    r->baseline = basey - oy;
    r->font = mk->style->font;
    r->size = mk->style->font_size;
}

static void gal_layout_job_(void *arg)
{
    gal_layoutarg *A = (gal_layoutarg *)arg;
    gal_doc *d = A->d;
    gal_L *L = NEW(A->t, 1, gal_L);
    A->L = L;
    L->t = A->t;
    L->d = d;
    L->cx = d->cx;
    L->m = A->m;
    L->icbw = A->m->width;
    L->icbh = A->m->height;
    if (d->arena->grow) {
        L->scratch.grow = d->arena->grow;
        L->scratch.drop = d->arena->drop;
        L->scratch.ctx = d->arena->ctx;
        L->hasscratch = 1;
    }
    gal_buildboxes_(L);
    if (!L->nb) {
        d->boxes = 0; d->nboxes = 0; d->lines = 0; d->nlines = 0; d->runs = 0; d->nruns = 0; d->frags = 0; d->nfrags = 0;
        return;
    }
    gal_prepare_(L);
    gal_measureall_(L);
    // the root: the initial containing block is the viewport
    gal_lc c;
    gal_zero_(&c, (iz)sizeof(c));
    c.cbw = L->icbw;
    c.cbh = L->icbh;
    gal_box *root = &L->B[0];
    gal_edges_(root, L->icbw);
    root->x = root->margin[3];
    root->y = root->margin[0];
    gal_lbox_(L, 0, &c);
    L->X[0].relto = -1;
    // markers after their items are laid out: find each item's lines
    for (i32 b = 0; b < L->nb; b++) {
        gal_box *x = &L->B[b];
        if (x->style && (x->style->display == GAL_DISPLAY_LIST_ITEM) && x->kind != GAL_BOX_MARKER && x->kind != GAL_BOX_TEXT) {
            i32 first = L->X[b].line0;
            gal_markers_(L, b, first, first >= 0 ? first + 1 : first);
        }
    }
    // absolutely positioned boxes, outermost first (tree order)
    for (i32 b = 0; b < L->nb; b++) {
        gal_box *x = &L->B[b];
        if (!(x->flags & GAL_BF_ABS)) continue;
        b32 attached = 1;
        for (i32 q = b; q > 0; q = L->B[q].parent) if (L->B[q].parent < 0) { attached = 0; break; }
        if (!attached) continue;
        gal_labs_(L, b);
    }
    gal_finish_(L);
    gal_overflow_(L);
    gal_renumber_(L);
    d->boxes = L->B; d->nboxes = L->nb;
    d->lines = L->ln; d->nlines = L->nln;
    d->runs = L->rn; d->nruns = L->nrn;
    d->frags = L->fr; d->nfrags = L->nfr;
}

int32_t gal_layout(gal_doc *d, gal_media const *m)
{
    if (!d || d->failed || !m || !d->styles) return 0;
    gal_t t;
    gal_zero_(&t, (iz)sizeof(t));
    t.cx = d->cx;
    t.arena = d->arena;
    t.doc = d;
    gal_layoutarg a = {&t, d, m, 0};
    b32 ok = gal_run_(&t, &d->cx->host, gal_layout_job_, &a);
    if (a.L && a.L->hasscratch) gal_freechain(&a.L->scratch);
    if (!ok) {
        d->failed = 1;
        d->boxes = 0;
        d->nboxes = 0;
        gal_diag_(&t, GAL_D_OOM, S("gal_layout"), S(""), -1);
        return 0;
    }
    return 1;
}

int32_t gal_box_of(gal_doc *d, int32_t node)
{
    if (!d || !d->boxes) return -1;
    for (i32 b = 0; b < d->nboxes; b++) {
        gal_box const *x = &d->boxes[b];
        if (x->node == node && !(x->flags & GAL_BF_ANON) && !x->pseudo) return b;
    }
    return -1;
}

int32_t gal_hit(gal_doc *d, float px, float py)
{
    if (!d || !d->boxes) return 0;
    // later boxes in tree order paint over earlier ones; positioned boxes
    // over in-flow ones (z-index orders positioned boxes among themselves)
    i32 best = -1, bestz = -2147483647 - 1;
    b32 bestpos = 0;
    for (i32 b = 0; b < d->nboxes; b++) {
        gal_box const *x = &d->boxes[b];
        if (x->style && x->style->visibility != GAL_VISIBILITY_VISIBLE) continue;
        if (x->style && x->style->pointer_events == GAL_POINTEREVENTS_NONE) continue;
        b32 in = 0;
        if (x->kind == GAL_BOX_INLINE) {
            for (i32 f = x->frag; f < x->frag + x->nfrags && !in; f++) {
                gal_frag const *fr = &d->frags[f];
                in = px >= fr->x && px < fr->x + fr->w && py >= fr->y && py < fr->y + fr->h;
            }
        } else if (x->kind == GAL_BOX_TEXT) {
            for (i32 r = x->run; r < x->run + x->nruns && !in; r++) {
                gal_run const *rn = &d->runs[r];
                in = px >= rn->x && px < rn->x + rn->w && py >= rn->y && py < rn->y + rn->h;
            }
        } else {
            in = px >= x->x && px < x->x + x->w && py >= x->y && py < x->y + x->h;
        }
        if (!in) continue;
        b32 pos = x->style && x->style->position != GAL_POSITION_STATIC;
        i32 z = pos && x->style && !x->style->z_auto ? x->style->z_index : 0;
        if (best < 0 || (pos && (!bestpos || z >= bestz)) || (!pos && !bestpos) || (!pos && bestpos && 0)) {
            best = b;
            bestpos = pos;
            bestz = z;
        }
    }
    if (best < 0) return 0;
    gal_box const *x = &d->boxes[best];
    // anonymous boxes answer with their element; text with its node
    return x->node > 0 ? x->node : 0;
}

ptrdiff_t gal_dump_layout(gal_doc *d, char *buf, ptrdiff_t cap)
{
    gal_out o = {buf, cap < 0 ? 0 : cap, 0};
    if (!d || !d->boxes) return 0;
    static char const *const kinds[] = {"block", "inline", "text", "flex", "grid", "table", "replaced", "br", "marker", "custom"};
    for (i32 b = 0; b < d->nboxes; b++) {
        gal_box const *x = &d->boxes[b];
        i32 depth = 0;
        for (i32 p = x->parent; p >= 0; p = d->boxes[p].parent) depth++;
        for (i32 q = 0; q < depth; q++) gal_out_(&o, "  ", 2);
        gal_outz_(&o, kinds[x->kind < 10 ? x->kind : 0]);
        if (x->node > 0 && d->nodes[x->node].type == GAL_ELEMENT) {
            gal_outz_(&o, " <");
            gal_outs_(&o, gal_atom_name(d, d->nodes[x->node].name));
            gal_outz_(&o, ">");
        }
        if (x->flags & GAL_BF_ANON) gal_outz_(&o, " anon");
        if (x->pseudo == GAL_PSEUDO_BEFORE) gal_outz_(&o, " ::before");
        if (x->pseudo == GAL_PSEUDO_AFTER) gal_outz_(&o, " ::after");
        gal_outz_(&o, " ");
        gal_outnum_(&o, x->x); gal_outz_(&o, ","); gal_outnum_(&o, x->y); gal_outz_(&o, " ");
        gal_outnum_(&o, x->w); gal_outz_(&o, "x"); gal_outnum_(&o, x->h);
        gal_outz_(&o, "\n");
        for (i32 r = x->run; r < x->run + x->nruns; r++) {
            gal_run const *rn = &d->runs[r];
            for (i32 q = 0; q <= depth; q++) gal_out_(&o, "  ", 2);
            gal_outz_(&o, "run \"");
            gal_outs_(&o, rn->text);
            gal_outz_(&o, "\" ");
            gal_outnum_(&o, rn->x); gal_outz_(&o, ","); gal_outnum_(&o, rn->y); gal_outz_(&o, " ");
            gal_outnum_(&o, rn->w); gal_outz_(&o, "x"); gal_outnum_(&o, rn->h);
            gal_outz_(&o, "\n");
        }
    }
    return o.len;
}

// ---- custom display types ----

void gal_layout_child(gal_lctx *L, int32_t box, float availw, float availh, float *w, float *h)
{
    if (!L || box < 0 || box >= L->nb) return;
    gal_lc c;
    gal_zero_(&c, (iz)sizeof(c));
    c.cbw = availw;
    c.cbh = availh;
    gal_lbox_(L, box, &c);
    gal_box *x = &L->B[box];
    if (w) *w = x->margin[3] + x->w + x->margin[1];
    if (h) *h = x->margin[0] + x->h + x->margin[2];
}

int32_t gal_child_first(gal_lctx *L, int32_t box)
{
    if (!L || box < 0 || box >= L->nb) return -1;
    i32 c = L->B[box].first;
    while (c >= 0 && L->B[c].kind == GAL_BOX_MARKER) c = L->B[c].next;
    return c;
}

int32_t gal_child_next(gal_lctx *L, int32_t box)
{
    if (!L || box < 0 || box >= L->nb) return -1;
    i32 c = L->B[box].next;
    while (c >= 0 && L->B[c].kind == GAL_BOX_MARKER) c = L->B[c].next;
    return c;
}

gal_cstyle const *gal_lbox_style(gal_lctx *L, int32_t box)
{
    if (!L || box < 0 || box >= L->nb) return 0;
    return L->B[box].style;
}

void gal_place_child(gal_lctx *L, int32_t box, float x, float y)
{
    if (!L || box < 0 || box >= L->nb) return;
    gal_box *b = &L->B[box], *p = b->parent >= 0 ? &L->B[b->parent] : 0;
    b->x = x + b->margin[3] + (p ? p->border[3] + p->padding[3] : 0);
    b->y = y + b->margin[0] + (p ? p->border[0] + p->padding[0] : 0);
}

// ---- flex and grid (first versions: laid out as blocks) ----

static void gal_flexintrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc)
{
    gal_box *x = &L->B[b];
    f32 mn = 0, mx = 0;
    b32 row = x->style->flex_direction == GAL_FLEXDIR_ROW || x->style->flex_direction == GAL_FLEXDIR_ROW_REVERSE;
    for (i32 c = x->first; c >= 0; c = L->B[c].next) {
        gal_box *y = &L->B[c];
        if (y->flags & GAL_BF_ABS) continue;
        f32 a, cc;
        gal_intrinsic_(L, c, &a, &cc);
        gal_edges_(y, 0);
        f32 m = y->margin[1] + y->margin[3];
        if (row) { mx += cc + m; if (x->style->flex_wrap == GAL_FLEXWRAP_NOWRAP) mn += a + m; else if (a + m > mn) mn = a + m; }
        else { if (cc + m > mx) mx = cc + m; if (a + m > mn) mn = a + m; }
    }
    *minc = mn;
    *maxc = mx;
}


// ----------------------------------------------------------------------
// Layout: flexbox (CSS Flexible Box Layout 1, section 9)
// ----------------------------------------------------------------------

typedef struct {
    i32 box;
    f32 base;            // flex base size (border box, main axis)
    f32 hypo;            // hypothetical main size (base clamped)
    f32 minm, maxm;      // min and max main sizes (border box)
    f32 target;          // the resolved main size
    f32 mstart, mend;    // main-axis margins (auto: 0 until aligned)
    f32 cstart, cend;    // cross-axis margins
    u8  amstart, amend, acstart, acend;   // auto margins
    u8  frozen;
    f32 cross;           // the cross size (border box)
    f32 base_line;       // baseline offset from the item's margin-box top (cross axis = vertical)
    i32 align;           // the used align-self
    i32 order;
} gal_fitem;

// Lay a box out at a given border-box size (h < 0: auto height); the
// result is cached for BFC roots laid out again under the same sizes.
static void gal_lsized_(gal_L *L, i32 b, f32 w, f32 h, f32 cbw, f32 cbh)
{
    gal_box *x = &L->B[b];
    x->w = w;
    L->X[b].wset = 1;
    if (h >= 0) { x->h = h; L->X[b].hset = 1; }
    gal_lc c;
    gal_zero_(&c, (iz)sizeof(c));
    c.cbw = cbw;
    c.cbh = cbh;
    gal_lbox_(L, b, &c);
}

// The item's preferred cross size (border box) for a row container when
// its height is auto: laid out at its main size.
static void gal_flexitems_order_(gal_fitem *v, i32 n)
{
    // stable insertion sort by order (few items reorder)
    for (i32 i = 1; i < n; i++) {
        gal_fitem t = v[i];
        i32 j = i;
        while (j > 0 && v[j-1].order > t.order) { v[j] = v[j-1]; j--; }
        v[j] = t;
    }
}

static i32 gal_flexalign_(gal_cstyle const *cs, gal_cstyle const *is)
{
    i32 a = is->align_self & 0x1f;
    if (a == GAL_ALIGN_AUTO) a = cs->align_items & 0x1f;
    if (a == GAL_ALIGN_NORMAL) a = GAL_ALIGN_STRETCH;
    return a;
}

static void gal_lflex_(gal_L *L, i32 b, gal_lc const *c, f32 *contenth)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    b32 row = s->flex_direction == GAL_FLEXDIR_ROW || s->flex_direction == GAL_FLEXDIR_ROW_REVERSE;
    b32 rev = s->flex_direction == GAL_FLEXDIR_ROW_REVERSE || s->flex_direction == GAL_FLEXDIR_COLUMN_REVERSE;
    b32 wrap = s->flex_wrap != GAL_FLEXWRAP_NOWRAP, wraprev = s->flex_wrap == GAL_FLEXWRAP_WRAP_REVERSE;
    if (row && s->direction == GAL_DIRECTION_RTL) rev = !rev;
    f32 cw = x->w - gal_pbh_(x);
    f32 hdef = L->X[b].hset ? x->h : gal_boxsize_(x, &s->height, c->cbh, 0);
    f32 ch = hdef >= 0 ? hdef - gal_pbv_(x) : -1;   // definite content height, or -1
    if (ch >= 0) {
        f32 mn = gal_boxsize_(x, &s->min_height, c->cbh, 0), mx = gal_boxsize_(x, &s->max_height, c->cbh, 0);
        f32 hh = ch + gal_pbv_(x);
        if (mx >= 0 && hh > mx) hh = mx;
        if (mn >= 0 && hh < mn) hh = mn;
        ch = hh - gal_pbv_(x);
    }
    f32 cl = x->border[3] + x->padding[3], ct = x->border[0] + x->padding[0];
    f32 mainsize = row ? cw : ch;               // -1: indefinite
    f32 crosssize = row ? ch : cw;
    f32 rowgap = s->row_gap.kind == GAL_L_NORMAL ? 0 : gal_lenpx_(&s->row_gap, ch >= 0 ? ch : 0);
    f32 colgap = s->column_gap.kind == GAL_L_NORMAL ? 0 : gal_lenpx_(&s->column_gap, cw);
    f32 maingap = row ? colgap : rowgap, crossgap = row ? rowgap : colgap;
    // items
    i32 n = 0;
    for (i32 q = x->first; q >= 0; q = L->B[q].next) if (!(L->B[q].flags & GAL_BF_ABS)) n++;
    gal_fitem *it = NEW(L->t, n + 1, gal_fitem);
    n = 0;
    for (i32 q = x->first; q >= 0; q = L->B[q].next) {
        gal_box *y = &L->B[q];
        if (y->flags & GAL_BF_ABS) {
            L->X[q].sx = cl;
            L->X[q].sy = ct;
            L->X[q].srel = b;
            continue;
        }
        it[n].box = q;
        it[n].order = y->style->order;
        n++;
    }
    gal_flexitems_order_(it, n);
    // per item: margins, base size, min and max
    for (i32 k = 0; k < n; k++) {
        gal_fitem *f = &it[k];
        gal_box *y = &L->B[f->box];
        gal_cstyle const *ys = y->style;
        gal_edges_(y, cw);
        // margins in main and cross terms (top right bottom left)
        i32 ms = row ? 3 : 0, me = row ? 1 : 2, cs0 = row ? 0 : 3, ce = row ? 2 : 1;
        f->mstart = y->margin[ms]; f->mend = y->margin[me];
        f->cstart = y->margin[cs0]; f->cend = y->margin[ce];
        f->amstart = ys->margin[ms].kind == GAL_L_AUTO;
        f->amend = ys->margin[me].kind == GAL_L_AUTO;
        f->acstart = ys->margin[cs0].kind == GAL_L_AUTO;
        f->acend = ys->margin[ce].kind == GAL_L_AUTO;
        f->align = gal_flexalign_(s, ys);
        f32 pbm = row ? gal_pbh_(y) : gal_pbv_(y);
        f32 mbasis = row ? cw : ch;
        // flex basis
        gal_len const *fb = &ys->flex_basis;
        f32 base = -1;
        if (fb->kind != GAL_L_AUTO && fb->kind != GAL_L_CONTENT) base = gal_boxsize_(y, fb, mbasis, row);
        if (base < 0 && fb->kind == GAL_L_AUTO) base = row ? gal_wsize_(L, f->box, &ys->width, cw, cw) : gal_boxsize_(y, &ys->height, mbasis, 0);
        if (base < 0 && !row && fb->kind == GAL_L_AUTO && ys->aspect_ratio > 0 && !ys->aspect_auto) {
            f32 wv = gal_boxsize_(y, &ys->width, cw, 1);
            if (wv >= 0) base = wv / ys->aspect_ratio;
        }
        if (base < 0) {
            // content: max-content (rows) or the laid-out height (columns)
            if (row) {
                f32 mn, mx;
                gal_intrinsic_(L, f->box, &mn, &mx);
                base = fb->kind == GAL_L_CONTENT ? L->X[f->box].cmaxc : mx;
                if (L->X[f->box].replaced) {
                    f32 rw, rh;
                    gal_replacedsizes_(L, f->box, cw, ch, &rw, &rh);
                    base = rw;
                }
            } else {
                f32 iw = gal_boxsize_(y, &ys->width, cw, 1);
                if (iw < 0) {
                    if (f->align == GAL_ALIGN_STRETCH && !f->acstart && !f->acend) iw = cw - f->cstart - f->cend;
                    else {
                        f32 mn, mx;
                        gal_intrinsic_(L, f->box, &mn, &mx);
                        f32 av = cw - f->cstart - f->cend;
                        iw = mx < av ? mx : av;
                        if (iw < mn) iw = mn;
                    }
                    iw = gal_clampw_(L, f->box, iw, cw);
                }
                gal_lsized_(L, f->box, iw, -1, cw, -1);
                base = L->B[f->box].h;
            }
        }
        if (base < pbm) base = pbm;
        f->base = base;
        // min and max main sizes; min auto is the content-based minimum
        gal_len const *mnl = row ? &ys->min_width : &ys->min_height;
        gal_len const *mxl = row ? &ys->max_width : &ys->max_height;
        f32 mx = row ? gal_wsize_(L, f->box, mxl, cw, cw) : gal_boxsize_(y, mxl, mbasis, 0);
        f32 mn = row ? gal_wsize_(L, f->box, mnl, cw, cw) : gal_boxsize_(y, mnl, mbasis, 0);
        if (mnl->kind == GAL_L_AUTO && !(y->flags & GAL_BF_SCROLL)) {
            f32 content;
            if (row) {
                f32 a, cc;
                gal_intrinsic_(L, f->box, &a, &cc);
                content = L->X[f->box].cminc;
                if (L->X[f->box].replaced) {
                    f32 rw, rh;
                    gal_replacedsizes_(L, f->box, cw, ch, &rw, &rh);
                    content = rw;
                }
            } else {
                content = f->base;
                {
                    // the content height at its width
                    f32 iw = gal_boxsize_(y, &ys->width, cw, 1);
                    if (iw < 0) iw = cw - f->cstart - f->cend;
                    gal_lsized_(L, f->box, iw, -1, cw, -1);
                    content = L->B[f->box].h;
                }
            }
            f32 spec = row ? gal_wsize_(L, f->box, &ys->width, cw, cw) : gal_boxsize_(y, &ys->height, mbasis, 0);
            if (spec >= 0 && spec < content) content = spec;
            if (mx >= 0 && content > mx) content = mx;
            mn = content;
        }
        if (mn < pbm) mn = pbm;
        f->minm = mn;
        f->maxm = mx >= 0 ? mx : GAL_INF;
        f32 h = base;
        if (h > f->maxm) h = f->maxm;
        if (h < f->minm) h = f->minm;
        f->hypo = h;
    }
    // lines
    i32 *lstart = NEW(L->t, n + 2, i32), nl = 0;
    f32 avail = mainsize >= 0 ? mainsize : GAL_INF;
    if (!row && mainsize < 0) {
        // a column with an indefinite height: its max-height bounds lines
        f32 mx = gal_boxsize_(x, &s->max_height, c->cbh, 0);
        if (mx >= 0 && wrap) avail = mx - gal_pbv_(x);
    }
    {
        i32 k = 0;
        while (k < n) {
            lstart[nl++] = k;
            f32 used = 0;
            i32 cnt = 0;
            while (k < n) {
                f32 outer = it[k].hypo + it[k].mstart + it[k].mend;
                if (wrap && cnt && used + maingap + outer > avail + 0.01f) break;
                used += (cnt ? maingap : 0) + outer;
                cnt++;
                k++;
            }
        }
        lstart[nl] = n;
        if (!n) { lstart[0] = 0; nl = 0; }
    }
    // resolve flexible lengths, per line (9.7)
    f32 usedmain = 0;
    for (i32 l = 0; l < nl; l++) {
        i32 a = lstart[l], e = lstart[l + 1];
        f32 sumhypo = 0;
        for (i32 k = a; k < e; k++) sumhypo += it[k].hypo + it[k].mstart + it[k].mend;
        sumhypo += maingap * (f32)(e - a - 1);
        f32 space = mainsize >= 0 ? mainsize : (avail < GAL_INF ? -1 : -1);
        b32 grow;
        if (space < 0) {
            // indefinite: items take their hypothetical sizes
            for (i32 k = a; k < e; k++) it[k].target = it[k].hypo;
        } else {
            grow = sumhypo < space;
            for (i32 k = a; k < e; k++) {
                gal_fitem *f = &it[k];
                gal_cstyle const *ys = L->B[f->box].style;
                f32 fac = grow ? ys->flex_grow : ys->flex_shrink;
                f->frozen = fac == 0 || (grow && f->base > f->hypo) || (!grow && f->base < f->hypo);
                f->target = f->frozen ? f->hypo : f->base;
            }
            f32 gaps = maingap * (f32)(e - a - 1);
            f32 initfree = space - gaps;
            for (i32 k = a; k < e; k++) {
                gal_fitem *f = &it[k];
                initfree -= f->mstart + f->mend + (f->frozen ? f->target : f->base);
            }
            for (i32 guard = 0; guard < e - a + 2; guard++) {
                b32 any = 0;
                for (i32 k = a; k < e; k++) any |= !it[k].frozen;
                if (!any) break;
                f32 freesp = space - gaps, sumfac = 0, sumscaled = 0;
                for (i32 k = a; k < e; k++) {
                    gal_fitem *f = &it[k];
                    gal_cstyle const *ys = L->B[f->box].style;
                    freesp -= f->mstart + f->mend + (f->frozen ? f->target : f->base);
                    if (f->frozen) continue;
                    sumfac += grow ? ys->flex_grow : ys->flex_shrink;
                    sumscaled += ys->flex_shrink * f->base;
                }
                if (sumfac < 1) {
                    f32 lim = initfree * sumfac;
                    if ((lim < 0 ? -lim : lim) < (freesp < 0 ? -freesp : freesp)) freesp = lim;
                }
                f32 totalviol = 0;
                for (i32 k = a; k < e; k++) {
                    gal_fitem *f = &it[k];
                    if (f->frozen) continue;
                    gal_cstyle const *ys = L->B[f->box].style;
                    f32 t = f->base;
                    if (freesp != 0) {
                        if (grow && sumfac > 0) t = f->base + freesp * ys->flex_grow / sumfac;
                        else if (!grow && sumscaled > 0) t = f->base + freesp * (ys->flex_shrink * f->base) / sumscaled;
                    }
                    f32 cl2 = t;
                    if (cl2 > f->maxm) cl2 = f->maxm;
                    if (cl2 < f->minm) cl2 = f->minm;
                    f->target = cl2;
                    totalviol += cl2 - t;
                }
                // freeze: all if no violation; min violations if positive; max if negative
                for (i32 k = a; k < e; k++) {
                    gal_fitem *f = &it[k];
                    if (f->frozen) continue;
                    gal_cstyle const *ys = L->B[f->box].style;
                    f32 t = f->base;
                    if (grow && sumfac > 0) t = f->base + freesp * ys->flex_grow / sumfac;
                    else if (!grow && sumscaled > 0) t = f->base + freesp * (ys->flex_shrink * f->base) / sumscaled;
                    b32 minv = f->target > t + 0.001f, maxv = f->target < t - 0.001f;
                    if (totalviol > 0.001f ? minv : totalviol < -0.001f ? maxv : 1) f->frozen = 1;
                }
            }
        }
        f32 lm = maingap * (f32)(e - a - 1);
        for (i32 k = a; k < e; k++) lm += it[k].target + it[k].mstart + it[k].mend;
        if (lm > usedmain) usedmain = lm;
    }
    // cross sizes: lay each item out at its main size
    for (i32 k = 0; k < n; k++) {
        gal_fitem *f = &it[k];
        gal_box *y = &L->B[f->box];
        gal_cstyle const *ys = y->style;
        if (row) {
            f32 hs = gal_boxsize_(y, &ys->height, ch, 0);
            if (hs < 0 && ys->aspect_ratio > 0 && !ys->aspect_auto) hs = f->target / ys->aspect_ratio;
            if (L->X[f->box].replaced) {
                f32 rw, rh;
                gal_replacedsizes_(L, f->box, cw, ch, &rw, &rh);
                if (hs < 0 && L->X[f->box].ir > 0) hs = (f->target - gal_pbh_(y)) / L->X[f->box].ir + gal_pbv_(y);
                if (hs < 0) hs = rh;
            }
            gal_lsized_(L, f->box, f->target, hs >= 0 ? gal_clamph_(y, hs, ch) : -1, cw, ch);
            f->cross = L->B[f->box].h;
            f->base_line = L->B[f->box].baseline >= 0 ? f->cstart + L->B[f->box].baseline : f->cstart + f->cross + f->cend;
        } else {
            f32 iw = gal_wsize_(L, f->box, &ys->width, cw, cw);
            if (iw < 0) {
                if (f->align == GAL_ALIGN_STRETCH && !f->acstart && !f->acend) iw = cw - f->cstart - f->cend;
                else {
                    f32 mn, mx;
                    gal_intrinsic_(L, f->box, &mn, &mx);
                    f32 av = cw - f->cstart - f->cend;
                    iw = mx < av ? mx : av;
                    if (iw < mn) iw = mn;
                }
            }
            iw = gal_clampw_(L, f->box, iw, cw);
            f->cross = iw;
            gal_lsized_(L, f->box, iw, f->target, cw, ch);
        }
    }
    // line cross sizes
    f32 *lcross = NEW(L->t, nl + 1, f32), *lbase = NEW(L->t, nl + 1, f32);
    f32 sumcross = 0;
    for (i32 l = 0; l < nl; l++) {
        f32 m = 0, maxa = 0, maxd = 0;
        for (i32 k = lstart[l]; k < lstart[l + 1]; k++) {
            gal_fitem *f = &it[k];
            f32 outer = f->cross + f->cstart + f->cend;
            if (row && f->align == GAL_ALIGN_BASELINE && !f->acstart && !f->acend) {
                if (f->base_line > maxa) maxa = f->base_line;
                if (outer - f->base_line > maxd) maxd = outer - f->base_line;
            } else if (outer > m) m = outer;
        }
        if (maxa + maxd > m) m = maxa + maxd;
        lcross[l] = m;
        lbase[l] = maxa;
        sumcross += m + (l ? crossgap : 0);
    }
    if (!wrap && nl == 1 && crosssize >= 0) { sumcross = crosssize; lcross[0] = crosssize; }
    // the container's cross size (row: its height when auto)
    f32 csz = crosssize;
    if (csz < 0) {
        csz = sumcross;
        if (row) {
            f32 hh = gal_clamph_(x, csz + gal_pbv_(x), c->cbh) - gal_pbv_(x);
            if (hh != csz && !wrap && nl == 1) lcross[0] = hh;
            csz = hh;
        }
    }
    // the main size of a column container with auto height
    f32 msz = mainsize;
    if (msz < 0) {
        msz = usedmain;
        if (!row) msz = gal_clamph_(x, msz + gal_pbv_(x), c->cbh) - gal_pbv_(x);
    }
    // align-content: distribute the lines
    f32 *lpos = NEW(L->t, nl + 1, f32);
    {
        f32 freec = csz - sumcross, pos = 0, between = crossgap;
        i32 ac = s->align_content & 0x1f;
        if (ac == GAL_ALIGN_NORMAL) ac = GAL_ALIGN_STRETCH;
        if (!wrap) ac = GAL_ALIGN_FLEX_START, freec = csz - sumcross;
        if (ac == GAL_ALIGN_STRETCH && freec > 0 && nl) {
            for (i32 l = 0; l < nl; l++) lcross[l] += freec / (f32)nl;
            freec = 0;
        }
        if (freec < 0 && (s->align_content & GAL_ALIGN_SAFE)) freec = 0;
        switch (ac) {
        case GAL_ALIGN_FLEX_END: case GAL_ALIGN_END: pos = freec; break;
        case GAL_ALIGN_CENTER: pos = freec / 2; break;
        case GAL_ALIGN_SPACE_BETWEEN: if (nl > 1 && freec > 0) between += freec / (f32)(nl - 1); break;
        case GAL_ALIGN_SPACE_AROUND: if (freec > 0) { between += freec / (f32)nl; pos = freec / (f32)nl / 2; } else pos = freec / 2; break;
        case GAL_ALIGN_SPACE_EVENLY: if (freec > 0) { between += freec / (f32)(nl + 1); pos = freec / (f32)(nl + 1); } else pos = freec / 2; break;
        }
        for (i32 l = 0; l < nl; l++) {
            lpos[l] = pos;
            pos += lcross[l] + between;
        }
        if (wraprev) for (i32 l = 0; l < nl; l++) lpos[l] = csz - lpos[l] - lcross[l];
    }
    // place items: main axis (auto margins, justify-content), cross axis
    for (i32 l = 0; l < nl; l++) {
        i32 a = lstart[l], e = lstart[l + 1];
        f32 used = maingap * (f32)(e - a - 1);
        i32 nauto = 0;
        for (i32 k = a; k < e; k++) {
            used += it[k].target + it[k].mstart + it[k].mend;
            nauto += it[k].amstart + it[k].amend;
        }
        f32 freem = msz - used;
        f32 pos = 0, between = maingap;
        if (nauto && freem > 0) {
            f32 each = freem / (f32)nauto;
            for (i32 k = a; k < e; k++) {
                if (it[k].amstart) it[k].mstart += each;
                if (it[k].amend) it[k].mend += each;
            }
            freem = 0;
        }
        i32 jc = s->justify_content & 0x1f;
        if (freem < 0 && (s->justify_content & GAL_ALIGN_SAFE)) freem = 0;
        i32 cnt = e - a;
        switch (jc) {
        case GAL_ALIGN_FLEX_END: pos = freem; break;
        case GAL_ALIGN_END: pos = rev ? 0 : freem; break;
        case GAL_ALIGN_START: pos = rev ? freem : 0; break;
        case GAL_ALIGN_LEFT: pos = (row && rev) ? freem : 0; break;
        case GAL_ALIGN_RIGHT: pos = (row && !rev) ? freem : 0; break;
        case GAL_ALIGN_CENTER: pos = freem / 2; break;
        case GAL_ALIGN_SPACE_BETWEEN: if (cnt > 1 && freem > 0) between += freem / (f32)(cnt - 1); break;
        case GAL_ALIGN_SPACE_AROUND: if (freem > 0) { between += freem / (f32)cnt; pos = freem / (f32)cnt / 2; } else pos = freem / 2; break;
        case GAL_ALIGN_SPACE_EVENLY: if (freem > 0) { between += freem / (f32)(cnt + 1); pos = freem / (f32)(cnt + 1); } else pos = freem / 2; break;
        }
        for (i32 k = a; k < e; k++) {
            gal_fitem *f = &it[k];
            gal_box *y = &L->B[f->box];
            gal_cstyle const *ys = y->style;
            f32 mstartpos = pos + f->mstart;
            pos += f->mstart + f->target + f->mend + between;
            // cross axis
            f32 lc = lcross[l];
            f32 cpos;
            f32 cs = f->cross;
            b32 cautosize = row ? (ys->height.kind == GAL_L_AUTO) : (ys->width.kind == GAL_L_AUTO);
            if (f->align == GAL_ALIGN_STRETCH && cautosize && !f->acstart && !f->acend) {
                f32 nc = lc - f->cstart - f->cend;
                if (row) nc = gal_clamph_(y, nc, ch);
                else nc = gal_clampw_(L, f->box, nc, cw);
                if (nc != cs) {
                    if (row) gal_lsized_(L, f->box, f->target, nc, cw, ch);
                    else gal_lsized_(L, f->box, nc, f->target, cw, ch);
                    cs = nc;
                }
            }
            f32 freec = lc - cs - f->cstart - f->cend;
            if (f->acstart || f->acend) {
                if (freec > 0) {
                    if (f->acstart && f->acend) cpos = freec / 2;
                    else if (f->acstart) cpos = freec;
                    else cpos = 0;
                } else cpos = 0;
            } else {
                i32 al = f->align;
                if (wraprev) {
                    if (al == GAL_ALIGN_FLEX_START) al = GAL_ALIGN_FLEX_END;
                    else if (al == GAL_ALIGN_FLEX_END) al = GAL_ALIGN_FLEX_START;
                }
                switch (al) {
                case GAL_ALIGN_FLEX_END: case GAL_ALIGN_END: case GAL_ALIGN_SELF_END: cpos = freec; break;
                case GAL_ALIGN_CENTER: cpos = freec / 2; break;
                case GAL_ALIGN_BASELINE: cpos = row ? lbase[l] - f->base_line : 0; break;
                default: cpos = 0; break;
                }
                if (freec < 0 && (ys->align_self & GAL_ALIGN_SAFE)) cpos = 0;
            }
            f32 crossat = lpos[l] + cpos + f->cstart;
            f32 mainat = rev ? msz - mstartpos - f->target : mstartpos;
            if (row) { y->x = cl + mainat; y->y = ct + crossat; }
            else { y->y = ct + mainat; y->x = cl + crossat; }
            if (x->baseline < 0 && l == 0 && y->baseline >= 0) x->baseline = y->y + y->baseline;
        }
    }
    if (x->baseline < 0 && n) {
        gal_box *y = &L->B[it[0].box];
        if (y->baseline >= 0) x->baseline = y->y + y->baseline;
    }
    L->X[b].lastbase = x->baseline;
    *contenth = row ? csz : msz;
}
// ----------------------------------------------------------------------
// Layout: grid (CSS Grid Layout 1: placement and track sizing)
// ----------------------------------------------------------------------

typedef struct {
    i32 box;
    i32 r0, r1, c0, c1;   // grid area, 0-based track indices [r0, r1) x [c0, c1)
    f32 mt, mr, mb, ml;   // margins
    u8 amt, amr, amb, aml;
} gal_gitem;

typedef struct {
    gal_len min, max;
    f32 base, limit;      // base size and growth limit (limit < 0: infinite)
    u8 flex;              // max is fr
    f32 fr;
    u8 autostretch;       // max is auto (stretched by normal alignment)
    u8 pad0;              // collapsed (auto-fit): gaps around it collapse too
} gal_gtrack;

// A line name's numbers in one axis: the explicit lines with that name
// (1-based), from the track list's names and the areas' -start/-end.
static i32 gal_gridnamed_(gal_doc *d, gal_tracks const *T, gal_area const *A, i32 na, b32 rows,
                          gal_atom name, i32 nth, i32 nlines, b32 *found)
{
    // collect matching lines in order
    i32 lines[256], n = 0;
    gal_str nm = gal_atom_name(d, name);
    for (i32 l = 0; l < nlines && n < 256; l++) {
        b32 m = 0;
        if (T->maxnames && l <= T->n && (T->rep < 0 || !T->autorep)) {
            for (i32 k = 0; k < T->nnames[l] && !m; k++) m = T->names[l * T->maxnames + k] == name;
        }
        for (i32 q = 0; q < na && !m; q++) {
            gal_str an = gal_atom_name(d, A[q].name);
            // name-start / name-end
            if (nm.len == an.len + 6 && gal_streq_((gal_str){nm.data, an.len}, an) && gal_streq_((gal_str){nm.data + an.len, 6}, S("-start")))
                m = (rows ? A[q].row0 : A[q].col0) == l + 1;
            if (nm.len == an.len + 4 && gal_streq_((gal_str){nm.data, an.len}, an) && gal_streq_((gal_str){nm.data + an.len, 4}, S("-end")))
                m = m || (rows ? A[q].row1 : A[q].col1) == l + 1;
        }
        if (m) lines[n++] = l + 1;
    }
    *found = n > 0;
    if (!n) return 0;
    if (nth > 0) return nth <= n ? lines[nth - 1] : lines[n - 1] + (nth - n);   // past the last: implicit lines
    if (nth < 0) return -nth <= n ? lines[n + nth] : lines[0] - (-nth - n);
    return lines[0];
}

// Resolve one axis of an item's placement to [s, e) in 1-based lines
// (e > s), or auto (*autopos set, *span the span). nlines: explicit lines.
static void gal_gridresolve_(gal_doc *d, gal_tracks const *T, gal_area const *A, i32 na, b32 rows,
                             gal_gridline const *gs, gal_gridline const *ge, i32 nlines,
                             i32 *s, i32 *e, b32 *autopos, i32 *span)
{
    *autopos = 0;
    *span = 1;
    i32 a = 0, b = 0;
    b32 ha = 0, hb = 0;
    i32 sa = 0, sb = 0;   // spans
    // a lone name: an area's lines (name-start / name-end)
    for (i32 side = 0; side < 2; side++) {
        gal_gridline const *g = side ? ge : gs;
        if (g->kind == GAL_GRIDLINE_LINE) {
            i32 v;
            if (g->name) {
                b32 f;
                gal_str nm = gal_atom_name(d, g->name);
                i32 nth = g->n ? g->n : 1;
                v = 0;
                f = 0;
                if (g->name > 0) v = gal_gridnamed_(d, T, A, na, rows, g->name, nth, nlines, &f);
                if (!f && !g->n && g->name > 0) {
                    // try name-start or name-end (areas)
                    char buf[256];
                    if (nm.len < 240) {
                        gal_cpy_(buf, nm.data, nm.len);
                        gal_str suf = side ? S("-end") : S("-start");
                        gal_cpy_(buf + nm.len, suf.data, suf.len);
                        gal_str full = {buf, nm.len + suf.len};
                        gal_atom fa = gal_atom_find(d, full);
                        // areas are not atoms: look the area up by its name
                        for (i32 q = 0; q < na && !f; q++) {
                            if (A[q].name == g->name) { v = rows ? (side ? A[q].row1 : A[q].row0) : (side ? A[q].col1 : A[q].col0); f = 1; }
                        }
                        if (!f && fa) v = gal_gridnamed_(d, T, A, na, rows, fa, 1, nlines, &f);
                    }
                }
                if (!f) v = nlines + nth;   // an unknown name: an implicit line past the end
            } else {
                v = g->n > 0 ? g->n : nlines + 1 + g->n;
            }
            if (side) { b = v; hb = 1; } else { a = v; ha = 1; }
        } else if (g->kind == GAL_GRIDLINE_SPAN) {
            if (side) sb = g->n > 0 ? g->n : 1; else sa = g->n > 0 ? g->n : 1;
        }
    }
    if (ha && hb) {
        if (a == b) b = a + 1;
        if (b < a) { i32 t = a; a = b; b = t; }
        *s = a; *e = b;
        return;
    }
    if (ha) { *s = a; *e = a + (sb ? sb : 1); return; }
    if (hb) { *e = b; *s = b - (sa ? sa : 1); return; }
    *autopos = 1;
    *span = sa ? sa : sb ? sb : 1;
    if (*span > GAL_MAX_TRACKS) *span = GAL_MAX_TRACKS;
}

// The number of auto-repeated tracks for an available size.
static i32 gal_autorepeat_(gal_tracks const *T, f32 avail, f32 gap)
{
    if (T->rep < 0 || !T->autorep) return 1;
    f32 fixed = 0, rep = 0;
    for (i32 q = 0; q < T->n; q++) {
        gal_track const *t = &T->t[q];
        f32 v = 0;
        gal_len const *l = t->max.kind == GAL_L_LEN ? &t->max : &t->min;
        if (l->kind == GAL_L_LEN) v = gal_lenpx_(l, avail);
        if (t->min.kind == GAL_L_LEN && t->max.kind == GAL_L_LEN) {
            f32 mn = gal_lenpx_(&t->min, avail), mx = gal_lenpx_(&t->max, avail);
            v = mx > mn ? mx : mn;
        }
        if (q >= T->rep && q < T->rep + T->nrep) rep += v + gap;
        else fixed += v + gap;
    }
    if (avail < 0 || rep <= 0) return 1;
    i32 n = (i32)((avail - fixed + gap) / rep);
    if (n < 1) n = 1;
    if (n > GAL_MAX_TRACKS / (T->nrep ? T->nrep : 1)) n = GAL_MAX_TRACKS / (T->nrep ? T->nrep : 1);
    return n;
}

// Expand a track list (with its auto repeat count) into tracks.
static i32 gal_gridexpand_(gal_tracks const *T, i32 reps, gal_track *out, i32 max)
{
    i32 n = 0;
    for (i32 q = 0; q < T->n && n < max; q++) {
        if (q == T->rep && T->autorep) {
            for (i32 r = 0; r < reps; r++)
                for (i32 k = 0; k < T->nrep && n < max; k++) out[n++] = T->t[T->rep + k];
            q += T->nrep - 1;
            continue;
        }
        out[n++] = T->t[q];
    }
    return n;
}

// An item's contribution in an axis: its min-content or max-content size
// (border box) plus margins. For rows, the item is laid out at its area
// width.
static f32 gal_gcontrib_(gal_L *L, gal_gitem const *g, b32 rows, b32 maxc, f32 areaw, f32 cbw)
{
    gal_box *y = &L->B[g->box];
    if (!rows) {
        f32 mn, mx;
        gal_intrinsic_(L, g->box, &mn, &mx);
        if (L->X[g->box].replaced) {
            f32 rw, rh;
            gal_replacedsizes_(L, g->box, cbw, -1, &rw, &rh);
            mn = mx = rw;
        }
        return (maxc ? mx : mn) + g->ml + g->mr;
    }
    f32 w = gal_boxsize_(y, &y->style->width, areaw, 1);
    if (w < 0) w = areaw - g->ml - g->mr;
    if (w < 0) w = 0;
    w = gal_clampw_(L, g->box, w, areaw);
    gal_lsized_(L, g->box, w, -1, areaw, -1);
    return L->B[g->box].h + g->mt + g->mb;
}

// Size the tracks of one axis (12.3 - 12.7). avail: the definite content
// size, or -1. For the column axis under an intrinsic constraint,
// mode 1 sizes for min-content, 2 for max-content.
static void gal_gridtracks_(gal_L *L, gal_gtrack *tr, i32 nt, gal_gitem *it, i32 ni, b32 rows,
                            f32 avail, f32 gap, f32 *colsize, f32 cbw, i32 mode, i32 align)
{
    for (i32 k = 0; k < nt; k++) {
        gal_gtrack *t = &tr[k];
        f32 pbasis = avail;   // percentages need a definite size
        t->flex = t->max.kind == GAL_L_FR;
        t->fr = t->flex ? t->max.px : 0;
        t->autostretch = t->max.kind == GAL_L_AUTO;
        // the min sizing function
        if (t->min.kind == GAL_L_LEN && (avail >= 0 || !t->min.haspct)) t->base = gal_lenpx_(&t->min, pbasis);
        else if (t->min.kind == GAL_L_CALC && avail >= 0) t->base = gal_len_resolve(&t->min, pbasis, 0);
        else t->base = 0;
        // the max sizing function
        if (t->max.kind == GAL_L_LEN && (avail >= 0 || !t->max.haspct)) t->limit = gal_lenpx_(&t->max, pbasis);
        else if (t->max.kind == GAL_L_CALC && avail >= 0) t->limit = gal_len_resolve(&t->max, pbasis, 0);
        else t->limit = -1;
        if (t->limit >= 0 && t->limit < t->base) t->limit = t->base;
        if (t->min.kind == GAL_L_LEN && t->min.haspct && avail < 0) t->min.kind = GAL_L_AUTO;
        if (t->max.kind == GAL_L_LEN && t->max.haspct && avail < 0) { t->max.kind = GAL_L_AUTO; t->autostretch = 1; }
        if (t->flex) t->min.kind = t->min.kind == GAL_L_LEN ? t->min.kind : GAL_L_AUTO;
    }
    // intrinsic sizes: items spanning one track first, then by span size
    i32 maxspan = 1;
    for (i32 q = 0; q < ni; q++) {
        i32 sp = rows ? it[q].r1 - it[q].r0 : it[q].c1 - it[q].c0;
        if (sp > maxspan) maxspan = sp;
    }
    f32 *b0 = NEW(L->t, nt + 1, f32), *l0 = NEW(L->t, nt + 1, f32);
    for (i32 span = 1; span <= maxspan && span <= GAL_MAX_TRACKS; span++) {
        // items of one span size see the sizes from before the group, and
        // each track takes the largest increase planned for it
        b32 anyspan = 0;
        for (i32 q = 0; q < ni && !anyspan; q++) anyspan = (rows ? it[q].r1 - it[q].r0 : it[q].c1 - it[q].c0) == span;
        if (!anyspan) continue;
        for (i32 k = 0; k < nt; k++) { b0[k] = tr[k].base; l0[k] = tr[k].limit; }
        f32 *pb = NEW(L->t, nt + 1, f32), *pl = NEW(L->t, nt + 1, f32);
        for (i32 k = 0; k < nt; k++) { pb[k] = b0[k]; pl[k] = l0[k]; }
        for (i32 q = 0; q < ni; q++) {
            gal_gitem *g = &it[q];
            i32 a = rows ? g->r0 : g->c0, e = rows ? g->r1 : g->c1;
            if (e - a != span) continue;
            b32 hasflex = 0, intr = 0;
            for (i32 k = a; k < e; k++) {
                gal_gtrack *t = &tr[k];
                hasflex |= t->flex;
                intr |= t->min.kind != GAL_L_LEN || t->max.kind != GAL_L_LEN;
            }
            if (!intr || (hasflex && span > 1)) continue;
            f32 mnc = gal_gcontrib_(L, g, rows, mode == 2, rows ? colsize[g->c1] : 0, cbw);
            f32 mxc = gal_gcontrib_(L, g, rows, mode != 1, rows ? colsize[g->c1] : 0, cbw);
            if (rows) mnc = mxc;   // heights: one contribution
            f32 sgaps = gap * (f32)(span - 1);
            // the minimum contribution for auto minimums is the min-content
            // contribution (content-based minimum)
            f32 needmin = mnc - sgaps, needmax = mxc - sgaps;
            // distribute to intrinsic minimums
            f32 have = 0;
            i32 nint = 0;
            for (i32 k = a; k < e; k++) {
                have += tr[k].base;
                if (tr[k].min.kind != GAL_L_LEN) nint++;
            }
            for (i32 k = a; k < e; k++) { tr[k].base = b0[k]; tr[k].limit = l0[k]; }
            have = 0;
            for (i32 k = a; k < e; k++) have += tr[k].base;
            if (needmin > have && nint) {
                f32 each = (needmin - have) / (f32)nint;
                for (i32 k = a; k < e; k++) if (tr[k].min.kind != GAL_L_LEN) tr[k].base += each;
            }
            // growth limits of intrinsic maximums
            f32 lim = 0;
            i32 nimax = 0;
            for (i32 k = a; k < e; k++) {
                gal_gtrack *t = &tr[k];
                if (t->max.kind == GAL_L_LEN || t->flex) lim += t->limit >= 0 ? t->limit : t->base;
                else { nimax++; lim += t->limit >= 0 ? t->limit : 0; }
            }
            if (nimax && needmax > lim) {
                f32 each = (needmax - lim) / (f32)nimax;
                for (i32 k = a; k < e; k++) {
                    gal_gtrack *t = &tr[k];
                    if (t->max.kind == GAL_L_LEN || t->flex) continue;
                    f32 cur = t->limit >= 0 ? t->limit : 0;
                    f32 v = (t->max.kind == GAL_L_MIN_CONTENT ? (needmin > lim ? cur + (needmin - lim) / (f32)nimax : cur) : cur + each);
                    if (t->max.kind == GAL_L_FIT_CONTENT && t->max.hasarg) {
                        f32 cap = gal_len_resolve(&t->max, avail > 0 ? avail : 0, 0);
                        if (v > cap) v = cap;
                    }
                    t->limit = v;
                }
            }
            for (i32 k = a; k < e; k++) {
                if (tr[k].base > pb[k]) pb[k] = tr[k].base;
                if (tr[k].limit > pl[k]) pl[k] = tr[k].limit;
            }
        }
        for (i32 k = 0; k < nt; k++) { tr[k].base = pb[k]; tr[k].limit = pl[k]; }
    }
    for (i32 k = 0; k < nt; k++) {
        gal_gtrack *t = &tr[k];
        if (t->limit < 0) t->limit = t->base;
        if (t->limit < t->base) t->limit = t->base;
        if (t->max.kind == GAL_L_FIT_CONTENT && t->max.hasarg && t->base > t->limit) t->base = t->limit;
    }
    // maximize: grow bases to limits while there is room
    f32 used = gap * (f32)(nt > 0 ? nt - 1 : 0);
    for (i32 k = 0; k < nt; k++) used += tr[k].base;
    if (mode == 2 || avail < 0) {
        if (mode == 2) for (i32 k = 0; k < nt; k++) if (!tr[k].flex) tr[k].base = tr[k].limit;
    } else {
        f32 freesp = avail - used;
        for (i32 guard = 0; guard < 8 && freesp > 0.001f; guard++) {
            i32 cnt = 0;
            for (i32 k = 0; k < nt; k++) if (!tr[k].flex && tr[k].base < tr[k].limit) cnt++;
            if (!cnt) break;
            f32 each = freesp / (f32)cnt;
            for (i32 k = 0; k < nt; k++) {
                gal_gtrack *t = &tr[k];
                if (t->flex || t->base >= t->limit) continue;
                f32 g = t->limit - t->base < each ? t->limit - t->base : each;
                t->base += g;
                freesp -= g;
            }
        }
    }
    // flexible tracks
    b32 anyflex = 0;
    for (i32 k = 0; k < nt; k++) if (tr[k].flex) anyflex = 1;
    if (anyflex) {
        f32 frsize = 0;
        if (avail >= 0 && mode == 0) {
            // find the fr size: leftover over the flex factors, treating
            // tracks whose base exceeds their share as inflexible
            u8 inflex[GAL_MAX_TRACKS + 64];
            for (i32 k = 0; k < nt && k < GAL_MAX_TRACKS + 64; k++) inflex[k] = !tr[k].flex;
            for (i32 guard = 0; guard < nt + 2; guard++) {
                f32 left = avail - gap * (f32)(nt > 0 ? nt - 1 : 0), fsum = 0;
                for (i32 k = 0; k < nt; k++) {
                    if (inflex[k]) left -= tr[k].base;
                    else fsum += tr[k].fr;
                }
                if (fsum < 1) fsum = fsum > 0 ? 1 : 1;
                frsize = left / fsum;
                b32 again = 0;
                for (i32 k = 0; k < nt; k++) {
                    if (inflex[k]) continue;
                    if (frsize * tr[k].fr < tr[k].base) { inflex[k] = 1; again = 1; }
                }
                if (!again) break;
            }
            if (frsize < 0) frsize = 0;
        } else {
            // indefinite: the largest of each flex track's base per factor,
            // and of items' max-content contributions over their factors
            for (i32 k = 0; k < nt; k++) {
                if (!tr[k].flex) continue;
                f32 v = tr[k].fr > 1 ? tr[k].base / tr[k].fr : tr[k].base;
                if (v > frsize) frsize = v;
            }
            for (i32 q = 0; q < ni; q++) {
                gal_gitem *g = &it[q];
                i32 a = rows ? g->r0 : g->c0, e = rows ? g->r1 : g->c1;
                f32 fsum = 0, fixed = gap * (f32)(e - a - 1);
                for (i32 k = a; k < e; k++) { if (tr[k].flex) fsum += tr[k].fr; else fixed += tr[k].base; }
                if (fsum <= 0) continue;
                f32 c = gal_gcontrib_(L, g, rows, mode != 1, rows ? colsize[g->c1] : 0, cbw);
                f32 v = (c - fixed) / (fsum > 1 ? fsum : 1);
                if (v > frsize) frsize = v;
            }
        }
        for (i32 k = 0; k < nt; k++) {
            if (!tr[k].flex) continue;
            f32 v = frsize * tr[k].fr;
            if (v > tr[k].base) tr[k].base = v;
        }
    }
    // stretch auto tracks (normal and stretch content alignment)
    if (avail >= 0 && mode == 0 && (align == GAL_ALIGN_NORMAL || align == GAL_ALIGN_STRETCH)) {
        f32 u = gap * (f32)(nt > 0 ? nt - 1 : 0);
        i32 cnt = 0;
        for (i32 k = 0; k < nt; k++) { u += tr[k].base; cnt += tr[k].autostretch && !tr[k].flex; }
        if (cnt && avail > u && !anyflex) {
            f32 each = (avail - u) / (f32)cnt;
            for (i32 k = 0; k < nt; k++) if (tr[k].autostretch && !tr[k].flex) tr[k].base += each;
        }
    }
}

typedef struct {
    gal_gitem *it; i32 ni;
    gal_gtrack *rows, *cols; i32 nr, nc;
} gal_gridset;

// Place the items of grid container b; tracks are made (explicit, then
// implicit as placement needs).
static void gal_gridplace_(gal_L *L, i32 b, f32 availw, f32 availh, f32 colgap, f32 rowgap, gal_gridset *G)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    gal_doc *d = L->d;
    // explicit tracks
    i32 crep = gal_autorepeat_(&s->grid_template_columns, availw, colgap);
    i32 rrep = gal_autorepeat_(&s->grid_template_rows, availh, rowgap);
    gal_track *ec = NEW(L->t, GAL_MAX_TRACKS + 1, gal_track), *er = NEW(L->t, GAL_MAX_TRACKS + 1, gal_track);
    i32 nec = gal_gridexpand_(&s->grid_template_columns, crep, ec, GAL_MAX_TRACKS);
    i32 ner = gal_gridexpand_(&s->grid_template_rows, rrep, er, GAL_MAX_TRACKS);
    if (s->grid_area_cols > nec) nec = s->grid_area_cols > GAL_MAX_TRACKS ? GAL_MAX_TRACKS : s->grid_area_cols;
    if (s->grid_area_rows > ner) ner = s->grid_area_rows > GAL_MAX_TRACKS ? GAL_MAX_TRACKS : s->grid_area_rows;
    // items, in order-modified document order
    i32 n = 0;
    for (i32 q = x->first; q >= 0; q = L->B[q].next) if (!(L->B[q].flags & GAL_BF_ABS)) n++;
    gal_gitem *it = NEW(L->t, n + 1, gal_gitem);
    i32 *ord = NEW(L->t, n + 1, i32);
    n = 0;
    for (i32 q = x->first; q >= 0; q = L->B[q].next) {
        if (L->B[q].flags & GAL_BF_ABS) {
            L->X[q].sx = x->border[3] + x->padding[3];
            L->X[q].sy = x->border[0] + x->padding[0];
            L->X[q].srel = b;
            continue;
        }
        it[n].box = q;
        ord[n] = L->B[q].style->order;
        n++;
    }
    for (i32 i = 1; i < n; i++) {
        gal_gitem t = it[i];
        i32 o = ord[i], j = i;
        while (j > 0 && ord[j-1] > o) { it[j] = it[j-1]; ord[j] = ord[j-1]; j--; }
        it[j] = t;
        ord[j] = o;
    }
    // resolve definite lines; track the grid's extent (lines may be
    // negative or past the explicit grid: implicit tracks)
    i32 *rs = NEW(L->t, n + 1, i32), *re = NEW(L->t, n + 1, i32), *cs = NEW(L->t, n + 1, i32), *ce = NEW(L->t, n + 1, i32);
    u8 *ra = NEW(L->t, n + 1, u8), *ca = NEW(L->t, n + 1, u8);
    i32 *rspan = NEW(L->t, n + 1, i32), *cspan = NEW(L->t, n + 1, i32);
    i32 minr = 1, minc = 1, maxr = ner + 1, maxc = nec + 1;
    for (i32 q = 0; q < n; q++) {
        gal_cstyle const *ys = L->B[it[q].box].style;
        b32 aa, bb;
        i32 sp1, sp2;
        gal_gridresolve_(d, &s->grid_template_rows, s->grid_areas, s->ngrid_areas, 1, &ys->grid_row_start, &ys->grid_row_end, ner + 1, &rs[q], &re[q], &aa, &sp1);
        gal_gridresolve_(d, &s->grid_template_columns, s->grid_areas, s->ngrid_areas, 0, &ys->grid_column_start, &ys->grid_column_end, nec + 1, &cs[q], &ce[q], &bb, &sp2);
        ra[q] = (u8)aa; ca[q] = (u8)bb; rspan[q] = sp1; cspan[q] = sp2;
        // clamp lines to the limit
        if (!aa) {
            if (rs[q] < -GAL_MAX_TRACKS) rs[q] = -GAL_MAX_TRACKS;
            if (re[q] > GAL_MAX_TRACKS) re[q] = GAL_MAX_TRACKS;
            if (re[q] <= rs[q]) re[q] = rs[q] + 1;
            if (rs[q] < minr) minr = rs[q];
            if (re[q] > maxr) maxr = re[q];
        }
        if (!bb) {
            if (cs[q] < -GAL_MAX_TRACKS) cs[q] = -GAL_MAX_TRACKS;
            if (ce[q] > GAL_MAX_TRACKS) ce[q] = GAL_MAX_TRACKS;
            if (ce[q] <= cs[q]) ce[q] = cs[q] + 1;
            if (cs[q] < minc) minc = cs[q];
            if (ce[q] > maxc) maxc = ce[q];
        }
        if (aa && sp1 + 1 > maxr) maxr = sp1 + 1;
        if (bb && sp2 + 1 > maxc) maxc = sp2 + 1;
    }
    // occupancy, as a growing bitmap of rows by a fixed column count
    // (the auto-flow axis grows; the other is fixed by the explicit grid
    // and definite items)
    b32 colflow = s->grid_auto_flow == GAL_GRIDFLOW_COLUMN || s->grid_auto_flow == GAL_GRIDFLOW_COLUMN_DENSE;
    b32 dense = s->grid_auto_flow == GAL_GRIDFLOW_ROW_DENSE || s->grid_auto_flow == GAL_GRIDFLOW_COLUMN_DENSE;
    // work in 0-based tracks with the minimum line at 0
    i32 roff = 1 - minr, coff = 1 - minc;
    i32 ncols = maxc - minc, nrows = maxr - minr;
    if (ncols < 1) ncols = 1;
    if (nrows < 1) nrows = 1;
    // the fixed axis size; the other grows
    i32 fixed = colflow ? nrows : ncols;
    i32 grow = colflow ? ncols : nrows;
    i32 cap = grow + n + 1;
    if (cap > GAL_MAX_TRACKS * 2) cap = GAL_MAX_TRACKS * 2;
    u8 *occ = NEW(L->t, (iz)cap * fixed + 1, u8);
    // place: 1. both axes definite
    for (i32 q = 0; q < n; q++) {
        if (ra[q] || ca[q]) continue;
        it[q].r0 = rs[q] - minr; it[q].r1 = re[q] - minr;
        it[q].c0 = cs[q] - minc; it[q].c1 = ce[q] - minc;
    }
    // 2. locked to the fixed axis (rows definite for row flow)
    // 3. auto: the cursor
    i32 cur_major = 0, cur_minor = 0;   // major: the growing axis
    i32 densefree = 0;   // dense: every track before it is full
    for (i32 pass = 0; pass < 3; pass++) {
        for (i32 q = 0; q < n; q++) {
            b32 majauto = colflow ? ca[q] : ra[q], minauto = colflow ? ra[q] : ca[q];
            // 0: both definite; 1: locked to a major track (row, for row
            // flow); 2: auto major (the cursor), definite or auto minor
            if (pass == 0) {
                if (majauto || minauto) continue;
            } else if (pass == 1) {
                if (!(!majauto && minauto)) continue;
            } else {
                if (!majauto) continue;
            }
            i32 *m0, *m1, *n0, *n1;
            gal_gitem *g = &it[q];
            if (colflow) { m0 = &g->c0; m1 = &g->c1; n0 = &g->r0; n1 = &g->r1; }
            else { m0 = &g->r0; m1 = &g->r1; n0 = &g->c0; n1 = &g->c1; }
            if (pass == 2 && !minauto) {
                // the minor axis is definite: find the first major position
                i32 a = colflow ? rs[q] - minr : cs[q] - minc, e = colflow ? re[q] - minr : ce[q] - minc;
                i32 span = colflow ? cspan[q] : rspan[q];
                if (!dense && a < cur_minor) cur_major++;
                i32 start = dense ? 0 : cur_major;
                i32 p = start;
                for (; p + span <= cap; p++) {
                    b32 ok = 1;
                    for (i32 mm = p; mm < p + span && ok; mm++)
                        for (i32 nn = a; nn < e && ok; nn++) if (nn < fixed && occ[(iz)mm * fixed + nn]) ok = 0;
                    if (ok) break;
                }
                if (p + span > cap) p = cap - span;
                *m0 = p; *m1 = p + span; *n0 = a; *n1 = e;
                if (!dense) { cur_major = p; cur_minor = e; }
            } else if (pass == 1 || pass == 2) {
                i32 mspan = colflow ? cspan[q] : rspan[q], nspan = colflow ? rspan[q] : cspan[q];
                b32 majdef = !majauto;
                if (nspan > fixed) nspan = fixed;
                if (majdef) {
                    // major definite, minor auto: first fitting minor in that major band
                    i32 a = colflow ? cs[q] - minc : rs[q] - minr, e = colflow ? ce[q] - minc : re[q] - minr;
                    i32 nn = 0;
                    for (; nn + nspan <= fixed; nn++) {
                        b32 ok = 1;
                        for (i32 mm = a; mm < e && ok; mm++)
                            for (i32 k2 = nn; k2 < nn + nspan && ok; k2++) if (mm < cap && occ[(iz)mm * fixed + k2]) ok = 0;
                        if (ok) break;
                    }
                    if (nn + nspan > fixed) nn = 0;
                    *m0 = a; *m1 = e; *n0 = nn; *n1 = nn + nspan;
                } else {
                    // dense packing starts at the first track with room
                    while (densefree < cap) {
                        b32 full = 1;
                        for (i32 k2 = 0; k2 < fixed && full; k2++) full = occ[(iz)densefree * fixed + k2] != 0;
                        if (!full) break;
                        densefree++;
                    }
                    i32 pm = dense ? densefree : cur_major, pn = dense ? 0 : cur_minor;
                    for (; pm + mspan <= cap; pm++, pn = 0) {
                        i32 nn = pn;
                        for (; nn + nspan <= fixed; nn++) {
                            b32 ok = 1;
                            for (i32 mm = pm; mm < pm + mspan && ok; mm++)
                                for (i32 k2 = nn; k2 < nn + nspan && ok; k2++) if (occ[(iz)mm * fixed + k2]) ok = 0;
                            if (ok) break;
                        }
                        if (nn + nspan <= fixed) { pn = nn; break; }
                    }
                    if (pm + mspan > cap) pm = cap - mspan;
                    *m0 = pm; *m1 = pm + mspan; *n0 = pn; *n1 = pn + nspan;
                    if (!dense) { cur_major = pm; cur_minor = pn + nspan; }
                }
            }
            // mark
            for (i32 mm = *m0; mm < *m1 && mm < cap; mm++)
                for (i32 nn = *n0; nn < *n1 && nn < fixed; nn++) if (mm >= 0 && nn >= 0) occ[(iz)mm * fixed + nn] = 1;
            if (*m1 > grow) grow = *m1;
        }
    }
    if (colflow) ncols = grow; else nrows = grow;
    for (i32 q = 0; q < n; q++) {
        if (it[q].r1 > nrows) nrows = it[q].r1;
        if (it[q].c1 > ncols) ncols = it[q].c1;
    }
    if (nrows > GAL_MAX_TRACKS * 2) nrows = GAL_MAX_TRACKS * 2;
    if (ncols > GAL_MAX_TRACKS * 2) ncols = GAL_MAX_TRACKS * 2;
    // tracks: implicit before the explicit grid, explicit, implicit after
    gal_gtrack *R = NEW(L->t, nrows + 1, gal_gtrack), *C = NEW(L->t, ncols + 1, gal_gtrack);
    gal_tracks const *ar = &s->grid_auto_rows, *ac = &s->grid_auto_columns;
    for (i32 k = 0; k < nrows; k++) {
        i32 ek = k - roff + 1;   // index into the explicit tracks (0-based: ek - 0)
        i32 xi = k - roff;   // track k starts at line minr + k
        (void)ek;
        gal_track t;
        if (xi >= 0 && xi < ner && xi < s->grid_template_rows.n + (rrep - 1) * s->grid_template_rows.nrep) t = er[xi];
        else {
            // implicit tracks, and explicit ones the areas add past the
            // template list: grid-auto-rows, repeating
            i32 an = ar->n ? ar->n : 1;
            i32 tn = s->grid_template_rows.n + (rrep - 1) * s->grid_template_rows.nrep;
            i32 ai = xi >= ner ? (xi - ner) % an : xi >= 0 ? (xi - tn) % an : ((xi % an) + an) % an;
            if (ar->n) t = ar->t[ai]; else { gal_zero_(&t, (iz)sizeof(t)); t.min.kind = t.max.kind = GAL_L_AUTO; }
        }
        R[k].min = t.min; R[k].max = t.max;
    }
    for (i32 k = 0; k < ncols; k++) {
        i32 xi = k - coff;
        gal_track t;
        if (xi >= 0 && xi < nec && xi < s->grid_template_columns.n + (crep - 1) * s->grid_template_columns.nrep) t = ec[xi];
        else {
            i32 an = ac->n ? ac->n : 1;
            i32 tn = s->grid_template_columns.n + (crep - 1) * s->grid_template_columns.nrep;
            i32 ai = xi >= nec ? (xi - nec) % an : xi >= 0 ? (xi - tn) % an : ((xi % an) + an) % an;
            if (ac->n) t = ac->t[ai]; else { gal_zero_(&t, (iz)sizeof(t)); t.min.kind = t.max.kind = GAL_L_AUTO; }
        }
        C[k].min = t.min; C[k].max = t.max;
    }
    // auto-fit: repeated tracks with no item collapse to nothing
    for (i32 ax = 0; ax < 2; ax++) {
        gal_tracks const *T = ax ? &s->grid_template_rows : &s->grid_template_columns;
        if (T->rep < 0 || T->autorep != 2) continue;
        i32 reps = ax ? rrep : crep, off = ax ? roff : coff, nt = ax ? nrows : ncols;
        gal_gtrack *TT = ax ? R : C;
        i32 r0 = T->rep + off, r1 = r0 + reps * T->nrep;
        for (i32 k = r0; k < r1 && k < nt; k++) {
            b32 used = 0;
            for (i32 q = 0; q < n && !used; q++) used = ax ? (it[q].r0 <= k && k < it[q].r1) : (it[q].c0 <= k && k < it[q].c1);
            if (used) continue;
            gal_zero_(&TT[k].min, (iz)sizeof(gal_len));
            gal_zero_(&TT[k].max, (iz)sizeof(gal_len));
            TT[k].min.kind = TT[k].max.kind = GAL_L_LEN;
            TT[k].pad0 = 1;   // collapsed: no gaps around it
        }
    }
    G->it = it; G->ni = n;
    G->rows = R; G->nr = nrows;
    G->cols = C; G->nc = ncols;
}

static void gal_lgrid_(gal_L *L, i32 b, gal_lc const *c, f32 *contenth)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    f32 cw = x->w - gal_pbh_(x);
    f32 hdef = L->X[b].hset ? x->h : gal_boxsize_(x, &s->height, c->cbh, 0);
    f32 ch = hdef >= 0 ? hdef - gal_pbv_(x) : -1;
    f32 colgap = s->column_gap.kind == GAL_L_NORMAL ? 0 : gal_lenpx_(&s->column_gap, cw);
    f32 rowgap = s->row_gap.kind == GAL_L_NORMAL ? 0 : gal_lenpx_(&s->row_gap, ch >= 0 ? ch : 0);
    gal_gridset G;
    gal_gridplace_(L, b, cw, ch, colgap, rowgap, &G);
    for (i32 q = 0; q < G.ni; q++) {
        gal_gitem *g = &G.it[q];
        gal_box *y = &L->B[g->box];
        gal_edges_(y, cw);
        g->mt = y->margin[0]; g->mr = y->margin[1]; g->mb = y->margin[2]; g->ml = y->margin[3];
        g->amt = y->style->margin[0].kind == GAL_L_AUTO; g->amr = y->style->margin[1].kind == GAL_L_AUTO;
        g->amb = y->style->margin[2].kind == GAL_L_AUTO; g->aml = y->style->margin[3].kind == GAL_L_AUTO;
    }
    // columns, then rows (with item widths from their column areas)
    gal_gridtracks_(L, G.cols, G.nc, G.it, G.ni, 0, cw, colgap, 0, cw, 0, s->justify_content & 0x1f);
    f32 *colx = NEW(L->t, G.nc + 2, f32);
    // column positions with justify-content
    f32 usedc = colgap * (f32)(G.nc > 0 ? G.nc - 1 : 0);
    for (i32 k = 0; k < G.nc; k++) usedc += G.cols[k].base;
    f32 cstart = 0, cbetween = colgap;
    {
        f32 freec = cw - usedc;
        i32 jc = s->justify_content & 0x1f;
        if (freec < 0 && (s->justify_content & GAL_ALIGN_SAFE)) freec = 0;
        switch (jc) {
        case GAL_ALIGN_END: case GAL_ALIGN_FLEX_END: case GAL_ALIGN_RIGHT: cstart = freec; break;
        case GAL_ALIGN_CENTER: cstart = freec / 2; break;
        case GAL_ALIGN_SPACE_BETWEEN: if (G.nc > 1 && freec > 0) cbetween += freec / (f32)(G.nc - 1); break;
        case GAL_ALIGN_SPACE_AROUND: if (freec > 0) { cbetween += freec / (f32)G.nc; cstart = freec / (f32)G.nc / 2; } break;
        case GAL_ALIGN_SPACE_EVENLY: if (freec > 0) { cbetween += freec / (f32)(G.nc + 1); cstart = freec / (f32)(G.nc + 1); } break;
        }
    }
    f32 p = cstart;
    for (i32 k = 0; k < G.nc; k++) { colx[k] = p; p += G.cols[k].base + cbetween; }
    colx[G.nc] = p - cbetween;
    // an item's area width, by its columns (for row sizing): stored at c1
    // as a per-item array
    f32 *areaw = NEW(L->t, G.ni + 1, f32);
    for (i32 q = 0; q < G.ni; q++) {
        gal_gitem *g = &G.it[q];
        f32 w = 0;
        for (i32 k = g->c0; k < g->c1; k++) w += G.cols[k].base;
        w += cbetween * (f32)(g->c1 - g->c0 - 1);
        areaw[q] = w;
    }
    // row sizing wants each item's area width: pass it by item through a
    // column-size table indexed by item (gal_gcontrib_ reads colsize[c1])
    f32 *bycol = NEW(L->t, G.nc + G.ni + 2, f32);
    for (i32 q = 0; q < G.ni; q++) {
        // remap c1 to a unique slot holding the area width
        G.it[q].c1 += 0;
    }
    // simple approach: give gal_gcontrib_ the area width through a table
    // keyed by the item's c1, after making c1 unique per item temporarily
    i32 *savec1 = NEW(L->t, G.ni + 1, i32);
    for (i32 q = 0; q < G.ni; q++) { savec1[q] = G.it[q].c1; bycol[G.nc + q] = areaw[q]; }
    {
        // rows use r0/r1 only, and colsize[c1] for the width: point c1 at the slot
        for (i32 q = 0; q < G.ni; q++) G.it[q].c1 = G.nc + q;
        gal_gridtracks_(L, G.rows, G.nr, G.it, G.ni, 1, ch, rowgap, bycol, cw, 0, s->align_content & 0x1f);
        for (i32 q = 0; q < G.ni; q++) G.it[q].c1 = savec1[q];
    }
    f32 usedr = rowgap * (f32)(G.nr > 0 ? G.nr - 1 : 0);
    for (i32 k = 0; k < G.nr; k++) usedr += G.rows[k].base;
    f32 gh = ch;
    if (gh < 0) {
        gh = gal_clamph_(x, usedr + gal_pbv_(x), c->cbh) - gal_pbv_(x);
    }
    f32 *rowy = NEW(L->t, G.nr + 2, f32);
    f32 rstart = 0, rbetween = rowgap;
    {
        f32 freer = gh - usedr;
        i32 ac = s->align_content & 0x1f;
        if (freer < 0 && (s->align_content & GAL_ALIGN_SAFE)) freer = 0;
        switch (ac) {
        case GAL_ALIGN_END: case GAL_ALIGN_FLEX_END: rstart = freer; break;
        case GAL_ALIGN_CENTER: rstart = freer / 2; break;
        case GAL_ALIGN_SPACE_BETWEEN: if (G.nr > 1 && freer > 0) rbetween += freer / (f32)(G.nr - 1); break;
        case GAL_ALIGN_SPACE_AROUND: if (freer > 0) { rbetween += freer / (f32)G.nr; rstart = freer / (f32)G.nr / 2; } break;
        case GAL_ALIGN_SPACE_EVENLY: if (freer > 0) { rbetween += freer / (f32)(G.nr + 1); rstart = freer / (f32)(G.nr + 1); } break;
        }
    }
    p = rstart;
    for (i32 k = 0; k < G.nr; k++) { rowy[k] = p; p += G.rows[k].base + rbetween; }
    rowy[G.nr] = p - rbetween;
    // lay out and align each item in its area
    f32 cl = x->border[3] + x->padding[3], ct = x->border[0] + x->padding[0];
    for (i32 q = 0; q < G.ni; q++) {
        gal_gitem *g = &G.it[q];
        gal_box *y = &L->B[g->box];
        gal_cstyle const *ys = y->style;
        f32 ax = colx[g->c0], aw = colx[g->c1 - 1] + G.cols[g->c1 - 1].base - ax;
        f32 ay = rowy[g->r0], ah = rowy[g->r1 - 1] + G.rows[g->r1 - 1].base - ay;
        i32 js = ys->justify_self & 0x1f, as = ys->align_self & 0x1f;
        if (js == GAL_ALIGN_AUTO) js = s->justify_items & 0x1f;
        if (as == GAL_ALIGN_AUTO) as = s->align_items & 0x1f;
        if (js == GAL_ALIGN_LEGACY) js = GAL_ALIGN_NORMAL;
        b32 repl = L->X[g->box].replaced;
        // width
        f32 w = gal_boxsize_(y, &ys->width, aw, 1);
        if (w < 0) {
            if ((js == GAL_ALIGN_NORMAL && !repl) || js == GAL_ALIGN_STRETCH) {
                if (!g->aml && !g->amr) w = aw - g->ml - g->mr;
            }
            if (w < 0) {
                f32 mn, mx;
                gal_intrinsic_(L, g->box, &mn, &mx);
                if (repl) { f32 rw, rh; gal_replacedsizes_(L, g->box, aw, ah, &rw, &rh); mn = mx = rw; }
                f32 av = aw - g->ml - g->mr;
                w = mx < av ? mx : av;
                if (w < mn) w = mn;
            }
        }
        w = gal_clampw_(L, g->box, w, aw);
        // height
        f32 h = gal_boxsize_(y, &ys->height, ah, 0);
        b32 stretchh = h < 0 && ((as == GAL_ALIGN_NORMAL && !repl) || as == GAL_ALIGN_STRETCH) && !g->amt && !g->amb;
        if (stretchh) h = gal_clamph_(y, ah - g->mt - g->mb, ah);
        if (h < 0 && ys->aspect_ratio > 0 && !ys->aspect_auto) h = w / ys->aspect_ratio;
        gal_lsized_(L, g->box, w, h, aw, ah);
        y = &L->B[g->box];
        f32 freew = aw - y->w - g->ml - g->mr, freeh = ah - y->h - g->mt - g->mb;
        f32 ox = 0, oy = 0;
        if (g->aml && g->amr) ox = freew > 0 ? freew / 2 : 0;
        else if (g->aml) ox = freew > 0 ? freew : 0;
        else if (!g->amr) {
            switch (js) {
            case GAL_ALIGN_END: case GAL_ALIGN_FLEX_END: case GAL_ALIGN_SELF_END: case GAL_ALIGN_RIGHT: ox = freew; break;
            case GAL_ALIGN_CENTER: ox = freew / 2; break;
            }
        }
        if (g->amt && g->amb) oy = freeh > 0 ? freeh / 2 : 0;
        else if (g->amt) oy = freeh > 0 ? freeh : 0;
        else if (!g->amb) {
            switch (as) {
            case GAL_ALIGN_END: case GAL_ALIGN_FLEX_END: case GAL_ALIGN_SELF_END: oy = freeh; break;
            case GAL_ALIGN_CENTER: oy = freeh / 2; break;
            }
        }
        y->x = cl + ax + g->ml + ox;
        y->y = ct + ay + g->mt + oy;
        if (x->baseline < 0 && g->r0 == 0 && y->baseline >= 0) x->baseline = y->y + y->baseline;
    }
    if (x->baseline < 0) x->baseline = -1;
    L->X[b].lastbase = x->baseline;
    *contenth = gh;
}

static void gal_gridintrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc)
{
    gal_box *x = &L->B[b];
    gal_cstyle const *s = x->style;
    f32 colgap = s->column_gap.kind == GAL_L_NORMAL ? 0 : gal_lenpx_(&s->column_gap, 0);
    f32 res[2];
    for (i32 mode = 1; mode <= 2; mode++) {
        gal_mark mk = gal_save(L->t->arena);
        (void)mk;
        gal_gridset G;
        gal_gridplace_(L, b, -1, -1, colgap, 0, &G);
        for (i32 q = 0; q < G.ni; q++) {
            gal_box *y = &L->B[G.it[q].box];
            gal_edges_(y, 0);
            G.it[q].ml = y->margin[3]; G.it[q].mr = y->margin[1];
        }
        gal_gridtracks_(L, G.cols, G.nc, G.it, G.ni, 0, -1, colgap, 0, 0, mode, GAL_ALIGN_START);
        f32 sum = colgap * (f32)(G.nc > 0 ? G.nc - 1 : 0);
        for (i32 k = 0; k < G.nc; k++) sum += G.cols[k].base;
        res[mode - 1] = sum;
    }
    *minc = res[0];
    *maxc = res[1] < res[0] ? res[0] : res[1];
}
// ----------------------------------------------------------------------
// Layout: tables (CSS 2.1 section 17, with the automatic layout most
// browsers share)
// ----------------------------------------------------------------------
static b32 gal_isrowgroup_(i32 d)
{
    return d == GAL_DISPLAY_TABLE_ROW_GROUP || d == GAL_DISPLAY_TABLE_HEADER_GROUP || d == GAL_DISPLAY_TABLE_FOOTER_GROUP;
}

// Wrap the children [r0 .. after) of p in a new anonymous box of display.
static i32 gal_wrapanon_(gal_L *L, i32 p, i32 r0, i32 after, i32 display)
{
    i32 kind = display == GAL_DISPLAY_TABLE_CELL ? GAL_BOX_BLOCK : GAL_BOX_TABLE;
    gal_box *a = gal_bnew_(L, L->B[p].node, kind, gal_anonstyle_(L, L->B[p].style, display), -1);
    i32 ab = L->nb - 1;
    a->flags |= GAL_BF_ANON;
    gal_binsert_(L, p, ab, r0);
    for (i32 q = r0; q != after;) {
        i32 nx = L->B[q].next;
        gal_bmove_(L, q, ab);
        q = nx;
    }
    return ab;
}

// Make a table's children proper: rows in row groups, cells in rows.
static void gal_tablefix_(gal_L *L, i32 b)
{
    gal_box *x = &L->B[b];
    i32 d = x->style->display;
    i32 want;   // the display children must have
    if (d == GAL_DISPLAY_TABLE || d == GAL_DISPLAY_INLINE_TABLE) want = GAL_DISPLAY_TABLE_ROW_GROUP;
    else if (gal_isrowgroup_(d)) want = GAL_DISPLAY_TABLE_ROW;
    else if (d == GAL_DISPLAY_TABLE_ROW) want = GAL_DISPLAY_TABLE_CELL;
    else return;
    i32 c = x->first;
    while (c >= 0) {
        gal_box *y = &L->B[c];
        i32 yd = y->style->display;
        b32 ok;
        if (want == GAL_DISPLAY_TABLE_ROW_GROUP)
            ok = gal_isrowgroup_(yd) || yd == GAL_DISPLAY_TABLE_CAPTION || yd == GAL_DISPLAY_TABLE_COLUMN ||
                 yd == GAL_DISPLAY_TABLE_COLUMN_GROUP;
        else ok = yd == want && y->kind != GAL_BOX_TEXT;
        if (y->kind == GAL_BOX_TEXT && gal_allcollapsible_(L->X[c].text, y->style)) {
            // white space between table parts vanishes
            i32 nx = y->next;
            if (y->prev >= 0) L->B[y->prev].next = y->next; else L->B[b].first = y->next;
            if (y->next >= 0) L->B[y->next].prev = y->prev; else L->B[b].last = y->prev;
            y->parent = -1;
            c = nx;
            continue;
        }
        if (ok || (y->flags & GAL_BF_ABS)) { c = y->next; continue; }
        // a run of children that are not what the table part wants
        i32 r1 = c;
        for (i32 q = c; q >= 0; q = L->B[q].next) {
            gal_box *z = &L->B[q];
            i32 zd = z->style->display;
            b32 zok = want == GAL_DISPLAY_TABLE_ROW_GROUP
                ? (gal_isrowgroup_(zd) || zd == GAL_DISPLAY_TABLE_CAPTION || zd == GAL_DISPLAY_TABLE_COLUMN || zd == GAL_DISPLAY_TABLE_COLUMN_GROUP)
                : (zd == want && z->kind != GAL_BOX_TEXT);
            if (zok) break;
            r1 = q;
        }
        i32 after = L->B[r1].next;
        // rows directly in a table go in an anonymous row group; anything
        // else in a row group in an anonymous row; in a row, in a cell
        i32 wd = want;
        if (want == GAL_DISPLAY_TABLE_ROW_GROUP && yd != GAL_DISPLAY_TABLE_ROW && !gal_isrowgroup_(yd)) wd = GAL_DISPLAY_TABLE_ROW_GROUP;
        i32 ab = gal_wrapanon_(L, b, c, after, wd);
        x = &L->B[b];
        gal_tablefix_(L, ab);
        c = after;
    }
    for (c = L->B[b].first; c >= 0; c = L->B[c].next) {
        i32 yd = L->B[c].style->display;
        if (gal_isrowgroup_(yd) || yd == GAL_DISPLAY_TABLE_ROW) gal_tablefix_(L, c);
    }
}

// An HTML integer attribute (colspan, rowspan), or dflt.
static i32 gal_attrint_(gal_doc *d, i32 node, gal_atom a, i32 dflt, i32 lo, i32 hi)
{
    if (node <= 0) return dflt;
    gal_str v = gal_trim_(gal_attr_get(d, node, a));
    if (!v.len || !gal_isdigit_((u8)v.data[0])) return dflt;
    i64 r = 0;
    for (iz i = 0; i < v.len && gal_isdigit_((u8)v.data[i]); i++) if (r < 100000) r = r * 10 + (v.data[i] - '0');
    if (r < lo) r = lo;
    if (r > hi) r = hi;
    return (i32)r;
}

typedef struct { i32 box, row, col, rs, cs; f32 minw, maxw; } gal_tcell;

typedef struct {
    i32 *rows; i32 nrows;            // row boxes in display order
    gal_tcell *cells; i32 ncells;
    i32 ncols;
    f32 *colmin, *colmax, *colfix;   // colfix: a specified width (-1 none)
    f32 hs, vs;                      // border spacing
    b32 collapse;
} gal_tgrid;

// The rows of the table in order (header groups, bodies, footer groups),
// and the cell grid.
static void gal_tablegrid_(gal_L *L, i32 b, gal_tgrid *G)
{
    gal_box *x = &L->B[b];
    gal_doc *d = L->d;
    gal_zero_(G, (iz)sizeof(*G));
    G->collapse = x->style->border_collapse == GAL_BORDERCOLLAPSE_COLLAPSE;
    G->hs = G->collapse ? 0 : x->style->border_spacing[0];
    G->vs = G->collapse ? 0 : x->style->border_spacing[1];
    i32 cap = 0;
    for (i32 pass = 0; pass < 3; pass++) {
        for (i32 g = x->first; g >= 0; g = L->B[g].next) {
            i32 gd = L->B[g].style->display;
            if (!gal_isrowgroup_(gd)) continue;
            i32 ord = gd == GAL_DISPLAY_TABLE_HEADER_GROUP ? 0 : gd == GAL_DISPLAY_TABLE_FOOTER_GROUP ? 2 : 1;
            if (ord != pass) continue;
            for (i32 r = L->B[g].first; r >= 0; r = L->B[r].next) {
                if (L->B[r].style->display != GAL_DISPLAY_TABLE_ROW) continue;
                *PUSH(L->t, G->rows, G->nrows, cap) = r;
            }
        }
    }
    // place cells: occupied slots per row (rowspans from rows above)
    i32 ccap = 0;
    i32 *colfill = 0;   // for each column, the row up to which it is taken
    i32 nfill = 0, cfill = 0;
    for (i32 ri = 0; ri < G->nrows; ri++) {
        i32 col = 0;
        // the row's group: rowspan 0 spans to its end
        i32 gend = ri;
        while (gend + 1 < G->nrows && L->B[G->rows[gend + 1]].parent == L->B[G->rows[ri]].parent) gend++;
        for (i32 c = L->B[G->rows[ri]].first; c >= 0; c = L->B[c].next) {
            gal_box *y = &L->B[c];
            if (y->style->display != GAL_DISPLAY_TABLE_CELL) continue;
            while (col < nfill && colfill[col] > ri) col++;
            i32 node = (y->flags & GAL_BF_ANON) ? 0 : y->node;
            i32 cs = gal_attrint_(d, node, GAL_A_colspan, 1, 1, 1000);
            i32 rs = gal_attrint_(d, node, GAL_A_rowspan, 1, 0, 65534);
            if (rs == 0) rs = gend - ri + 1;
            if (ri + rs > G->nrows) rs = G->nrows - ri;
            if (rs < 1) rs = 1;
            if (col + cs > GAL_MAX_TRACKS) cs = GAL_MAX_TRACKS - col > 0 ? GAL_MAX_TRACKS - col : 1;
            gal_tcell *tc = PUSH(L->t, G->cells, G->ncells, ccap);
            tc->box = c; tc->row = ri; tc->col = col; tc->rs = rs; tc->cs = cs;
            while (nfill < col + cs) *PUSH(L->t, colfill, nfill, cfill) = 0;
            for (i32 k = col; k < col + cs; k++) colfill[k] = ri + rs;
            col += cs;
            if (col > G->ncols) G->ncols = col;
        }
    }
    if (nfill > G->ncols) G->ncols = nfill;
}

// Column minimum and maximum widths from the cells (and col elements).
static void gal_tablecols_(gal_L *L, i32 b, gal_tgrid *G, f32 tablew)
{
    i32 nc = G->ncols;
    G->colmin = NEW(L->t, nc + 1, f32);
    G->colmax = NEW(L->t, nc + 1, f32);
    G->colfix = NEW(L->t, nc + 1, f32);
    for (i32 k = 0; k < nc; k++) G->colfix[k] = -1;
    // col and colgroup widths
    i32 ci = 0;
    gal_box *x = &L->B[b];
    for (i32 c = x->first; c >= 0 && ci < nc; c = L->B[c].next) {
        gal_box *y = &L->B[c];
        i32 yd = y->style->display;
        if (yd != GAL_DISPLAY_TABLE_COLUMN && yd != GAL_DISPLAY_TABLE_COLUMN_GROUP) continue;
        i32 first = y->first;
        if (yd == GAL_DISPLAY_TABLE_COLUMN_GROUP && first >= 0) {
            for (i32 cc = first; cc >= 0 && ci < nc; cc = L->B[cc].next) {
                gal_box *z = &L->B[cc];
                i32 span = gal_attrint_(L->d, z->node, GAL_A_span, 1, 1, 1000);
                f32 w = z->style->width.kind == GAL_L_LEN && !z->style->width.haspct ? z->style->width.px : -1;
                for (i32 s2 = 0; s2 < span && ci < nc; s2++, ci++) G->colfix[ci] = w;
            }
            continue;
        }
        i32 span = gal_attrint_(L->d, y->node, GAL_A_span, 1, 1, 1000);
        f32 w = y->style->width.kind == GAL_L_LEN && !y->style->width.haspct ? y->style->width.px : -1;
        for (i32 s2 = 0; s2 < span && ci < nc; s2++, ci++) G->colfix[ci] = w;
    }
    // single-column cells first, then spanning cells add what they need
    for (i32 pass = 0; pass < 2; pass++) {
        for (i32 q = 0; q < G->ncells; q++) {
            gal_tcell *tc = &G->cells[q];
            if ((tc->cs == 1) != (pass == 0)) continue;
            gal_box *y = &L->B[tc->box];
            f32 mn, mx;
            gal_intrinsic_(L, tc->box, &mn, &mx);
            f32 spec = -1;
            if (y->style->width.kind == GAL_L_LEN && !y->style->width.haspct) {
                gal_edges_(y, 0);
                spec = y->style->width.px + (y->style->box_sizing == GAL_BOXSIZING_CONTENT_BOX ? gal_pbh_(y) : 0);
                if (spec < mn) spec = mn;
                mx = spec;
            }
            tc->minw = mn;
            tc->maxw = mx;
            if (tc->cs == 1) {
                if (mn > G->colmin[tc->col]) G->colmin[tc->col] = mn;
                if (mx > G->colmax[tc->col]) G->colmax[tc->col] = mx;
                if (spec >= 0 && spec > G->colfix[tc->col]) G->colfix[tc->col] = spec;
            } else {
                f32 hmn = G->hs * (f32)(tc->cs - 1), hmx = hmn;
                for (i32 k = tc->col; k < tc->col + tc->cs; k++) { hmn += G->colmin[k]; hmx += G->colmax[k]; }
                if (mn > hmn) {
                    f32 extra = (mn - hmn) / (f32)tc->cs;
                    for (i32 k = tc->col; k < tc->col + tc->cs; k++) G->colmin[k] += extra;
                }
                if (mx > hmx) {
                    // spread in proportion to the columns' max widths
                    f32 sum = 0;
                    for (i32 k = tc->col; k < tc->col + tc->cs; k++) sum += G->colmax[k];
                    for (i32 k = tc->col; k < tc->col + tc->cs; k++)
                        G->colmax[k] += sum > 0 ? (mx - hmx) * G->colmax[k] / sum : (mx - hmx) / (f32)tc->cs;
                }
            }
        }
    }
    for (i32 k = 0; k < nc; k++) {
        if (G->colfix[k] >= 0) {
            if (G->colfix[k] < G->colmin[k]) G->colfix[k] = G->colmin[k];
            G->colmax[k] = G->colfix[k] > G->colmin[k] ? G->colfix[k] : G->colmin[k];
        }
        if (G->colmax[k] < G->colmin[k]) G->colmax[k] = G->colmin[k];
    }
    (void)tablew;
}

// The table's edges in the box: in the collapsing model, half the outer
// cells' borders (approximated by the table's own border).
static f32 gal_tablepbh_(gal_box *x) { return gal_pbh_(x); }

static void gal_tableintrinsic_(gal_L *L, i32 b, f32 *minc, f32 *maxc)
{
    gal_tgrid G;
    gal_tablegrid_(L, b, &G);
    gal_tablecols_(L, b, &G, -1);
    f32 mn = G.hs * (f32)(G.ncols + 1), mx = mn;
    if (!G.ncols) mn = mx = 0;
    for (i32 k = 0; k < G.ncols; k++) { mn += G.colmin[k]; mx += G.colmax[k]; }
    // captions widen the table
    for (i32 c = L->B[b].first; c >= 0; c = L->B[c].next) {
        if (L->B[c].style->display != GAL_DISPLAY_TABLE_CAPTION) continue;
        f32 a, cc;
        gal_intrinsic_(L, c, &a, &cc);
        if (a > mn) mn = a;
    }
    *minc = mn;
    *maxc = mx < mn ? mn : mx;
}

// The height a box's content needs: its lines and in-flow children, plus
// its bottom padding and border (what the box would be with height auto).
static f32 gal_contentextent_(gal_L *L, i32 b)
{
    gal_box *x = &L->B[b];
    f32 bot = x->border[0] + x->padding[0];
    for (i32 l = x->line; l < x->line + x->nlines && l < L->nln; l++) {
        if (L->ln[l].box == b && L->ln[l].y + L->ln[l].h > bot) bot = L->ln[l].y + L->ln[l].h;
    }
    for (i32 c = x->first; c >= 0; c = L->B[c].next) {
        gal_box *y = &L->B[c];
        if (y->kind == GAL_BOX_INLINE || y->kind == GAL_BOX_TEXT || y->kind == GAL_BOX_BR || (y->flags & (GAL_BF_ABS | GAL_BF_INLINE)) || y->kind == GAL_BOX_MARKER) continue;
        if (y->y + y->h + y->margin[2] > bot) bot = y->y + y->h + y->margin[2];
    }
    return bot + x->padding[2] + x->border[2];
}

// Move the content of a box down by dy (cell vertical alignment).
static void gal_shiftcontent_(gal_L *L, i32 b, f32 dy)
{
    gal_box *x = &L->B[b];
    for (i32 c = x->first; c >= 0; c = L->B[c].next) {
        gal_box *y = &L->B[c];
        if (y->kind == GAL_BOX_INLINE || y->kind == GAL_BOX_TEXT || y->kind == GAL_BOX_BR || (y->flags & GAL_BF_INLINE && 0)) continue;
        y->y += dy;
    }
    for (i32 l = x->line; l < x->line + x->nlines && l < L->nln; l++) {
        if (L->ln[l].box != b) continue;
        L->ln[l].y += dy;
        L->ln[l].baseline += dy;
    }
    gal_lb *X = &L->X[b];
    for (i32 r = X->run0; r < X->run1 && r < L->nrn; r++) {
        i32 l = L->rn[r].line;
        if (l >= x->line && l < x->line + x->nlines) { L->rn[r].y += dy; L->rn[r].baseline += dy; }
    }
    for (i32 f = X->frag0; f < X->frag1 && f < L->nfr; f++) {
        i32 l = L->fr[f].line;
        if (l >= x->line && l < x->line + x->nlines) L->fr[f].y += dy;
    }
    if (x->baseline >= 0) x->baseline += dy;
    if (L->X[b].lastbase >= 0) L->X[b].lastbase += dy;
    // atomic inlines and floats on its lines are children with y set
}

static void gal_ltable_(gal_L *L, i32 b, gal_lc const *c, f32 *contenth)
{
    gal_box *x = &L->B[b];
    gal_tgrid G;
    gal_tablegrid_(L, b, &G);
    f32 tw = x->w - gal_tablepbh_(x);   // the table's content width
    gal_tablecols_(L, b, &G, tw);
    i32 nc = G.ncols;
    f32 *cw = NEW(L->t, nc + 1, f32);
    f32 avail = tw - G.hs * (f32)(nc + 1);
    if (avail < 0) avail = 0;
    f32 summin = 0, summax = 0;
    for (i32 k = 0; k < nc; k++) { summin += G.colmin[k]; summax += G.colmax[k]; }
    b32 fixedlayout = x->style->table_layout == GAL_TABLELAYOUT_FIXED && x->style->width.kind != GAL_L_AUTO;
    if (fixedlayout) {
        // widths from the columns and the first row; the rest share equally
        f32 used = 0;
        i32 nfree = 0;
        for (i32 k = 0; k < nc; k++) cw[k] = -1;
        for (i32 k = 0; k < nc; k++) if (G.colfix[k] >= 0 && !(G.colfix[k] == G.colmin[k] && 0)) cw[k] = G.colfix[k];
        for (i32 q = 0; q < G.ncells; q++) {
            gal_tcell *tc = &G.cells[q];
            if (tc->row != 0 || tc->cs != 1) continue;
            gal_box *y = &L->B[tc->box];
            if (y->style->width.kind == GAL_L_LEN && !y->style->width.haspct) {
                gal_edges_(y, tw);
                cw[tc->col] = y->style->width.px + (y->style->box_sizing == GAL_BOXSIZING_CONTENT_BOX ? gal_pbh_(y) : 0);
            }
        }
        for (i32 k = 0; k < nc; k++) { if (cw[k] >= 0) used += cw[k]; else nfree++; }
        f32 rest = avail - used;
        for (i32 k = 0; k < nc; k++) if (cw[k] < 0) cw[k] = nfree ? (rest > 0 ? rest / (f32)nfree : 0) : 0;
        if (!nfree && rest > 0 && nc) for (i32 k = 0; k < nc; k++) cw[k] += used > 0 ? rest * cw[k] / used : rest / (f32)nc;
    } else if (avail >= summax) {
        // extra space: to the columns without a fixed width first, in
        // proportion to their max widths
        f32 extra = avail - summax, sumauto = 0;
        i32 nauto = 0;
        for (i32 k = 0; k < nc; k++) if (G.colfix[k] < 0) { sumauto += G.colmax[k]; nauto++; }
        for (i32 k = 0; k < nc; k++) {
            cw[k] = G.colmax[k];
            if (nauto) {
                if (G.colfix[k] < 0) cw[k] += sumauto > 0 ? extra * G.colmax[k] / sumauto : extra / (f32)nauto;
            } else cw[k] += summax > 0 ? extra * G.colmax[k] / summax : extra / (f32)(nc ? nc : 1);
        }
    } else if (avail > summin) {
        f32 f = summax > summin ? (avail - summin) / (summax - summin) : 0;
        for (i32 k = 0; k < nc; k++) cw[k] = G.colmin[k] + (G.colmax[k] - G.colmin[k]) * f;
    } else {
        for (i32 k = 0; k < nc; k++) cw[k] = G.colmin[k];
    }
    f32 *colx = NEW(L->t, nc + 2, f32);
    f32 cl = x->border[3] + x->padding[3];
    f32 px = cl + G.hs;
    for (i32 k = 0; k < nc; k++) { colx[k] = px; px += cw[k] + G.hs; }
    colx[nc] = px;
    // captions on top (and bottom)
    f32 y = x->border[0] + x->padding[0];
    for (i32 cpos = 0; cpos < 1; cpos++) {
        for (i32 cb = x->first; cb >= 0; cb = L->B[cb].next) {
            gal_box *cap = &L->B[cb];
            if (cap->style->display != GAL_DISPLAY_TABLE_CAPTION || cap->style->caption_side != GAL_CAPTIONSIDE_TOP) continue;
            gal_edges_(cap, tw);
            gal_blockwidth_(L, cb, tw, tw);
            gal_lc cc;
            gal_zero_(&cc, (iz)sizeof(cc));
            cc.cbw = tw;
            cc.cbh = -1;
            gal_lbox_(L, cb, &cc);
            cap = &L->B[cb];
            cap->x = cl + cap->margin[3];
            cap->y = y + cap->margin[0];
            y = cap->y + cap->h + cap->margin[2];
        }
    }
    f32 gridtop = y;
    // rows: lay out the cells at their widths; row heights
    i32 nr = G.nrows;
    f32 *rh = NEW(L->t, nr + 1, f32), *rbase = NEW(L->t, nr + 1, f32);
    for (i32 r = 0; r < nr; r++) {
        gal_box *rb = &L->B[G.rows[r]];
        f32 hs = gal_boxsize_(rb, &rb->style->height, -1, 0);
        rh[r] = hs > 0 ? hs : 0;
    }
    for (i32 q = 0; q < G.ncells; q++) {
        gal_tcell *tc = &G.cells[q];
        f32 w = colx[tc->col + tc->cs] - G.hs - colx[tc->col];
        gal_lsized_(L, tc->box, w, -1, tw, -1);
        gal_box *cb = &L->B[tc->box];
        f32 hspec = gal_boxsize_(cb, &cb->style->height, -1, 0);
        if (hspec > cb->h) cb->h = hspec;
        if (cb->style->vertical_align == GAL_VALIGN_BASELINE && tc->rs == 1) {
            f32 bl = cb->baseline >= 0 ? cb->baseline : cb->h - cb->border[2] - cb->padding[2];
            if (bl > rbase[tc->row]) rbase[tc->row] = bl;
        }
    }
    // baseline cells raise their row
    for (i32 q = 0; q < G.ncells; q++) {
        gal_tcell *tc = &G.cells[q];
        gal_box *cb = &L->B[tc->box];
        f32 need = cb->h;
        if (cb->style->vertical_align == GAL_VALIGN_BASELINE && tc->rs == 1) {
            f32 bl = cb->baseline >= 0 ? cb->baseline : cb->h - cb->border[2] - cb->padding[2];
            need = cb->h + (rbase[tc->row] - bl);
        }
        if (tc->rs == 1 && need > rh[tc->row]) rh[tc->row] = need;
    }
    for (i32 q = 0; q < G.ncells; q++) {
        gal_tcell *tc = &G.cells[q];
        if (tc->rs == 1) continue;
        f32 have = G.vs * (f32)(tc->rs - 1);
        for (i32 r = tc->row; r < tc->row + tc->rs; r++) have += rh[r];
        f32 need = L->B[tc->box].h;
        if (need > have) rh[tc->row + tc->rs - 1] += need - have;
    }
    // a table taller than its rows: extra height to the rows
    f32 rowsum = G.vs * (f32)(nr + 1);
    for (i32 r = 0; r < nr; r++) rowsum += rh[r];
    if (!nr) rowsum = 0;
    f32 hspec = gal_boxsize_(x, &x->style->height, c->cbh, 0);
    if (hspec >= 0 && nr) {
        f32 want = hspec - gal_pbv_(x) - (gridtop - x->border[0] - x->padding[0]);
        if (want > rowsum) {
            f32 extra = (want - rowsum) / (f32)nr;
            for (i32 r = 0; r < nr; r++) rh[r] += extra;
            rowsum = want;
        }
    }
    f32 *rowy = NEW(L->t, nr + 2, f32);
    f32 py = gridtop + G.vs;
    for (i32 r = 0; r < nr; r++) { rowy[r] = py; py += rh[r] + G.vs; }
    rowy[nr] = py;
    // place cells; stretch them to their rows; vertical alignment
    for (i32 q = 0; q < G.ncells; q++) {
        gal_tcell *tc = &G.cells[q];
        gal_box *cb = &L->B[tc->box];
        f32 h = rowy[tc->row + tc->rs] - G.vs - rowy[tc->row];
        f32 ch = gal_contentextent_(L, tc->box);
        f32 dy = 0;
        switch (cb->style->vertical_align) {
        case GAL_VALIGN_MIDDLE: dy = (h - ch) / 2; break;
        case GAL_VALIGN_BOTTOM: dy = h - ch; break;
        case GAL_VALIGN_BASELINE: case GAL_VALIGN_SUB: case GAL_VALIGN_SUPER: case GAL_VALIGN_LENGTH:
        case GAL_VALIGN_TEXT_TOP: case GAL_VALIGN_TEXT_BOTTOM:
            if (tc->rs == 1) {
                f32 bl = cb->baseline >= 0 ? cb->baseline : cb->h - cb->border[2] - cb->padding[2];
                dy = rbase[tc->row] - bl;
            }
            break;
        }
        if (dy < 0) dy = 0;
        if (dy) gal_shiftcontent_(L, tc->box, dy);
        cb->h = h;
        // the cell's position: relative to its row (rows to their groups)
        cb->x = colx[tc->col];
        cb->y = rowy[tc->row];
    }
    // rows and row groups: they span the columns; cells are relative to
    // the table, so give them the table as their reference
    f32 rx = colx[0], rw = nc ? colx[nc] - G.hs - colx[0] : 0;
    for (i32 r = 0; r < nr; r++) {
        gal_box *rb = &L->B[G.rows[r]];
        rb->x = rx; rb->y = rowy[r]; rb->w = rw; rb->h = rh[r];
        L->X[G.rows[r]].relto = b;
    }
    for (i32 q = 0; q < G.ncells; q++) L->X[G.cells[q].box].relto = b;
    for (i32 g = x->first; g >= 0; g = L->B[g].next) {
        gal_box *gb = &L->B[g];
        if (!gal_isrowgroup_(gb->style->display)) {
            if (gb->style->display == GAL_DISPLAY_TABLE_COLUMN || gb->style->display == GAL_DISPLAY_TABLE_COLUMN_GROUP) {
                gb->x = rx; gb->y = gridtop; gb->w = 0; gb->h = 0;
            }
            continue;
        }
        f32 y0 = GAL_INF, y1 = -GAL_INF;
        for (i32 r = 0; r < nr; r++) {
            if (L->B[G.rows[r]].parent != g) continue;
            if (rowy[r] < y0) y0 = rowy[r];
            if (rowy[r] + rh[r] > y1) y1 = rowy[r] + rh[r];
        }
        if (y0 > y1) { y0 = y1 = gridtop; }
        gb->x = rx; gb->y = y0; gb->w = rw; gb->h = y1 - y0;
        L->X[g].relto = b;
    }
    y = gridtop + rowsum;
    // bottom captions
    for (i32 cb = x->first; cb >= 0; cb = L->B[cb].next) {
        gal_box *cap = &L->B[cb];
        if (cap->style->display != GAL_DISPLAY_TABLE_CAPTION || cap->style->caption_side != GAL_CAPTIONSIDE_BOTTOM) continue;
        gal_blockwidth_(L, cb, tw, tw);
        gal_lc cc;
        gal_zero_(&cc, (iz)sizeof(cc));
        cc.cbw = tw;
        cc.cbh = -1;
        gal_lbox_(L, cb, &cc);
        cap = &L->B[cb];
        cap->x = cl + cap->margin[3];
        cap->y = y + cap->margin[0];
        y = cap->y + cap->h + cap->margin[2];
    }
    // the table's baseline: its first row's
    if (nr) x->baseline = rowy[0] + rbase[0];
    L->X[b].lastbase = x->baseline;
    *contenth = y - (x->border[0] + x->padding[0]);
}

// The collapsing border model, resolved once before layout: every edge
// between cells (and the table's outer edges) takes the widest of the
// borders meeting there (ties and styles are not ranked further); each
// cell then has half of each of its edges, and the table half of its
// outer ones. Cells and the table get adjusted copies of their styles.
static void gal_tablecollapse_(gal_L *L, i32 b)
{
    gal_box *x = &L->B[b];
    if (x->style->border_collapse != GAL_BORDERCOLLAPSE_COLLAPSE) return;
    gal_tgrid G;
    gal_tablegrid_(L, b, &G);
    i32 nr = G.nrows, nc = G.ncols;
    if (!nr || !nc || (iz)nr * nc > 1 << 22) return;
    // edge widths: horizontal edges (nr+1) x nc, vertical edges nr x (nc+1)
    f32 *he = NEW(L->t, (iz)(nr + 1) * nc, f32), *ve = NEW(L->t, (iz)nr * (nc + 1), f32);
    gal_cstyle const *ts = x->style;
    for (i32 k = 0; k < nc; k++) {
        if (ts->border_width[0] > he[k]) he[k] = ts->border_width[0];
        if (ts->border_width[2] > he[(iz)nr * nc + k]) he[(iz)nr * nc + k] = ts->border_width[2];
    }
    for (i32 r = 0; r < nr; r++) {
        if (ts->border_width[3] > ve[(iz)r * (nc + 1)]) ve[(iz)r * (nc + 1)] = ts->border_width[3];
        if (ts->border_width[1] > ve[(iz)r * (nc + 1) + nc]) ve[(iz)r * (nc + 1) + nc] = ts->border_width[1];
    }
    for (i32 q = 0; q < G.ncells; q++) {
        gal_tcell *tc = &G.cells[q];
        gal_cstyle const *s = L->B[tc->box].style;
        for (i32 k = tc->col; k < tc->col + tc->cs && k < nc; k++) {
            f32 *t0 = &he[(iz)tc->row * nc + k], *t1 = &he[(iz)(tc->row + tc->rs) * nc + k];
            if (s->border_width[0] > *t0) *t0 = s->border_width[0];
            if (s->border_width[2] > *t1) *t1 = s->border_width[2];
        }
        for (i32 r = tc->row; r < tc->row + tc->rs && r < nr; r++) {
            f32 *l0 = &ve[(iz)r * (nc + 1) + tc->col], *l1 = &ve[(iz)r * (nc + 1) + tc->col + tc->cs];
            if (s->border_width[3] > *l0) *l0 = s->border_width[3];
            if (s->border_width[1] > *l1) *l1 = s->border_width[1];
        }
    }
    for (i32 q = 0; q < G.ncells; q++) {
        gal_tcell *tc = &G.cells[q];
        gal_cstyle *s = NEW(L->t, 1, gal_cstyle);
        *s = *L->B[tc->box].style;
        f32 top = 0, bot = 0, left = 0, right = 0;
        for (i32 k = tc->col; k < tc->col + tc->cs && k < nc; k++) {
            f32 a = he[(iz)tc->row * nc + k], c = he[(iz)(tc->row + tc->rs) * nc + k];
            if (a > top) top = a;
            if (c > bot) bot = c;
        }
        for (i32 r = tc->row; r < tc->row + tc->rs && r < nr; r++) {
            f32 a = ve[(iz)r * (nc + 1) + tc->col], c = ve[(iz)r * (nc + 1) + tc->col + tc->cs];
            if (a > left) left = a;
            if (c > right) right = c;
        }
        s->border_width[0] = top / 2; s->border_width[2] = bot / 2;
        s->border_width[3] = left / 2; s->border_width[1] = right / 2;
        L->B[tc->box].style = s;
    }
    // the table: half its outer edges (the first row's and column's)
    gal_cstyle *t2 = NEW(L->t, 1, gal_cstyle);
    *t2 = *ts;
    t2->border_width[0] = he[0] / 2;
    t2->border_width[2] = he[(iz)nr * nc] / 2;
    t2->border_width[3] = ve[0] / 2;
    t2->border_width[1] = ve[nc] / 2;
    t2->padding[0].px = t2->padding[1].px = t2->padding[2].px = t2->padding[3].px = 0;
    t2->padding[0].pct = t2->padding[1].pct = t2->padding[2].pct = t2->padding[3].pct = 0;
    x->style = t2;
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

int32_t gal_hostfetch(void *ctx, gal_str base, gal_str url, gal_arena *a, gal_str *out)
{
    char path[4096];
    iz n = 0;
    b32 allowabs = ctx && *(int32_t *)ctx;
    if (url.len > 7 && gal_strieq_((gal_str){url.data, 7}, S("file://"))) { url.data += 7; url.len -= 7; }
    for (iz i = 0; i < url.len; i++) if (url.data[i] == ':' ) return 0;   // other schemes
    if (url.len && url.data[0] == '/') {
        if (!allowabs) return 0;
    } else {
        if (base.len > 7 && gal_strieq_((gal_str){base.data, 7}, S("file://"))) { base.data += 7; base.len -= 7; }
        iz slash = -1;
        for (iz i = 0; i < base.len; i++) if (base.data[i] == '/') slash = i;
        if (slash >= 0) {
            if (slash + 1 >= (iz)sizeof(path)) return 0;
            gal_cpy_(path, base.data, slash + 1);
            n = slash + 1;
        }
    }
    // the query and fragment are not part of a file name
    iz ul = 0;
    while (ul < url.len && url.data[ul] != '?' && url.data[ul] != '#') ul++;
    if (n + ul + 1 > (iz)sizeof(path)) return 0;
    gal_cpy_(path + n, url.data, ul);
    n += ul;
    path[n] = 0;
    gal_str r = gal_readfile(a, path);
    if (!r.data) return 0;
    *out = r;
    return 1;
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
