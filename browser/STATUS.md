# Galley Browser status

The browser ships with Galley and shares its version (0.9.0 until Galley's
1.0). Its checklist below is part of Galley's 1.0 checklist.

## 1.0 checklist: not done

The browser's own features are in place, but it is **not ready for 1.0**:
on real sites it still renders a large share of pages visibly
differently from Chromium. An earlier version of this file ticked every
box after checking a handful of simple pages; that was premature.

Done:

- [x] Painting: backgrounds, borders, radii, shadows, outlines,
      opacity (as a group), mask-image, transforms, clip-path, filter,
      backdrop-filter, mix-blend-mode, stacking, overflow clipping
      (rounded too), fixed positioning.
- [x] Text: fontconfig with Chromium's generic families, HarfBuzz,
      fallback per code point, color emoji, web fonts (@font-face with
      WOFF2, WOFF, TrueType and OpenType; weight, style and
      unicode-range matching).
- [x] Images: PNG, JPEG, GIF, BMP, WebP, SVG (files and inline `<svg>`),
      srcset and `<picture>`, video posters.
- [x] Loading, navigation, the Ctrl+K palette, test aids, headless
      modes, the test suite, docs and license.

Not done:

- [ ] Real-site fidelity: see the corpus below. 1.0 needs most compared
      sites at 90 or better and no class of page broken.
- [ ] Text in SVG images, SVG filters/masks/patterns, CSS rules aimed
      at inline SVG elements.
- [ ] Multi-column layout, writing modes, bidi (Galley).
- [ ] Forms are drawn, not usable; no text selection.
- [ ] Video, audio, canvas and iframes draw nothing.

## The real-world corpus

`tests/corpus/sites.txt` holds 138 sites of every kind: small
businesses and personal sites, WordPress and site builders (Wix,
Squarespace, Webflow, Shopify...), docs, news, government, shops and
reference sites. `tools/corpus.py` shoots each at 1024 px wide with the
browser and with headless Chromium on the same machine (same fonts),
scripts off and on, and scores the browser against Chromium with
scripts off: the share of 16 px cells over the top 4096 px whose mean
color matches (within a cell up or down). A site that blocks one of the
browsers (a bot check, an HTTP error) is left out of the pass rate, and
listed.

CORPUS_RESULTS

Fixed in the browser through the corpus: web fonts; transforms, group
opacity, clip-path, filters and blend modes through an offscreen layer;
rounded clipping; inline SVG, sprites through `<use>`, and SVG styled
from CSS; srcset and `<picture>`; animated WebP (CDNs serve it for GIF
URLs); SVGs without a viewBox; `<base href>`; percent-encoding of
resolved URLs (font paths with spaces); z-indexed boxes inside floats
and positioned boxes without a z-index joining the enclosing stacking
context; gradients sized with cover or contain.

### Pages that differ because there is no JavaScript

The browser runs no scripts, so it is compared with Chromium with
scripts off. Where Chromium without scripts looks like the browser, a
difference from the live site is not a Galley bug.

acts1422.com ("two pages show in the same page") is one: the page holds
every article in the HTML and a script (`#jim-pages`) shows one at a
time. Chromium with scripts off shows them all too: 8911 px tall against
4404 px with scripts on; the browser gives 9008 px. What was a real
difference there was its web fonts (DraftSans and DraftDisplay through
@font-face), now loaded: it scores 98.5 against Chromium without
scripts. Others like it: microsoft.com (blank without scripts in both),
loc.gov and squarespace.com (their no-script and scripted pages differ;
the browser is closer to the scripted one in places).

## Galley issues found through the browser

Reported to Galley's lead with minimal cases:

| # | issue | state |
|---|---|---|
| 1 | calc() in media queries never matched | fixed |
| 2 | UA sheet: u/s/del/ins decorations, monospace 13px, table[border] cells, form control fonts | fixed |
| 3 | mask-image not exposed | fixed (painted here) |
| 4 | outside list marker geometry | intended (host fallback) |
| 5 | auto margins with max-width | fixed |
| 6 | half-leading rounding | fixed |
| 7 | gal_dump_style listed currentcolor colors | fixed |
| 8 | margins after a collapsed-through empty block | fixed |
| 9 | quirks-mode table resets (Hacker News centred) | fixed |
| 10 | overflow: hidden block in a column flex item loses its floats (craigslist) | fixed |
| 11 | form control sizes (submit inputs, select, textarea, input widths) | fixed |
| 12 | grid-template-areas names other than known atoms lost (Wikipedia at 1120px and wider) | fixed |
| 13 | @font-face not exposed to the host (acts1422.com and most modern sites) | fixed (gal_fontface) |
| 14 | `:host` in light-DOM sheets (arcticcircle, allbirds) | fixed |
| 15 | table heights and percentage widths (berkshirehathaway) | fixed |
| 16 | `<body link>`, `background` attributes (spacejam) | fixed |
| 17 | url() relative to the style sheet, not the page | fixed |
| 18 | transforms not exposed (kingarthurbaking drawer, css-tricks) | fixed (gal_box_transform) |
| 19 | animations: end state of fill-mode forwards (yoast) | fixed |
| 20 | clip-path not exposed (texas.gov: a 100vmax shadow clipped by inset()) | fixed (gal_box_clip) |
| 21 | srcset, `<picture>` and poster choice | fixed (gal_image_source) |
| 22 | block images with max-width: 100% got width 0 (w3.org) | fixed |
| 23 | closed `<details>` showed its content (sqlite.org) | fixed |
| 24 | block inside an inline (`<picture><img style=display:block>`) laid out at 0x0 (npr.org, wix.com) | fixed |
| 25 | filter, backdrop-filter, mix-blend-mode not exposed (cdc.gov) | fixed (painted here) |
| 26 | container query units and @container (wired.com headlines at 22 px, not 48) | fixed |

## Limits

See README.md. The main ones: no JavaScript, no forms, no text
selection, no keyboard scrolling inside scrollable boxes, no text in SVG
images, no video.
