# Galley status

## The 1.0 checklist

Galley is tagged `v1.0.0` only when every item is done. The bar is
real-world pages rendering correctly, not only the test suites. By that
bar Galley is not close to done: the user's own browsing found pages
that render badly (acts1422.com shows two pages in one), and a corpus
of 100+ real sites diffed against Chromium is being built now. The
suites below pass. They are necessary, but not sufficient.

### Real-world pages (the 1.0 bar)
- [ ] A corpus of 100+ real sites (`browser/`), each compared with
      headless Chromium (scripts off and on), with the result recorded.
- [ ] Every Galley difference found there fixed or listed with a
      reason (scripts, out-of-scope features).
- [x] acts1422.com renders as Chromium renders it with scripts off
      (browser score 98.5). The "two pages in one" is the page's own
      script, which shows one article at a time; scripts-off Chromium
      shows both too.

Progress: the browser's corpus runner (`browser/tools/corpus.py`, 138
sites in `browser/tests/corpus/sites.txt`) scores Galley against
scripts-off Chromium and separates script-made differences. The bug
classes it has found so far, all fixed in Galley with tests:
- web fonts (`@font-face`, reported to the host to load);
- `:host` in selector lists voided Tailwind v4's theme (every Tailwind
  v4 site came out unstyled);
- transforms were missing (off-canvas drawers, centring, decorations);
- CSS animations: content faded in with CSS stayed invisible;
- `clip-path` was missing (texas.gov's lavender page);
- images: srcset/sizes/picture selection, compressible replaced
  elements in flex and grid items (WordPress heroes), block images with
  `max-width: 100%`, `<img width height>` aspect ratios;
- tables: percentage column widths, cell heights as minimums;
- legacy attributes: `<body link>`, `background`;
- relative `url()`s now resolve against their style sheet;
- closed `<details>` showed their content;
- a block inside an inline box (`<picture><img style=display:block>`,
  every story image on npr.org) was laid out at 0x0;
- missing features real pages use: `filter`, `backdrop-filter`,
  `mix-blend-mode`, `isolation` (cdc.gov's hero), container queries and
  `cq*` units (wired.com's headlines), `contain`.
- SVG painting properties and presentation attributes (inline SVG icons
  took no CSS fill: Spiegel's navigation); `clip-path: path()/shape()`
  (css-tricks' hero blob); clips and transforms on `::before/::after`;
  relative colors (`rgb(from ...)`).
- Open, routed to area agents: column flex items do not grow into a
  container sized by `min-height` (the Tailwind hero `flex flex-col
  min-h-screen` > `flex-1`, arcticcircle.com); `-webkit-line-clamp` and
  `line-clamp` are ignored (harvard.edu); multi-column layout is missing
  (europa.eu's language list); quirks-mode `<br>`-only lines lost their
  height in a recent change (spacejam 1996), fix pending.
Scoreboard (galley column of the corpus: percent of 16 px cells matching
scripts-off Chromium): 138 sites, the worst still below 20 (arcticcircle,
wiki.archlinux.org, rei, lingscars, allbirds, mayoclinic, patagonia,
nih.gov, allrecipes, wix, washingtonpost). Seven area agents are fixing
real-site bugs in parallel on branches (tables, flex and grid, floats
and positioning, inline text and fonts, the UA sheet and quirks, images,
HTML parsing), merged through dev.
The corpus run is not finished, and more classes are expected; this
item stays open until the corpus is green or every difference is
explained.

### Scope
- [x] HTML: the WHATWG tokenizer and tree construction, complete.
- [x] CSS: syntax, Selectors 4, the cascade (layers, nesting, @media,
      @supports, @import, @property), values and units, colors.
- [x] Layout: block, inline, floats, positioning, flexbox, grid, tables,
      replaced elements, lists and generated content.
- [x] Painting values as data for renderers (backgrounds, gradients,
      shadows, outlines, decorations, radii, cursor).
- [x] Transforms (2D, 3D flattened): computed values, containing blocks
      for absolute and fixed boxes, `gal_box_transform`, hit testing.
- [x] `clip-path` (basic shapes, `gal_box_clip`), CSS animations' settled
      end state, `@font-face`, image source selection
      (`gal_image_source`).
- [x] Out of scope for 1.0, stated in README and GUIDE:
      vertical writing modes, bidi reordering, @scope, sticky
      positioning (offsets as at scroll 0). Multi-column layout is in
      (fragmenting blocks between lines and boxes).
- [x] No stubs, TODOs or demo-only paths in shipped code.

### API
- [x] Version macros (`GALLEY_VERSION_MAJOR` and the rest).
- [x] A written compatibility promise (README, "Compatibility").
- [x] API reviewed for naming and consistency (gal_parse_color's dark
      parameter, the gal_lctx_ functions, internal flags removed).
- [ ] Freeze: set the version to 1.0.0 when the rest is done.

### Documentation
- [x] Header reference: every public function and type commented.
- [x] README with a quick start; GUIDE.md (host callbacks, threads,
      extensions, limits, security stance); CHANGELOG.md.

### Release engineering
- [x] One runner (`tests/run.sh`): gcc, clang and avcc at -O0 and -O2
      with -Wall -Wextra -pedantic -Werror as C99; clang ASan+UBSan;
      TSan; the header from C++; the layout floor; fuzz replay; the
      browser's tests.
- [ ] The full matrix green in one run.
- [ ] Fuzz corpora checked in (`fuzz/corpus/`), after the long runs on
      core-customs; every finding fixed. The html (146 inputs) and
      css (150) corpora are in and replay clean on current code; the
      page corpus still to come. The latest crash (a huge length,
      found on b288bdc) does not reproduce on current code. The running
      6-hour campaign started before transforms, clip-path and
      animations: those need a fresh campaign.
- [x] Performance recorded: `bench/perf.sh` appends to
      `bench/history.tsv`.

### Quality
- [x] Focused Chromium corpus: block, inline, float, table, flex, grid
      100%; position 97%; misses explained below.
- [x] WPT pages: the general gaps fixed (flexbox elements 69% to 96%,
      grid 60% to 62%, sizing 44% to 47%); the rest listed below.

### The browser (browser/, same repository and version)
- [x] Builds and runs its headless tests from `tests/run.sh`.
- [x] Merged into master at its milestones.
- [ ] Real-page mismatches it finds are fixed in Galley. So far every
      report is fixed (one intended: the marker glyph comes from the
      host's fallback), and every fix has a page, style or ext test; the
      corpus is still producing reports.
- [ ] Its own 1.0 checklist: `browser/STATUS.md` (and
      `browser/CHANGELOG.md`).

### License
- [x] The Unlicense (LICENSE), notice in galley.h, THIRD-PARTY.md for
      vendored material.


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
Ahem's metrics. `tests/layout/floor.txt` records the agreement the runner
must keep.

| area | pages | elements | text |
|---|---|---|---|
| block | 53/53 | 209/209 | 54/54 |
| inline | 50/50 | 194/194 | 129/129 |
| float | 37/37 | 168/168 | 51/51 |
| position | 36/37 | 155/156 | 34/34 |
| flex | 52/52 | 282/282 | 89/89 |
| grid | 42/42 | 245/245 | 122/122 |
| table | 11/11 | 86/86 | 27/27 |
| generated content | 13/14 | 62/62 | 23/25 |
| UA defaults | 12/14 | 62/72 | 32/40 |
| WPT css2 | 5/6 | 53/56 | 27/30 |
| WPT flexbox | 7/13 | 617/695 | 0/1 |
| WPT grid | 23/62 | 1450/2378 | 332/432 |
| WPT sizing | 1/7 | 214/454 | 266/495 |

WPT data-expected values (an independent source of truth): css2 20/20,
flexbox 1712/1762, grid 2151/2552, sizing 248/339.

Known differences, all outside what Ahem-based comparison can settle or
outside the 1.0 scope:
- `ua/pre`, `ua/inline-elements`: Chromium uses its real monospace font
  for `<pre>` and `<code>` (Ahem metrics cannot match it).
- `generated/list-inside`: the disc bullet is a glyph Ahem lacks; Chromium
  falls back to another font.
- WPT grid: 11 pages use baseline alignment or position: sticky inside
  grids; others use writing modes (vertical-lr/rl, out of scope) or
  Chromium's default serif font on the line around inline grids (1px
  baseline differences); the rest are track sizing corner cases
  (percentage tracks in indefinite containers, second-pass content
  alignment, intrinsic contributions with min/max keywords).
- WPT flexbox: intrinsic sizes of flex containers whose items have
  min/max widths, align-content with column wrap reversal, auto margins
  in column-reverse wrap.
- WPT sizing: sizing keywords inside intrinsic contributions (inline
  blocks and floats wrapping their contents differently).
- `wpt/css2/positioning-inline-static-position-001`: the failing cases
  are the ones the test itself marks as not interoperable.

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
- Writing modes other than horizontal-tb, and bidi reordering, are not
  implemented.
- Multi-column layout cuts content between lines and boxes only; a
  block that spans columns is one box (its first fragment), with no
  per-fragment rectangles. No nested fragmentation (a multicol inside a
  column moves whole), no `break-*` properties. Logical
  properties map to physical ones for horizontal-tb ltr.
- @container, @scope and @starting-style rules never apply.
- text-transform maps ASCII and Latin-1 only.
- Presentational hints cover the common attributes (sizes, table
  spacing and padding, align, bgcolor, font, hr, list types).

## Next

- Parallel layout of independent formatting contexts.
- HTML tokenizer speed (lexbor is 1.4-1.9x faster).
- CSS Nesting, presentational hints.
- litehtml comparison.
- The WPT grid and sizing pages.

## Notes for anvil (avcc)

- avcc 1.0 rejected `__builtin_setjmp` / `__builtin_longjmp` while
  defining `__GNUC__`. It was reported with a minimal case, and Galley's
  avcc builds used `-DGALLEY_SETJMP` (`<setjmp.h>`) meanwhile. avcc 1.1
  fixes it. The runner builds with avcc and no workaround, and
  `tests/ext.c` checks out-of-memory unwinding with every compiler. avcc
  and gcc give byte-identical layout output on the whole corpus.
