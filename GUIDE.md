# Galley guide: the host, extensions, limits, security

This guide is for programs that embed Galley. The header (`galley.h`)
is the reference for every function and type; this file explains how
the parts fit together.

## The pipeline

1. `gal_new(arena, host)` makes a context: the host callbacks, the
   compiled user-agent style sheet, and any extensions. Register
   extensions now; the context is read-only once a document uses it, so
   documents on many threads can share it.
2. `gal_parse(cx, arena, html)` builds a document. The source is not
   copied; keep it alive as long as the document.
3. Set `doc->url` (the base for linked sheets), add host sheets with
   `gal_add_sheet`, then `gal_style(doc, &media)`.
4. `gal_layout(doc, &media)` lays out the box tree for the viewport.
5. Read `doc->boxes`, `doc->lines`, `doc->frags`, `doc->runs` and
   `doc->styles`; query with `gal_box_of` and `gal_hit`.

`gal_style` and `gal_layout` may be called again with other media (a
resize, print): each call replaces the previous results. Memory comes
from the document's arena and is freed with it (`gal_freechain`, or the
host's own arena management).

Declarative shadow DOM: a `<template shadowrootmode=open|closed>` that is
the first in a valid host becomes the host's shadow root. It stays in
the node tree, flagged `GAL_N_SHADOWROOT` (the host `GAL_N_SHADOWHOST`),
with the shadow tree as its children. Sheets inside apply only there,
with `:host`, `:host()`, `:host-context()` and `::slotted()`; document
rules do not reach in. Styles inherit, and boxes are built, along the
flat tree: the host's boxes come from its shadow tree, and each `<slot>`
(display: contents) holds the light children assigned to it by `slot=`
name, or its own fallback content when none are. `::part()` is not
supported.

## Memory and failure

Galley allocates only from arenas the caller provides. A fixed arena
(`beg`, `end`, no `grow`) bounds memory exactly; a growing arena calls
`grow` for blocks and `drop` to free them. When memory runs out, the
operation unwinds to the public entry point, which returns 0 and marks
the document (`gal_failed`). Nothing is left half-built in a way that
can crash: a failed document can still be freed, and dumped.

Workers (below) allocate from their own arenas, made with the
document arena's `grow`, which must therefore be thread-safe when
workers are used.

## Host callbacks

Every callback is optional; `ctx` in `gal_host` is passed to each.

- `measure(ctx, font, size, runs, n, widths)`: advance widths of `n`
  runs of text (no line breaks; white space already processed) in the
  font at the size, in CSS px. Galley calls it in large batches, from
  worker threads when workers are given. Do not add `letter-spacing`
  or `word-spacing`: Galley adds them itself.
- `metrics(ctx, font, size, &m)`: ascent and descent (both positive),
  line gap, x-height, cap height, the advance of "0" and of U+6C34. Line
  heights come from these (`line-height: normal` is ascent + descent +
  line gap). `avgchar` and `maxchar` (the font's OS/2 average character
  width and its widest character) size text fields as browsers do;
  leave them 0 to use the "0" advance and no extra. Called from style workers (for `ex` and `ch` units) and
  during layout.
- `font(ctx, &req)`: font matching, from `font-family` (in order, with
  generic families), weight, style and stretch, to a handle of the
  host's choosing. Called from style workers, once per element whose
  font differs from its parent's.
- `fontface(ctx, &face)`: an `@font-face` rule whose conditions hold,
  reported by `gal_style` before any element is styled (and kept in
  `doc->fontfaces`). Load the font (fetch `src` against `base`) and make
  `font` match its family, weight, style and stretch. Faces are reported
  again on each `gal_style`; keep a set. On the calling thread.
- `breaks(ctx, text, lang, out)`: line break opportunities, one class
  per byte (`GAL_BRK_`). Plug UAX #14 or a hyphenator in here. The
  default allows breaks after spaces, after hyphens between letters,
  and between ideographs. Called on the thread that calls `gal_layout`.
- `image(ctx, tag, url, &w, &h)`: the intrinsic size of an image (or
  other replaced element). Return 0 when unknown. Called during layout,
  on its thread. For `<img>`, `url` is the source `gal_image_source`
  selects (picture sources, srcset and sizes against the media's dpr);
  layout divides the size by the candidate's density. Call
  `gal_image_source` yourself to fetch and paint the same image.
- `fetch(ctx, base, url, arena, &out)`: the text of a linked or imported
  style sheet. Resolve `url` against `base` as you see fit. Called on
  the calling thread for `<link>`, and from sheet workers for `@import`.
  `gal_hostfetch` (hosted) reads local files relative to the base.
- `diag(ctx, &diag)`: parse errors, invalid declarations and selectors,
  load failures, limits reached. Only on the calling thread.
- `execute`, `raise`: unwinding, for compilers without
  `__builtin_setjmp` or to use C++ exceptions (see `galley.h`).

The defaults make Galley deterministic with no host at all: every code
point advances 1em, ascent 0.8em and descent 0.2em (the Ahem font, as
browsers' layout tests use). Galley's own tests compare against
Chromium with those metrics.

## Threads

Separate documents need nothing: there is no global state. Within one
document, give workers with `gal_threads` (`run` calls a job for every
index on threads numbered `0..nworkers-1`), or `gal_hostthreads(cx, n)`
on pthreads. What runs in parallel:

- style sheets compile one per job;
- elements are styled level by level down the tree, each level in
  chunks of 64 elements, results stored by element index;
- text is processed (white space, transforms, break opportunities) in
  jobs of 128 inline formatting contexts, the pieces joined in order;
- text is measured in batches of 256 text boxes.

Output is byte-identical whatever the thread count (tested, also under
ThreadSanitizer). Host callbacks marked above as called from workers
must be thread-safe.

## Extensions

Extensions are tables in the context, registered after `gal_new` and
before any document uses the context.

- `gal_ext_pseudoclass(cx, "--name", fn, ctx)`: `:--name` and
  `:--name(arg)` in selectors; `fn(ctx, doc, node, arg)` decides.
- `gal_ext_uastyle(cx, css)`: more user-agent rules, typically the
  defaults of custom elements (`my-card { display: block }`).
- `gal_ext_unit(cx, "rpx", px, em, vw, vh)`: a unit as a linear
  combination; `1rpx` = px + em·font-size + vw·1vw + vh·1vh.
- `gal_ext_property(cx, "--size", "<length>", inherits, "0px")`: a
  typed custom property: its value is parsed by the syntax and computed
  (lengths to px, colors resolved); invalid values fall back to the
  initial value. Sheets can do the same with `@property`.
- `gal_ext_function(cx, "--double", fn, ctx)`: `--double(5px)` anywhere
  `var()` may appear; `fn` gets the arguments (after `var()`
  substitution) and writes replacement CSS text.
- `gal_ext_atrule(cx, "--note", fn, ctx)`: `@--note ... { ... }` in
  sheets; `fn` sees the prelude and block as tokens (parse them with
  `gal_css_parse`).
- `gal_ext_display(cx, "--masonry", fn, ctx)`: `display: --masonry`
  lays the box's children out with `fn`, which sizes each child with
  `gal_lctx_layout`, places it with `gal_lctx_place`, walks children
  with `gal_lctx_first` and `gal_lctx_next`, and reports the content
  size.
- `gal_ext_computed(cx, fn, ctx)`: a hook called with every element's
  computed style (and each generated pseudo-element's) after it is
  computed, before its children; it may change it. Called from workers.

## Limits and security

Galley is meant to process hostile input: pages and style sheets from
anywhere. The stance:

- **No crash, hang or unreported out-of-memory on any input.** Every
  failure is reported through the return value and `gal_failed`.
- **Bounded work.** Every bound is a macro in the header's "Limits"
  section: tree depth (512), nodes (16M), attributes per element (256),
  CSS nesting (64), style sheets (256) and `@import` depth (8), selector
  length (256) and nesting (16), `var()` growth (1 MB per value), `calc()`
  size (256 nodes), grid tracks (1000), lengths (`GAL_MAX_PX`, 2^25 px,
  larger ones clamped). Input past a limit is cut off as
  documented there, and reported once as `GAL_D_LIMIT`.
- **No algorithm quadratic in the input** where browsers are linear:
  selector matching gives up early per combinator, `:has()` with a
  single compound argument and `:nth-child(of S)` are computed once per
  tree or sibling list, nested flex and grid containers reuse layout
  results, float queries skip floats above the line. `bench/hostile.py`
  generates the worst cases we know; their times grow linearly.
- **Bounded stack.** Parsing and styling use explicit stacks. Layout
  recurses once per nesting level, bounded by the depth limit: about
  1 MB of stack at the default limit in the worst case (inline blocks
  nested 500 deep). Lower `GAL_MAX_DEPTH` for smaller stacks.
- **Tested** with libFuzzer, AddressSanitizer and UndefinedBehaviorSanitizer
  on three targets (HTML; CSS; the whole pipeline), with allocation
  failures injected at chosen points. `fuzz/corpus/` holds the corpora.

Not in scope: scripts never run (`<script>` content is kept as text),
and Galley makes no network requests itself; all loading goes through
the host's `fetch`, which decides what may be loaded.
