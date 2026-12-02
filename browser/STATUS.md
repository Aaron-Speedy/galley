# Galley Browser status

The browser ships with Galley and shares its version (0.9.0 until Galley's
1.0). Its checklist below is part of Galley's 1.0 checklist.

## 1.0 checklist

- [x] Painting: background colors, images (repeat, position, size,
      origin, clip, attachment) and gradients (linear, radial, conic,
      repeating); borders in every style with elliptical radii;
      collapsed table borders; box and text shadows with blur; outlines;
      opacity; mask-image; z-index stacking; overflow clipping; position:
      fixed against scrolling.
- [x] Text: fontconfig matching with Chromium's generic families,
      HarfBuzz shaping, per-code-point fallback (CJK, emoji), the same
      fonts for Galley's measurement and for painting; decorations in
      every style; letter- and word-spacing; justification; list
      markers; tabs.
- [x] Images: PNG, JPEG, GIF, BMP (stb_image), WebP (libwebp), SVG
      (nanosvg), data: URLs; sizes reported to Galley before layout.
- [x] Loading: http and https (libcurl: redirects, compression, timeouts,
      size caps), files and directories, data:, view-source:, about:;
      linked sheets and @import through Galley's fetch hook; images and
      sheets fetched in parallel, once per page; charsets (windows-1252,
      Latin-1, UTF-16); a User-Agent naming the browser.
- [x] Navigation: address bar; back, forward and reload; links through
      gal_hit (fixed boxes too); fragments; scrolling by wheel and keys;
      zoom; scroll containers (wheel); a resize lays the page out again;
      loading on a thread.
- [x] Test aids: inspector overlay with computed style; box outlines;
      Galley's timings; view source; box tree and computed-style pages;
      `--layout`, `--styles` and `--times`.
- [x] Commands: Ctrl+K palette, the standard shortcuts, no single-letter
      bindings; the help page generated from the command table.
- [x] Headless: `--shot` (page or whole browser, any size, zoom, scale)
      and `--script` (the browser driven by scripted input); never a
      window.
- [x] Tests: `run_tests.sh`, with a selftest, page and UI references, and
      hostile pages, random bytes and network failures under ASan and
      UBSan. 39 checks, all passing. Galley's 401 corpus pages also
      render cleanly under ASan and UBSan.
- [x] Docs: README.md (keys, palette, modes, design, limits),
      THIRD-PARTY.md, the help page, and the launcher's
      `galley-browser.docs.md`; the version is shown in the app.
- [x] License: the Unlicense; vendored code recorded with its licenses.
- [x] Checked against headless Chromium (scripts off) on local pages and
      real sites (below).
- [x] The Galley issues found through the browser are fixed (below).

## Compared with Chromium

`tools/chrome_shot.py` takes headless Chromium's screenshots with
scripts disabled; `galley-browser --shot` takes the browser's. Real
pages checked: example.com, Wikipedia (Typesetting, Galley proof),
text.npr.org, lite.cnn.com, Hacker News, LWN, craigslist, the HTML
spec (multipage, and the 16 MB single page: about 12 s to load, nearly
all of it Galley's style and layout of 640k boxes).

With Galley's fixes, every one of these matches Chromium in layout at
1024x768, and Wikipedia also at 1600x900 (its page grid). What still
differs is small: dashed border rhythm, glyph rasterization, Wikipedia's
sticky TOC fade (Galley lays sticky out as relative), and the time-varying
content of news pages.

The local test pages (`tests/pages/`) match Chromium closely: border
styles, radii, gradients, shadows, stacking, decorations, fonts and
fallback, lists, images, backgrounds, tables. Sans-serif text widths
agree with Chromium's to a hundredth of a pixel.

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

## Limits

See README.md. The main ones: no JavaScript, no forms, no text
selection, no scrolling inside scrollable boxes, group opacity
approximated per primitive, no text in SVG images.
