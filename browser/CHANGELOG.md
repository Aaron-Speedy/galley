# Galley Browser changelog

The browser shares Galley's version.

## Unreleased (toward 1.0.0)

The first version of the browser, built in Galley's repository under
`browser/`.

- Painting: a software rasterizer covering backgrounds (colors, images,
  gradients), borders in every style with elliptical radii, collapsed
  table borders, blurred box and text shadows, outlines, opacity,
  mask-image, stacking order and overflow clipping.
- Text: fontconfig, HarfBuzz and FreeType, with the same fonts used to
  measure for Galley and to paint; fallback per code point; color emoji.
- Images: stb_image, libwebp and nanosvg.
- Loading: libcurl, files, directories, data:, view-source: and about:
  pages; style sheets and images in parallel; charsets.
- The browser: an address bar, history, links, scrolling, zoom and
  relayout on resize. A Ctrl+K command palette, find in page, an
  inspector overlay with computed styles, box outlines, Galley's
  timings, view source, and box-tree and computed-style pages.
- Headless modes: `--shot`, `--script`, `--layout`, `--styles`,
  `--times`, `--diff` and `--selftest`.
- Tests: `run_tests.sh`, with page and UI references, and hostile input
  and network failures under ASan and UBSan.
- `tools/chrome_shot.py`: headless Chromium screenshots with scripts off
  (or on, with `--js`), for comparison.
- Real-world corpus work (`tools/corpus.py`, `tests/corpus/sites.txt`):
  web fonts (@font-face: WOFF2, WOFF, TrueType, OpenType, weight and
  style matching, unicode-range); transforms; group opacity; clip-path;
  rounded clipping of overflow and images; inline SVG (with `<use>` of
  local symbols); srcset, `<picture>` and video posters through
  `gal_image_source`; SVGs without a viewBox stretch to the box; linked
  resources resolve against `<base href>`; filter, backdrop-filter and
  mix-blend-mode; inline SVG styled from CSS and `<use>` of sprites;
  animated WebP; percent-encoded URLs; z-index across atomically painted
  boxes; gradients sized with cover and contain.
