#!/usr/bin/env python3
"""import_wpt.py: turn WPT check-layout tests into galley test pages.

Usage:
    tools/import_wpt.py fetch RAW_DIR        download candidate tests
    tools/import_wpt.py convert RAW_DIR      write candidate pages
    tools/import_wpt.py prune                drop pages Chromium disagrees with

RAW_DIR holds WPT test files listed (by WPT path) in RAW_DIR/../all.txt, downloaded from
https://raw.githubusercontent.com/web-platform-tests/wpt/master/<path>,
each named <path> with '/' replaced by '_'. convert keeps the tests that
use check-layout-th.js (data-expected-* attributes) and that galley can run
as static pages, and writes them to tests/layout/wpt/<group>/<name>.html:

  - every <script> is removed. A test whose inline scripts do anything but
    call checkLayout (or wait for load or fonts first) is rejected, since
    it would change the page in Chromium;
  - onload attributes are removed;
  - /fonts/ahem.css becomes ../ahem-face.css (the @font-face rule only:
    WPT pages keep their own fonts and sizes) and /css/support/*.css
    become ../support/*.css, vendored copies. A test linking any other
    stylesheet, or using images, frames, canvas, video, objects, or url()
    other than data: URLs, is rejected.

After recording expectations with tools/chrome_rects.py, prune deletes
the pages (and their JSON) where Chromium itself fails a data-expected-*
or data-offset-* check, or where some non-blank text is laid out in a font
other than Ahem (galley's test measurer only models Ahem).
"""

import json
import os
import re
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(REPO, "tests", "layout", "wpt")
EXP = os.path.join(REPO, "tests", "layout", "expected", "wpt")

GROUPS = [
    ("css_css-flexbox_", "flexbox"),
    ("css_css-grid_", "grid"),
    ("css_css-sizing_", "sizing"),
    ("css_CSS2_", "css2"),
]

SUPPORT = {"grid.css", "alignment.css", "width-keyword-classes.css",
           "height-keyword-classes.css"}

SCRIPT_RE = re.compile(r"<script\b[^>]*>(.*?)</script\s*>", re.S | re.I)
ALLOWED_JS = [
    r"checkLayout\s*\(\s*(['\"])[^'\"]*\1\s*(,\s*[^)]*)?\)\s*;?",
    r"window\.onload\s*=", r"window\.addEventListener\s*\(\s*['\"]load['\"]\s*,",
    r"document\.fonts\.ready\.then\s*\(", r"function\s*\w*\s*\(\s*\)",
    r"setup\s*\(\s*\{\s*explicit_done\s*:\s*true\s*\}\s*\)\s*;?",
    r"\(\s*\)\s*=>", r"done\s*\(\s*\)\s*;?", r"//[^\n]*", r"/\*.*?\*/",
    r"[{}();,\s]",
]


def js_ok(code):
    rest = code
    for pat in ALLOWED_JS:
        rest = re.sub(pat, "", rest, flags=re.S)
    return rest.strip() == ""


def convert_one(src, text):
    low = text.lower()
    if "checklayout" not in low:
        return None, "no checkLayout"
    for bad in ("<img", "<iframe", "<object", "<video", "<canvas", "<embed",
                "<picture", "<audio", "<svg", "<math", "<input", "<button",
                "<select", "<textarea", "writing-mode", "direction: rtl",
                "direction:rtl", "dir=\"rtl\"", "dir=rtl"):
        if bad in low:
            return None, "uses " + bad
    for m in re.finditer(r"url\(\s*['\"]?([^'\")]*)", text, re.I):
        if not m.group(1).startswith("data:"):
            return None, "url()"
    for m in SCRIPT_RE.finditer(text):
        tag = m.group(0)[:m.group(0).index(">")]
        if "src" in tag:
            continue
        if not js_ok(m.group(1)):
            return None, "script"
    text = SCRIPT_RE.sub("", text)
    text = re.sub(r"\s+onload\s*=\s*(\"[^\"]*\"|'[^']*'|[^\s>]+)", "", text, flags=re.I)

    def link(m):
        href = m.group(2)
        if href == "/fonts/ahem.css":
            return m.group(1) + "../ahem-face.css" + m.group(3)
        base = href.rsplit("/", 1)[-1]
        if (href.startswith("/css/support/") or href.startswith("../../support/")) and base in SUPPORT:
            return m.group(1) + "../support/" + base + m.group(3)
        raise ValueError(href)

    try:
        text = re.sub(r"(<link\b[^>]*rel=[\"']?stylesheet[\"']?[^>]*href=[\"'])([^\"']*)([\"'])",
                      link, text, flags=re.I)
        text = re.sub(r"(<link\b[^>]*href=[\"'])([^\"']*)([\"'][^>]*rel=[\"']?stylesheet)",
                      link, text, flags=re.I)
    except ValueError as e:
        return None, "links %s" % e
    if "data-expected" not in text and "data-offset" not in text:
        return None, "no expectations left"
    header = "<!-- From WPT %s (BSD-3-Clause, see ../LICENSE); scripts removed by tools/import_wpt.py. -->\n" % src
    if text.lower().startswith("<!doctype"):
        nl = text.index("\n") + 1 if "\n" in text else len(text)
        text = text[:nl] + header + text[nl:]
    else:
        text = header + text
    return text, None


def convert(raw):
    os.makedirs(OUT, exist_ok=True)
    with open(os.path.join(OUT, "ahem-face.css"), "w") as f:
        f.write("/* The Ahem font only (WPT's /fonts/ahem.css): every glyph a 1em box. */\n"
                "@font-face { font-family: Ahem; src: url(../../../vendor/ahem/Ahem.ttf); }\n")
    kept, why = 0, {}
    with open(os.path.join(raw, "..", "all.txt")) as f:
        paths = [l.strip() for l in f if l.strip()]
    for src in sorted(paths):
        fn = src.replace("/", "_")
        if not os.path.exists(os.path.join(raw, fn)):
            continue
        group = None
        for pre, g in GROUPS:
            if fn.startswith(pre):
                group = g
        if not group:
            continue
        # name: the path below the group's directory, '/' as '-'
        top = {"flexbox": "css/css-flexbox/", "grid": "css/css-grid/",
               "sizing": "css/css-sizing/", "css2": "css/CSS2/"}[group]
        name = src[len(top):].replace("/", "-")
        with open(os.path.join(raw, fn), encoding="utf-8", errors="replace") as f:
            text = f.read()
        out, reason = convert_one(src, text)
        if out is None:
            why[reason] = why.get(reason, 0) + 1
            continue
        d = os.path.join(OUT, group)
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, name), "w") as f:
            f.write(out)
        kept += 1
    print("kept %d" % kept)
    for k, v in sorted(why.items(), key=lambda kv: -kv[1]):
        print("  rejected %4d: %s" % (v, k))


DIRS = ["css/css-flexbox", "css/css-grid/layout-algorithm", "css/css-grid/placement",
        "css/css-grid/alignment", "css/css-grid/grid-definition", "css/css-grid/grid-items",
        "css/CSS2/floats", "css/CSS2/normal-flow", "css/css-sizing", "css/CSS2/positioning",
        "css/CSS2/abspos"]


def fetch(raw):
    """List DIRS through the GitHub API (gh; at most 1000 entries per
    directory) and download every non-reference .html test."""
    import subprocess
    import urllib.request
    from concurrent.futures import ThreadPoolExecutor
    os.makedirs(raw, exist_ok=True)
    paths = []
    for d in DIRS:
        out = subprocess.run(["gh", "api", "repos/web-platform-tests/wpt/contents/" + d,
                              "--jq", '.[] | select(.type=="file") | .path'],
                             capture_output=True, text=True).stdout.split()
        paths += [p for p in out if p.endswith(".html") and not p.endswith("-ref.html")]
    with open(os.path.join(raw, "..", "all.txt"), "w") as f:
        f.write("\n".join(paths) + "\n")

    def get(p):
        dst = os.path.join(raw, p.replace("/", "_"))
        if not os.path.exists(dst):
            url = "https://raw.githubusercontent.com/web-platform-tests/wpt/master/" + p
            with urllib.request.urlopen(url) as r, open(dst, "wb") as f:
                f.write(r.read())

    with ThreadPoolExecutor(16) as ex:
        list(ex.map(get, paths))
    print("%d tests in %s" % (len(paths), raw))


def chrome_passes(d):
    for e in d["elements"]:
        ex, co = e.get("expect"), e.get("chrome_offset")
        if not ex:
            continue
        if co is None:
            return False
        for k, v in ex.items():
            try:
                v = float(v)
            except ValueError:
                continue
            got = {"data-expected-width": co["width"], "data-expected-height": co["height"],
                   "data-offset-x": co["left"], "data-offset-y": co["top"],
                   "data-expected-client-width": co["client_width"],
                   "data-expected-client-height": co["client_height"],
                   "data-expected-scroll-width": co["scroll_width"],
                   "data-expected-scroll-height": co["scroll_height"]}.get(k)
            if got is not None and abs(got - v) >= 1:
                return False
    return True


def prune():
    dropped = kept = 0
    for dp, dn, fn in os.walk(EXP):
        for f in fn:
            p = os.path.join(dp, f)
            with open(p) as fh:
                d = json.load(fh)
            ok = chrome_passes(d) and all(
                t.get("ahem", True) or not t["text"].strip() for t in d["texts"])
            if ok:
                kept += 1
                continue
            os.remove(p)
            page = os.path.join(REPO, "tests", "layout", d["page"])
            if os.path.exists(page):
                os.remove(page)
            dropped += 1
    print("kept %d, dropped %d" % (kept, dropped))


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "fetch":
        fetch(sys.argv[2])
    elif len(sys.argv) == 3 and sys.argv[1] == "convert":
        convert(sys.argv[2])
    elif len(sys.argv) == 2 and sys.argv[1] == "prune":
        prune()
    else:
        print(__doc__)
        sys.exit(2)
