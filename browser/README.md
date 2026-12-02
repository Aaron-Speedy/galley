# Galley Browser

A small desktop web browser built on Galley, for trying Galley on real
pages. Galley parses, styles and lays out; the browser does the rest:
fetching, fonts, images, painting, scrolling, links and history. It also
shows what Galley made: the boxes under the pointer with their computed
style, every box outlined, Galley's timings, the box tree and the source.

Version: the browser shares Galley's version (`galley-browser --version`;
it is also on the help page, `about:help`).

There is no JavaScript, as Galley has none.

## Running it

    galley-browser [URL or path]

`galley-browser` is the launcher in `~/.local/bin/my_tools/`. It builds the
browser from `browser/` when needed and runs it. From the repository:

    make -C browser                 # ../.work/browser/galley-browser
    .work/browser/galley-browser https://en.wikipedia.org/wiki/Typesetting

Addresses: `http(s)://` URLs, file paths (`/path`, `~/path`, `./path`,
`file://`), directories (listed), `data:` URLs, `view-source:URL`,
`about:help` and `about:blank`. A name with no scheme gets `https://`.

## Keys and commands

Ctrl+K opens the command palette. Type part of a command's name, choose
with Up and Down, and run it with Enter. Every command is listed below
with its shortcut. The help page, `about:help` (F1), lists them too, from
the same table in `ui.c`.

| command | keys |
|---|---|
| Open URL (focus the address bar) | Ctrl+L |
| Back, Forward | Alt+Left, Alt+Right, mouse buttons 4 and 5 |
| Reload | Ctrl+R, F5 |
| Stop loading | Esc |
| Find in page (Enter, Shift+Enter step) | Ctrl+F, F3 |
| Zoom in, out, reset | Ctrl+=, Ctrl+-, Ctrl+0, Ctrl+wheel |
| Inspector overlay (click pins an element) | F12, Ctrl+Shift+I |
| Box outlines | Ctrl+Shift+O |
| Galley timings | Ctrl+Shift+T |
| View source | Ctrl+U |
| View box tree | palette only |
| View computed styles | palette only |
| Copy page URL | Ctrl+Shift+C |
| Save screenshot (to ~/Pictures) | Ctrl+Shift+S |
| Toggle dark preference (prefers-color-scheme) | palette only |
| Scroll to top, bottom | Home, End |
| Help: keys and commands | F1 |
| Quit | Ctrl+Q |

Scrolling: the wheel, Shift+wheel sideways, Up and Down, Page Up and Page
Down, and Space. There are no single-letter shortcuts.

## Headless modes

None of these opens a window; they never start a video driver.

    galley-browser --shot URL OUT.png [--size WxH] [--full] [--zoom Z]
                   [--dpr D] [--chrome] [--dark]
    galley-browser --script FILE [--size WxH] [--dpr D]
    galley-browser --layout URL [--size WxH]     # Galley's box tree
    galley-browser --times URL [--size WxH]      # Galley's timings
    galley-browser --diff A.png B.png [--tol T] [--max-pct P]
                   [--diff-out OUT.png]
    galley-browser --score A.png B.png [--limit PX]
    galley-browser --selftest
    galley-browser --about help                  # an about: page's HTML

`--shot` renders a page; with `--full`, the whole page height; with
`--chrome`, the whole browser window. `--script` drives the browser itself
(the toolbar, the palette, the inspector) from a file of commands: `size W
H`, `open URL`, `wait`, `key ctrl+k`, `type TEXT`, `move X Y`, `click X Y
[BUTTON]`, `wheel DY`, `command NAME`, `shot OUT.png`, `title`, `echo
TEXT`. See `tests/ui.script`.

`tools/chrome_shot.py` takes headless Chromium's screenshots of the same
pages, with scripts disabled, for comparison:

    browser/tools/chrome_shot.py --size 1024x768 [--js] URL OUT.png

`--js` lets the page's scripts run, to tell differences that come from
scripts apart from Galley's own.

## The real-world corpus

`tests/corpus/sites.txt` lists real sites of every kind (small
businesses, WordPress and site builders, docs, news, government, shops,
reference). `tools/corpus.py` shoots each with the browser and with
headless Chromium (scripts off and on) and scores them with `--score`:
the percentage of 16 px cells, over the top 4096 px, whose mean color
matches within a cell of the same place. It also marks sites that block
one of the browsers (bot checks, HTTP errors), which say nothing about
Galley.

    browser/tools/corpus.py [--out DIR] [--only PATTERN] [--galley-only]

The results go to `.work/corpus/` (shots, logs and `scores.tsv`).

## Tests

    browser/run_tests.sh [--update]

It builds the browser, then:

- runs `--selftest`: URL resolution against RFC 3986's examples, typed
  addresses, charsets;
- renders `tests/pages/*.html` and compares them with `tests/ref/`;
- drives the browser with `tests/ui.script` and compares its shots;
- loads hostile and broken pages and failing addresses under ASan and
  UBSan (when clang is there). Each must render and exit cleanly.

All of it runs headless. The references depend on the installed fonts;
`--update` rewrites them. Galley's `tests/run.sh` runs this script too.

## How it works

Everything is C99, procedural, in a few files (see `gb.h`):

- `font.c`: fontconfig matching (CSS generic families mapped as Chromium
  maps them), HarfBuzz shaping with fractional advances, FreeType
  rasterizing with a glyph cache, and fallback fonts per code point.
  Galley's `measure`, `metrics` and `font` callbacks use it, and so does
  the painter, so layout and pixels agree.
- `net.c`: URL resolution, libcurl (redirects, compression, timeouts, size
  caps), files and directory listings, `data:` URLs, charsets.
- `image.c`: stb_image (PNG, JPEG, GIF, BMP), libwebp, nanosvg for SVG.
- `page.c`: a page and its resources. Loading fetches the document, then
  its style sheets and images in parallel, once. Rebuilding for a resize
  or zoom parses, styles and lays out again from memory, into a fresh
  arena.
- `paint.c`: a software rasterizer (antialiased rectangles, rounded
  rectangles, border rings in every style, gradients, blurred shadows,
  images, glyphs), and the painter. It walks Galley's box tree in CSS
  painting order: stacking contexts by z-index, then backgrounds, floats,
  inline content and positioned boxes.
- `ui.c`: the browser. Its loading runs on a thread, and it never touches
  SDL.
- `main.c`: the SDL3 window and the headless modes.

Dependencies: SDL3, FreeType, HarfBuzz, fontconfig, libcurl, libwebp.
Vendored: stb_image, stb_image_write, nanosvg (see THIRD-PARTY.md).
Portions of this software are copyright The FreeType Project
(www.freetype.org). All rights reserved.

## Limits

- No JavaScript, no forms (controls are drawn, not usable), no text
  selection or copying from the page.
- Boxes with `overflow: auto` or `scroll` scroll with the wheel only (no
  keys, no dragging); hit testing inside a scrolled box is the browser's
  own (tree order), not Galley's painting-order gal_hit.
- Transforms, group opacity and clip-path paint through an offscreen
  layer resampled bilinearly, so scaled-up content is softer than
  Chromium's, which rasterizes again at the new scale.
- Text in SVG images is not drawn (nanosvg has no text), nor are SVG
  filters, masks or patterns. Inline `<svg>` is drawn by serializing it
  for nanosvg with Galley's computed fill and stroke, so CSS rules aimed
  at SVG elements work. `clip-path: url(#...)`, `path()` and `shape()`
  are ignored; `filter: url(#...)` too.
- Video, audio, canvas and iframes draw nothing (a video shows its
  poster, not its first frame); animated images show their first frame.
- `mix-blend-mode` blends with everything painted below, not only the
  enclosing stacking context (isolation is not honored).
- Galley's own limits apply: no multi-column layout, no writing modes
  other than horizontal, no bidi reordering (see Galley's STATUS.md).

## License

The Unlicense (public domain), as Galley. Vendored code keeps its own
license (THIRD-PARTY.md).
