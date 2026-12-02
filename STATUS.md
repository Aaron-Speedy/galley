# Galley status

galley.h: about 22,000 lines of C99, generated from `src/` by
`tools/build.sh`. `tests/run.sh` builds every test program with gcc and
with clang ASan+UBSan and runs them.

## Results

### Conformance suites

| suite | result |
|---|---|
| html5lib tokenizer | 7042/7042 (8 skipped: lone surrogates, infoset coercion) |
| html5lib tree construction | 3381/3389 runs, scripting off and on (the 8: `<?...>`, see below) |
| css-parsing-tests | 8338/8338 (syntax, An+B, every Color 4/5 file) |
| style tests (tests/style.c) | 104/104: selectors, cascade, layers, conditions, values, var(), shorthands, UA sheet |
| extensions (tests/ext.c) | every registry exercised: ok |
| threads (tests/threads.c) | 398/398 corpus pages byte-identical with 1 and 8 threads; clean under TSan |

The 8 tree-construction runs: the June 2026 tree tests still expect
comments for `<?...>`; the current spec (and the November 2026 tokenizer
tests, which pass) make processing instructions.

### Layout against Chromium

Headless Chromium boxes (getBoundingClientRect) and text fragments
(Range.getClientRects) for 398 pages using the Ahem font, compared within
0.5px (`tools/layout_compare.py`). Galley's default text measurer has
Ahem's metrics.

| area | pages | elements | text |
|---|---|---|---|
| block | 53/53 | 209/209 | 54/54 |
| inline | 50/50 | 194/194 | 129/129 |
| float | 37/37 | 168/168 | 51/51 |
| position | 36/37 | 155/156 | 34/34 |
| flex | 51/52 | 280/282 | 88/89 |
| grid | 41/42 | 244/245 | 122/122 |
| table | 11/11 | 86/86 | 27/27 |
| generated content | 13/14 | 62/62 | 23/25 |
| UA defaults | 12/14 | 62/72 | 32/40 |
| WPT css2 | 5/6 | 53/56 | 27/30 |
| WPT flexbox | 5/13 | 482/695 | 0/1 |
| WPT grid | 22/62 | 1433/2378 | 332/432 |
| WPT sizing | 1/7 | 102/454 | 112/528 |

WPT data-expected values (an independent source of truth): css2 20/20,
flexbox 1527/1762, grid 2094/2552, sizing 109/339.

Known differences in the focused corpus: `ua/pre` and `ua/inline-elements`
use Chromium's real monospace font (Ahem metrics cannot match it);
`generated/list-inside` uses a bullet glyph Ahem lacks (Chromium falls
back to another font); `position/abs-transform-cb` needs transforms
(galley does not model transforms); `grid/abspos-in-grid` needs grid
areas as containing blocks; `flex/column-shrink` is a column flex
container's min-height edge case.

### Speed

One thread unless noted, x86-64 laptop (8 cores), best of several runs.

| task | galley | lexbor |
|---|---|---|
| parse HTML, 16 MB HTML spec | 205 ms (79 MB/s) | 141 ms (114 MB/s) |
| parse HTML, 2.6 MB generated page | 41 ms (63 MB/s) | 22 ms (120 MB/s) |
| parse a 0.7 MB style sheet | 34 ms (22 MB/s) | 23 ms (32 MB/s) |
| style a 0.3 MB page, 600 rules | 50 ms | 1135 ms |
| style a 2.6 MB page (75k elements), 5000 rules | 589 ms | over 100 s |

Galley's style step does more than lexbor's (which finds each element's
winning declarations): inheritance, computed values of every property,
the UA sheet. Layout of the 2.6 MB page (75k elements, 100k boxes): 313 ms.

Threads (8 workers): styling the 2.6 MB page goes from 138 ms to 58 ms
(2.4x). Layout is not parallel yet beyond text measurement.

### Fuzzing

libFuzzer + ASan + UBSan, with allocation-failure injection (an arena
whose grow fails at an allocation chosen from the input): `fuzz_html`
(document, fragment, tokenizer), `fuzz_css` (tokenizer, every parse
entry point, colors, the input as a sheet on a fixed document) and
`fuzz_page` (parse, style with @import served from the input, layout, hit
testing, dumps). About 750k HTML runs before the merge; the CSS and page
targets are running on core-customs (4 h, 3 workers each). No findings
so far.

## Milestones

1. HTML (done).
2. CSS syntax and values (done).
3. Selectors 4 (done): :is, :where, :not, :has, nth-* with `of S`.
4. Cascade, inheritance, computed values (done): origins, importance,
   layers, revert, style attributes, @media, @supports, @import,
   <link>; about 110 longhands and 40 shorthands; var(), calc() and
   Values 4 math, Color 4/5, UA sheet.
5. Layout (done, first version): block, inline (white-space, text-align,
   vertical-align), floats and clear, margin collapsing, relative,
   absolute and fixed positioning, flexbox, grid, tables (auto and fixed,
   collapsing borders), replaced elements, list markers, ::before/::after,
   counters, overflow (data).
6. Extensions (done): pseudo-classes, UA styles, units, typed custom
   properties and @property, custom functions, custom at-rules, custom
   display types with a layout callback, computed-value hooks.

## Decisions and limits (conservative choices)

- Sticky positioning is laid out as at scroll 0, as relative with no
  offset (documented).
- Transforms, multi-column layout, writing modes other than
  horizontal-tb, and bidi reordering are not implemented. Logical
  properties map to physical ones for horizontal-tb ltr.
- @container, @scope and @starting-style rules never apply.
- CSS Nesting: nested rules inside style rules are parsed but ignored.
- text-transform maps ASCII and Latin-1 only.
- Presentational hints (HTML attributes such as width= on images,
  align=, bgcolor=) are only partly applied (image sizes).

## Next

- Parallel layout of independent formatting contexts.
- HTML tokenizer speed (lexbor is 1.4-1.9x faster).
- CSS Nesting, presentational hints.
- litehtml comparison.
- The WPT grid and sizing pages.

## Notes for anvil (avcc)

- avcc rejects `__builtin_setjmp` / `__builtin_longjmp` while defining
  `__GNUC__` (reported to the coordinator with a minimal case). Galley's
  fast build loop uses `avcc -DGALLEY_SETJMP`, which switches unwinding to
  `<setjmp.h>`. With that, avcc and gcc builds give byte-identical layout
  output on the whole corpus and identical suite results.
- avcc defines no macro of its own (`__AVCC__` or similar).
