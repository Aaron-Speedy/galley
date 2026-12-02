# Changelog

All notable changes to Galley. Versions follow semantic versioning: see
"Compatibility" in README.md.

## Unreleased (towards 1.0.0)

The first release. Everything below is new.

### HTML
- The WHATWG tokenizer and tree construction: every state and insertion
  mode, error recovery (implicit tags, the adoption agency, foster
  parenting, active formatting elements), templates, foreign content
  (SVG, MathML), fragments, quirks modes, the scripting flag.
- `gal_parse`, `gal_parse_ex`, `gal_dump_tree`, `gal_attr_get`,
  `gal_doctype_public`/`_system`, `gal_html_tokens`.
- Declarative shadow DOM: `<template shadowrootmode>` attaches its
  contents as the host's shadow root (`GAL_N_SHADOWROOT`,
  `GAL_N_SHADOWHOST`).

### CSS
- Syntax Level 3: tokenizer and parser entry points (`gal_css_tokenize`,
  `gal_css_parse`, `gal_css_anb`).
- Selectors Level 4 with `:is`, `:where`, `:not`, `:has`, `nth-*` with
  `of S`, attribute operators and flags, form and structural states.
- The cascade: origins, `!important`, cascade layers, `revert`, style
  attributes, presentational hints, CSS Nesting, `@media` (levels 3 and
  4, ranges), `@supports`, `@import`, `<link>`, `@property`,
  `@font-face` (reported to the host to load). `url()` values come back
  resolved against their sheet's URL.
- Container queries: `container-type`, `container-name`, `container`,
  `@container` (size features, named containers) and the `cq*` units.
  `gal_layout` lays out, takes the containers' sizes, and styles and lays
  out again while they change (at most three rounds); query containers
  get layout containment and no content-based inline size.
- `contain` (size, inline-size, layout, style, paint, strict, content):
  layout and paint containment make a formatting context and a
  containing block for absolute and fixed boxes; size containment sizes
  as if empty. Filters also contain absolute and fixed boxes.
- `color-mix()` (every rectangular and polar space, hue methods,
  premultiplied alpha; currentcolor resolved per element), as Tailwind v4
  uses for opacity modifiers.
- Body's overflow goes to the viewport when the root's is visible: body
  is then used as visible (no clip, no formatting context), as in
  Chromium (wix.com came out one viewport tall).
- `clip: rect()` on absolutely positioned boxes (through `gal_box_clip`),
  `-webkit-gradient(linear, ...)`, legacy `-webkit-linear-gradient()`
  directions and angles, and `-webkit-calc()`.
- `object-position` (computed, for hosts that paint `object-fit`).
- Relative color syntax (CSS Color 5): `rgb(from <color> r g b / alpha)`
  and the same for hsl, hwb, lab, lch, oklab, oklch and color(), with
  channel keywords in calc(); currentcolor origins resolve per element.
- `clip-path: path()` and `shape()` (CSS Shapes 2), flattened to
  polygons (curves in 16 segments, arcs in 24).
- SVG painting properties: `fill`, `stroke` (colors, `url()` with
  fallback), their opacities, `stroke-width`, `-dasharray`, `-dashoffset`,
  `-linecap`, `-linejoin`, `-miterlimit`, `fill-rule`, `clip-rule`; SVG
  presentation attributes count as author declarations before the sheets.
- Filter Effects and Compositing: `filter`, `backdrop-filter` (function
  lists; `url()` left to the host), `mix-blend-mode`, `isolation`.
- Transforms: `transform` (every 2D and 3D function), `transform-origin`,
  `transform-box`, `translate`, `rotate`, `scale`. A transformed box
  contains absolute and fixed descendants; `gal_box_transform` gives its
  matrix (3D flattened) and `gal_hit` hits through transforms.
- Animations: `@keyframes`, the `animation-*` longhands and `animation`.
  Galley draws no frames; the computed style holds the settled end state
  of finite animations that fill forwards (on scripts-off pages, content
  faded in with CSS is visible).
- `clip-path`: basic shapes (`inset()` with `round`, `circle()`,
  `ellipse()`, `polygon()`), geometry boxes and `url()`; `gal_box_clip`
  resolves the shape in page px.
- Image source selection: `gal_image_source` (picture sources by media
  and type, srcset with x and w descriptors and sizes, video posters);
  layout divides natural sizes by the chosen density.
- Real-site fixes: `:host` selectors are valid (never matching),
  percentage table columns, cell heights as minimums, compressible
  replaced elements, `<img width height>` aspect ratios, `<body link>`
  and `background` attributes.
- Selectors Chromium accepts are valid and never match instead of
  voiding their whole list: `:-webkit-autofill`, `:-webkit-full-screen`,
  scrollbar states after `::-webkit-scrollbar-*` (`:vertical`,
  `:decrement`...), `::target-text` and other newer pseudo-elements,
  `:state()`; `:-webkit-any-link` is `:any-link`.
- Resolved URLs are cleaned as the URL parser does: surrounding white
  space trimmed, tabs and newlines dropped, spaces, quotes and
  non-ASCII bytes percent-encoded (an image named "Content Area.jpg").
- Style sheets apply as in Chromium: none inside `<template>` contents
  (declarative shadow roots' styles leaked into the page on stanford.edu),
  none with a non-CSS `type`, no `rel="alternate stylesheet"`, and only
  the preferred (first) title among titled sheets.
- A `<template>`'s contents are a fragment of their own for selectors:
  `:has()` no longer finds elements inside templates, and template
  contents match no ancestor combinators.
- Replaced natural sizes as Chromium: `<svg>` width and height are CSS
  presentation attributes and its viewBox gives the ratio (an svg with
  only a viewBox fills its line); `<canvas>` attributes are its natural
  size; iframe, embed, object and video without a poster have no ratio.
- A video's poster gives its natural size; a loaded image's natural size
  wins over its width and height attributes when CSS sets the size auto;
  a percentage-width image adds its natural width to a shrink-to-fit size.
- Unavailable content as Chromium shows it: with scripting off a
  `<canvas>` shows its fallback children; an `<object>` whose data does
  not load (or has none) shows its children; an `<img>` that fails (or has
  alt and no src) shows its alt text after a 16px icon space, as an
  inline-block that ignores width and height (a sized one with empty or
  no alt stays a replaced box). The image host returning 0 means failed.
- `aspect-ratio` heights are definite for percentage heights inside, and
  grow to the content when min-height is auto; percentages skip anonymous
  blocks, and a block inside an inline box resolves them against its
  block container.
- Values and Units 4 (`calc()` and every math function, with type
  checking), Color 4 and 5, custom properties and `var()`.
- About 140 longhands and 45 shorthands; computed values with the HTML
  user-agent style sheet. Painting values are computed as data
  (backgrounds and gradients, masks, shadows, outlines, decorations,
  radii, cursor).
- Shadow tree scoping: sheets in a shadow root apply only within it;
  `:host`, `:host()`, `:host-context()` and `::slotted()`; inheritance
  follows the flat tree.

### Layout
- Block formatting with margin collapsing; inline formatting (line
  breaking through the host, white space, alignment, vertical-align);
  floats and clear; block-level boxes inside inline boxes (the inline
  boxes span them); relative, absolute and fixed positioning; flexbox;
  grid; tables (automatic and fixed layout, collapsing borders);
  replaced elements; list markers, counters and generated content.
- Multi-column layout (css-multicol-1): `column-count`, `column-width`,
  `columns`, `column-gap` (normal is 1em), `column-fill`, `column-span:
  all`, `column-rule` and its longhands (and `-webkit-` names). Content
  is balanced across columns (or fills them to a definite height), cut
  between lines and blocks with orphans and widows of 2; a block that
  spans columns keeps its first fragment as its box. Column rules are in
  `doc->colrules` (`gal_colrule`).
- Form controls sized as Chromium sizes them (text fields from the
  font's average character width, buttons and selects from their text),
  with their text baselines.
- Min-content widths keep a `white-space: nowrap` inline's words
  together inside a wrapping block (flex nav items no longer shrink
  under their text, whitehouse.gov).
- Legacy table pages: `<center>` and `align=center|right` on divs and
  table parts move nested tables and blocks (`-webkit-center`), cells
  without attributes take their table's `cellpadding`, and in quirks
  mode the body and cells drop default margins at their edges (lists
  and paragraphs in cells) and forms get a bottom margin.
- Table sizing as Chromium's: automatic column widths by its guesses
  (minimums, percentages, specified widths, maximums; a specified width
  gives way to a narrower table), spanning cells' widths to auto columns
  first, rowspan and table height going to rows in proportion to their
  heights (percentage rows first, constrained rows last), and a table
  never shorter than its rows.
- Collapsed table borders resolve as CSS 2.1 says (hidden, width, style
  rank, then cell over row over row group over table, with rows and row
  groups taking part), and each cell side carries the winning border's
  style and color, so a painter draws the winner.
- Min-content widths keep an inline box's start padding and border with
  the word after a break opportunity (`a <kbd>Ctrl</kbd>` was too
  narrow, so table columns holding it came out narrow).
- A flex container's intrinsic width counts its gaps (a shrink-to-fit
  wrapping flex row no longer wraps its own items, webflow.com).
- A column flex container whose height is auto but clamped by
  min-height or max-height flexes its items into that height (the
  Tailwind `flex flex-col min-h-screen` > `flex-1` hero).
- A box measured and then laid out again from the layout cache keeps
  its children placed for its real size (centred flex buttons drifted).
- A grid item with an aspect-ratio and a percentage height takes its
  width through the ratio, and an image in an inline inside it sizes
  again when the item is stretched to its row.
- Grid track sizing: rows size again into a height clamped by
  min-height or max-height (percentages resolved), min-width wins over
  max-width for auto-repeat counts, an automatic minimum is clamped by
  fixed maximums, images with a percentage width are compressible, fr
  tracks keep their base under a min-content constraint, collapsed
  auto-fit tracks drop their gutters, rtl grids mirror their columns,
  and align-self: baseline lines up items in a row.
- `min-width: min-content` (and the other content keywords in
  min-width and max-width) count in a box's intrinsic sizes: an auto
  grid column holding a `width:160px; min-width:min-content` box
  (timeanddate.com's ad column) is as wide as its content.
- Output as flat arrays of boxes, line boxes, inline fragments and text
  runs; `gal_box_of`, `gal_hit`, `gal_dump_layout`.
- An over-constrained block's ignored margin follows its containing
  block's direction, not its own (an rtl child of an ltr parent).
- A block formatting context root beside floats may overlap them with
  its margins, as in Chromium (`overflow:hidden; margin-left` next to a
  float no longer adds the margin to the float's width).
- Floats between blocks are placed where the margins before them end
  (the next block's top margin counts only while it joins its parent's);
  a box with clear that gets clearance keeps its margin out of its
  parents'; an empty cleared box's margins collapse with what follows
  from above its top margin. All as in Chromium.
- The static position of an absolutely positioned child of a flex or
  grid container is aligned as the sole item (justify-content,
  align-items, justify-self, align-self; reversed directions).
- Sticky positioning is laid out as at scroll 0: a box nearer its
  scrollport's edge than its inset moves away from it, within its
  containing block.
- Quirks mode as Chromium does it: the line height quirk (also in
  limited-quirks mode), quirky UA margins at the start of the body and
  table cells, `<html>` and `<body>` filling the viewport, percentage
  heights through auto-height blocks, `form` bottom margins, floating
  image margins and `box-sizing` of text fields; hashless hex colors
  (`color: ff0000`) and unitless lengths in the properties the quirks
  spec lists.
- Popovers are hidden (with scripts off none is open) with Chromium's
  popover defaults; `<marquee>` defaults and its size attributes.
- Form controls: buttons, selects and checkable, range, color and file
  inputs are sized by their border box as in Chromium, with no natural
  ratio (a set width leaves the height alone); list-box selects, range,
  color and file inputs get Chromium's sizes; radio margins. A
  fieldset's first legend sits in its top border, shrink-to-fit.
- `<center>` and `align` attributes centre (or right-align) block-level
  children; `<nobr>`; hidden `<audio>` without controls; trailing
  spaces no longer widen cells; `cellpadding` reaches plain cells.
- Absolutely positioned boxes: a block-level static position goes beside
  floats (and at the right in rtl); an inline containing block (a
  relative `<span>`) is found again for every absolute child.
- A last child's bottom margin collapses through a parent with
  min-height, unless min- or max-height changed the parent's height:
  then it is dropped (as in Chromium).
- Line ends: collapsible spaces hanging at a line's end are left out
  of the inline boxes closed there and put a `<br>` after the content;
  inline boxes closing right after a `<br>` end on its line; in quirks
  mode a `<br>` gives the line height only when nothing precedes it on
  the line. Tables reset an inherited `-webkit-center`/`-left`/`-right`
  to `start`, so cells in a `<center>` table are not centred.
- `-webkit-line-clamp` (and `line-clamp`) with `display: -webkit-box`
  and `-webkit-box-orient: vertical`: laid out as a block whose height
  ends after the clamp's last line; that line's last run is cut to fit
  an ellipsis and flagged (`gal_run.ellipsis`). A vertical
  `-webkit-box` without a clamp is a flex column.
- Text runs and inline fragments are grouped by box: text after an
  inline-block on the same line is no longer lost to the inline-block's
  own runs (slashdot story titles).
- A line beside floats must fit the band over its whole height: a line
  holding a tall or wide inline-block, or a word wider than the room
  left, moves down to where the floats in the way end, as in Chromium.
- Static positions of absolutely positioned boxes as in Chromium: an
  originally inline one between blocks sits where `text-align` puts an
  empty line's start; ones just before inline content join its
  anonymous block (and its first line); a block-level one with nothing
  before it on a line stays on that line.
- Boxes follow the flat tree: a shadow host lays out its shadow tree,
  and slots hold their assigned light children or their fallback.

### Robustness
- Computed lengths are clamped to `GAL_MAX_PX`; out-of-memory unwinding
  is tested with every compiler in the runner.

### Host, threads, extensions
- `gal_host`: measurement, metrics, fonts, line breaking, images,
  fetching, diagnostics, unwinding. Deterministic defaults (Ahem
  metrics).
- Workers (`gal_threads`, `gal_hostthreads`): parallel sheet compiling,
  level-by-level style resolution, text processing and batched text
  measurement, with results identical whatever the thread count.
- Extensions: pseudo-classes, UA styles, units, typed custom properties,
  custom functions, custom at-rules, custom display types with a layout
  callback, computed-value hooks.
