# galley

A single-header C99 library that handles HTML and CSS: it parses HTML (the
WHATWG algorithm, with all of its error recovery), parses CSS, matches
selectors, runs the cascade, computes values, and lays out the document
into a box tree. It draws nothing: text measurement, fonts, images and
linked resources come from the host through callbacks, with deterministic
defaults.

A galley is the tray where type is set into columns and proofed before
printing: it composes and measures, and never prints.

    #define GALLEY_IMPLEMENTATION
    #define GALLEY_HOSTED          // optional: malloc, files, pthreads
    #include "galley.h"

The core performs no I/O and allocates only from arenas the caller gives
it. See the comment at the top of `galley.h` for the design, the host
interface, the limits on untrusted input, and the threading model.

## Layout of the repository

- `galley.h`: the library, generated from `src/` by `tools/build.sh`.
- `src/`: the parts, in build order (see `tools/build.sh`).
- `tests/`: test programs; `tests/run.sh` builds and runs them all, plain
  and under ASan and UBSan.
- `vendor/`: test suites (html5lib-tests, css-parsing-tests), the Ahem
  font and the WHATWG entity list, with their licenses.
- `fuzz/`, `bench/`: fuzz targets and benchmarks.

## Status

See STATUS.md.
