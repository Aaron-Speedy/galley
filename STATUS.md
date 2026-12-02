# Galley status

## Milestones

### M1: HTML (done)

- WHATWG tokenizer and tree construction in `src/html.c`: every state and
  insertion mode, adoption agency, foster parenting, templates, foreign
  content, fragments, quirks, the scripting flag for `<noscript>`.
- html5lib-tests: tokenizer 7042/7042 (8 skipped: lone surrogates, which
  UTF-8 cannot carry, and infoset coercion); tree construction 3381/3389
  runs, scripting off and on. The 8 are `<?...>` cases where the June 2026
  tree tests still expect comments but the current spec (and the November
  2026 tokenizer tests, which pass) make processing instructions.
- Fuzzed with libFuzzer + ASan/UBSan and allocation-failure injection
  (about 750k runs locally, no findings).
- 77-94 MB/s building the full tree (16 MB HTML spec, 742k nodes).

### M2: CSS syntax and values (done)

- CSS Syntax 3 tokenizer and parser: flat token array with bracket
  matching, no recursion; stylesheet, rule list, declaration list, block
  contents (nesting-aware), single rule and declaration entry points.
- css-parsing-tests (SimonSapin): 8338/8338, including An+B and every
  Color 4/5 file (hex, named, rgb, hsl, hwb, lab, lch, oklab, oklch,
  color(), device-cmyk, light-dark()).
- Values 4 math: calc, min, max, clamp, round, mod, rem, trig, pow, sqrt,
  hypot, log, exp, abs, sign, with type checking; deterministic math
  routines (no libm).

### M3/M4: selectors, cascade, computed values (first version, testing)

- Selectors 4: compound/complex, :is/:where/:not/:has, nth-* with `of S`,
  attribute operators and flags, structural and form pseudo-classes,
  ::before/::after/::marker/::placeholder. Right-to-left matching with
  early-out results (linear in the tree), ancestor Bloom filter, rule
  buckets by id/class/tag.
- Cascade: origins, importance, layers (statement and block, nested,
  anonymous), style attributes, revert. @media (levels 3/4, ranges),
  @supports (declarations, selector()), @import (with layer, supports and
  media), <link> and <style> through the host.
- About 110 longhands and 40 shorthands; var() with fallbacks, cycles
  and a length limit; computed values; UA style sheet; blockification.
- Parallel: sheets compile one job each; elements style level by level.

## Next

- Layout (block, inline, floats, positioning, flex, grid) with the
  Chromium differential harness (tests/layout, 398 pages).
- Style tests, presentational hints, CSS nesting, @property.

## Notes for anvil (avcc)

- avcc rejects `__builtin_setjmp` / `__builtin_longjmp` ("builtin is not
  supported") while defining `__GNUC__`. Minimal case:
  `void *b[5]; int f(void) { return __builtin_setjmp(b); }`.
  Galley's fast build loop uses `avcc -DGALLEY_SETJMP`, which switches the
  core's unwinding to `<setjmp.h>`. With that, css-parsing-tests and
  html5lib-tests give the same results as gcc, building in 0.5 s.
- avcc defines no macro of its own (`__AVCC__` or similar) to detect it.
