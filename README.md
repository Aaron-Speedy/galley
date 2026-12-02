# galley

A single-header C99 library that handles HTML and CSS without a
browser. It parses HTML (the WHATWG algorithm, with all of its error
recovery), parses CSS, matches selectors, runs the cascade, computes
every property's value, and lays the document out into a box tree:
block and inline formatting, floats, positioning, flexbox, grid and
tables. It draws nothing. Text measurement, fonts, images, line breaking
and linked style sheets come from the host through callbacks, with
deterministic defaults.

A galley is the tray where type is set into columns and proofed before
printing: it composes and measures, and never prints.

The name was chosen because no well-known HTML or CSS library uses it,
and its prefix (`gal_`) is short and distinct.

## Using it

    #define GALLEY_IMPLEMENTATION   // in exactly one translation unit
    #define GALLEY_HOSTED           // optional: malloc, files, pthreads
    #include "galley.h"

    gal_arena  a  = gal_newarena(1 << 20);
    gal_host   h  = {0};
    h.fetch       = gal_hostfetch;        // <link> and @import from files
    gal_ctx   *cx = gal_new(&a, &h);
    gal_hostthreads(cx, 0);               // optional: one worker per core

    gal_doc   *d  = gal_parse(cx, &a, gal_readfile(&a, "page.html"));
    d->url        = GAL_S("page.html");   // base for linked sheets
    gal_media  m  = gal_screen(800, 600);
    gal_style(d, &m);                     // cascade and computed values
    gal_layout(d, &m);                    // the box tree

    for (int32_t i = 0; i < d->nboxes; i++) {
        gal_box const *b = &d->boxes[i];  // border box: b->x, b->y, b->w, b->h
    }
    gal_freechain(&a);

Everything a document holds is in flat arrays: `d->nodes` (the tree),
`d->styles` (a `gal_cstyle` per element), `d->boxes`, `d->lines`,
`d->frags` (pieces of inline boxes per line) and `d->runs` (text per
line, with the source offsets and the text as rendered). Queries:
`gal_style_of`, `gal_pseudo_style`, `gal_custom_get`, `gal_box_of`,
`gal_hit`. Dumps: `gal_dump_tree` (html5lib's format), `gal_dump_style`
(computed values as CSS), `gal_dump_layout`.

The comment at the top of `galley.h` describes the design; each section
of the header documents its part of the API. GUIDE.md explains the host
callbacks, threads, extensions, limits and the security stance;
CHANGELOG.md lists changes.

## Compatibility

Galley follows semantic versioning (`GALLEY_VERSION_MAJOR`, `_MINOR`,
`_PATCH`). From 1.0.0 on, within a major version:

- every public function, type, enum value and macro keeps its name,
  meaning and signature; new ones may be added;
- public structs (`gal_box`, `gal_cstyle`, `gal_host` and the rest) may
  gain fields at their end; existing fields keep their names, types and
  meaning, so code that reads fields and zero-initializes the structs it
  fills keeps working (recompile against a new header);
- results may change where they get closer to the specifications and to
  browsers (layout positions, which properties are supported);
- limits (the `GAL_MAX_` macros) may be raised, never lowered;
- names ending in `_` and everything in the implementation section are
  internal and may change at any time.

## The core and the host

The core performs no I/O, has no global state, and allocates only from
arenas the caller provides. Out of memory unwinds to the entry point,
which reports failure (`gal_failed`). It includes only `<stddef.h>` and
`<stdint.h>`; the compiler may emit `memcpy`, `memset` and `memmove`
calls. Unwinding uses `__builtin_setjmp` under GCC and Clang, or the
host's `execute` and `raise`, or `<setjmp.h>` with `GALLEY_SETJMP`. Math
(cube roots and powers for color spaces, trigonometry in `calc()`) is the
library's own, the same on every platform.

`gal_host` supplies, each optional:

| callback | what | default |
|---|---|---|
| `measure` | advance widths of text runs, in batches | every code point 1em (the Ahem font) |
| `metrics` | ascent, descent, x-height, ... of a font at a size | Ahem's |
| `font` | font matching: family list, weight, style, stretch to a handle | 0 |
| `breaks` | line break opportunities (UAX #14, hyphenation) | spaces, hyphens, ideographs |
| `image` | intrinsic sizes of images and other replaced elements | none |
| `fetch` | linked and imported style sheets | none (`gal_hostfetch` reads files) |
| `diag` | diagnostics: parse errors, invalid declarations, limits | dropped |
| `execute`, `raise` | unwinding | builtins |

## Threads

Separate documents can be processed on separate threads with no locking.
Within a document, `gal_threads` (or `gal_hostthreads`) gives galley
workers: style sheets compile one per job, elements are styled level by
level down the tree (each level split into chunks of elements, results
placed by element index), and text is measured in batches across
workers. Results are byte-identical whatever the number of threads;
`tests/threads.c` checks that, also under ThreadSanitizer.

## Extensions

Registered on a context before any document uses it; every registry is
a table in the context:

- `gal_ext_pseudoclass`: `:--name` and `:--name(arg)` selectors.
- `gal_ext_uastyle`: user-agent rules (defaults for new elements).
- `gal_ext_unit`: units as px + em + vw + vh multiples.
- `gal_ext_property`: typed custom properties (also `@property` in
  sheets): values parsed by syntax and computed, with inheritance and
  initial values.
- `gal_ext_function`: `--name(args)` functions substituted like `var()`.
- `gal_ext_atrule`: custom at-rules, given their tokens.
- `gal_ext_display`: `display: --name` with a layout callback, which
  lays out children through `gal_lctx_layout` and `gal_lctx_place`.
- `gal_ext_computed`: a hook to observe or change computed values.

## Limits

Every bound on work over untrusted input is a documented macro in the
header (nesting depth, node and attribute counts, CSS nesting, imports,
selector length and nesting, `var()` growth, `calc()` size, grid tracks).
Nothing recurses in proportion to the input beyond the nesting limit;
layout needs about 1 MB of stack at the default depth.

## Repository

- `galley.h`: the library, generated from `src/` by `tools/build.sh`.
- `src/`: its parts, in build order.
- `tests/`: `html5lib.c`, `css.c`, `style.c`, `ext.c`, `threads.c`,
  `layout.c` (the Chromium comparison), `gal.c` (a command-line viewer).
  `tests/run.sh` builds them with gcc and with clang ASan+UBSan and runs
  them.
- `tests/layout/`: pages for the Chromium comparison and their recorded
  results.
- `fuzz/`: libFuzzer targets (`fuzz_html`, `fuzz_css`, `fuzz_page`) and
  `fuzz/run.sh`.
- `bench/`: page generators and `bench_vs.c` (against lexbor).
- `vendor/`: html5lib-tests, css-parsing-tests, the WHATWG entity list
  and the Ahem font, with their licenses.

## Layout differential testing

`tests/layout` holds focused pages (generated by `tools/gen_corpus.py`)
and WPT check-layout tests (`tools/import_wpt.py`), all using the Ahem
font, and Chromium's results for them in `tests/layout/expected`
(checked in, so comparing needs no browser).

Compare galley with Chromium:

    cc -O2 -o .work/layout tests/layout.c -lm -lpthread
    .work/layout tests/layout > .work/layout.out    # galley's E/T lines
    tools/layout_compare.py .work/layout.out [--tol 0.5] [--fails]

The output format and the comparison rules are in the header of
`tools/layout_compare.py`. Results are per area: pages, elements, text
fragments, and WPT's data-expected values.

Regenerate the expectations (headless Chromium, about 15 s):

    tools/gen_corpus.py                       # rewrite the focused pages
    tools/chrome_rects.py -j 12 tests/layout  # record Chromium's boxes

Refresh the WPT pages:

    tools/import_wpt.py fetch .work/wpt/raw
    tools/import_wpt.py convert .work/wpt/raw
    tools/chrome_rects.py -j 12 tests/layout/wpt
    tools/import_wpt.py prune

Check the comparer itself: `tools/layout_compare.py --fake |
tools/layout_compare.py` should report 100% everywhere.

## Status

See STATUS.md for results: conformance suites, agreement with Chromium
per area, benchmarks, and what is left.

## License

Galley is released into the public domain under the Unlicense (see
LICENSE and https://unlicense.org). Third-party material in the
repository (the WHATWG entity table built into galley.h, test suites, the
Ahem font, WPT pages) keeps its own permissive license; THIRD-PARTY.md
lists each with its attribution requirements.
