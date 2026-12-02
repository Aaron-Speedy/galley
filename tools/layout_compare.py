#!/usr/bin/env python3
"""layout_compare.py: compare galley's layout with Chromium's.

Usage:
    tools/layout_compare.py [options] [GALLEY_OUTPUT...]     (or stdin)
    tools/layout_compare.py --fake [--jitter PX] [PAGE...]   (self-test input)

Galley's output format (text, one record per line, fields separated by
single spaces; numbers are CSS px as decimal floats):

    P <page>                      start of a page; <page> is the page's path
                                  relative to tests/layout without ".html",
                                  e.g. "block/margin-collapse-1"
    E <i> <tag> <x> <y> <w> <h>   element number i (tree order, html = 0,
                                  as document.querySelectorAll('*')): its
                                  border box, x and y from the top left of
                                  the initial containing block (scroll 0)
    E <i> <tag> none              element i generates no box (display:none,
                                  inside one, display:contents, or <head>
                                  and its contents)
    T <p> <x> <y> <w> <h>         one fragment of text (the part of one text
                                  node on one line), whose parent element is
                                  number p; fragments in document order

Lines starting with '#' and blank lines are ignored. For an inline element
split across lines, E gives the bounding box of all its fragments (as
getBoundingClientRect does).

Expected results are tests/layout/expected/<page>.json, written by
tools/chrome_rects.py. Comparison, per page in galley's output:

  elements  element i is checked when either side gives it a box; it
            agrees when both give a box and x, y, w, h all differ by at
            most the tolerance (--tol, default 0.5), or both say none.
            A tag mismatch means the trees differ: every element of that
            page then counts as disagreeing.
  text      text fragments are grouped by parent element and compared in
            order; fragments with zero width or height are dropped on both
            sides first (a collapsed space). A missing or extra fragment
            disagrees, as does one whose rect is off by more than --tol.
  wpt       data-expected-width/height and data-offset-x/y attributes
            (WPT's check-layout-th.js) are checked against galley's boxes:
            widths and heights against w and h, offsets against x and y
            relative to the padding box of the element Chromium reports as
            the offsetParent (the initial containing block when that is
            <body>); within 1px, since those values are integers.
  pages     a page agrees when every checked element and text fragment
            does.

Results are reported per area (the first component of the page path; for
imported WPT pages, wpt/<group>), and
the worst element mismatches are listed. Exit status 0 always, unless the
input cannot be read; use --strict to exit 1 when anything disagrees.
"""

import argparse
import json
import os
import random
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXPECTED = os.path.join(REPO, "tests", "layout", "expected")


def load_expected(page):
    p = os.path.join(EXPECTED, page + ".json")
    if not os.path.exists(p):
        return None
    with open(p) as f:
        return json.load(f)


def parse_galley(lines):
    pages = {}
    order = []
    cur = None
    for ln, line in enumerate(lines, 1):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        f = line.split(" ")
        if f[0] == "P":
            cur = {"elements": {}, "texts": []}
            name = f[1]
            if name.endswith(".html"):
                name = name[:-5]
            pages[name] = cur
            order.append(name)
        elif cur is None:
            raise SystemExit("line %d: record before any P line" % ln)
        elif f[0] == "E":
            i = int(f[1])
            if len(f) >= 4 and f[3] == "none":
                cur["elements"][i] = (f[2], None)
            else:
                cur["elements"][i] = (f[2], [float(v) for v in f[3:7]])
        elif f[0] == "T":
            cur["texts"].append((int(f[1]), [float(v) for v in f[2:6]]))
        else:
            raise SystemExit("line %d: unknown record %r" % (ln, f[0]))
    return pages, order


def diff(a, b):
    return max(abs(x - y) for x, y in zip(a, b))


def nonempty(r):
    return r[2] > 0 and r[3] > 0


class Tally:
    def __init__(self):
        self.el_ok = self.el_n = 0
        self.tx_ok = self.tx_n = 0
        self.wpt_ok = self.wpt_n = 0
        self.pg_ok = self.pg_n = 0


def compare_page(name, g, exp, tol, worst, fails):
    t = Tally()
    page_ok = True
    els = exp["elements"]
    # tree structure: tags must line up
    struct_ok = True
    for e in els:
        ge = g["elements"].get(e["i"])
        if ge is not None and ge[0] != e["tag"]:
            struct_ok = False
    if len(g["elements"]) and max(g["elements"]) >= len(els):
        struct_ok = False
    gbox = {}
    for e in els:
        ge = g["elements"].get(e["i"])
        gb = ge[1] if ge else None
        gbox[e["i"]] = gb
        eb = e["box"]
        if eb is None and gb is None:
            if ge is None and e["box"] is not None:
                pass
            continue
        t.el_n += 1
        ok = struct_ok and eb is not None and gb is not None and diff(eb, gb) <= tol
        if ge is None:
            ok = False
        if ok:
            t.el_ok += 1
        else:
            page_ok = False
            d = diff(eb, gb) if (eb is not None and gb is not None) else float("inf")
            worst.append((d, name, e["i"], e["tag"], eb, gb))
    # text fragments
    want = {}
    for tx in exp["texts"]:
        want.setdefault(tx["p"], []).extend(r for r in tx["rects"] if nonempty(r))
    got = {}
    for p, r in g["texts"]:
        if nonempty(r):
            got.setdefault(p, []).append(r)
    for p in sorted(set(want) | set(got)):
        w, gg = want.get(p, []), got.get(p, [])
        n = max(len(w), len(gg))
        t.tx_n += n
        for k in range(min(len(w), len(gg))):
            if struct_ok and diff(w[k], gg[k]) <= tol:
                t.tx_ok += 1
            else:
                page_ok = False
        if len(w) != len(gg):
            page_ok = False
    # check-layout-th.js expectations
    for e in els:
        ex = e.get("expect")
        if not ex:
            continue
        gb = gbox.get(e["i"])
        co = e.get("chrome_offset", {})
        for k, v in ex.items():
            try:
                v = float(v)
            except ValueError:
                continue
            got_v = None
            if gb is not None:
                if k == "data-expected-width":
                    got_v = gb[2]
                elif k == "data-expected-height":
                    got_v = gb[3]
                elif k in ("data-offset-x", "data-offset-y"):
                    # CSSOM: relative to the offsetParent's padding edge,
                    # or to the initial containing block when the
                    # offsetParent is null or <body>.
                    par = co.get("parent")
                    if par is None or els[par]["tag"] == "body":
                        pb, cl, ct = [0, 0, 0, 0], 0, 0
                    else:
                        pb = gbox.get(par)
                        cl = co.get("parent_client_left", 0)
                        ct = co.get("parent_client_top", 0)
                    if pb is not None:
                        if k == "data-offset-x":
                            got_v = gb[0] - pb[0] - cl
                        else:
                            got_v = gb[1] - pb[1] - ct
                else:
                    continue
            t.wpt_n += 1
            if got_v is not None and abs(got_v - v) < 1:
                t.wpt_ok += 1
    t.pg_n = 1
    t.pg_ok = 1 if page_ok else 0
    if not page_ok:
        fails.append(name)
    return t


def fake(pages, jitter):
    """Galley-format output made from the expected JSON (self-test)."""
    rnd = random.Random(1)
    out = []
    for page in pages:
        exp = load_expected(page)
        out.append("P " + page)
        for e in exp["elements"]:
            if e["box"] is None:
                out.append("E %d %s none" % (e["i"], e["tag"]))
            else:
                b = [v + rnd.uniform(-jitter, jitter) for v in e["box"]]
                out.append("E %d %s %s" % (e["i"], e["tag"], " ".join("%.4f" % v for v in b)))
        for tx in exp["texts"]:
            for r in tx["rects"]:
                out.append("T %d %s" % (tx["p"], " ".join("%.4f" % v for v in r)))
    return out


def all_pages():
    res = []
    for dp, dn, fn in os.walk(EXPECTED):
        dn.sort()
        for f in sorted(fn):
            if f.endswith(".json"):
                res.append(os.path.relpath(os.path.join(dp, f), EXPECTED)[:-5])
    return res


def pct(a, n):
    return "%6.1f%%" % (100.0 * a / n) if n else "     -"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("files", nargs="*")
    ap.add_argument("--tol", type=float, default=0.5)
    ap.add_argument("--worst", type=int, default=20, help="mismatches to list")
    ap.add_argument("--fails", action="store_true", help="list failing pages")
    ap.add_argument("--strict", action="store_true")
    ap.add_argument("--fake", action="store_true",
                    help="print galley-format output from the expectations")
    ap.add_argument("--jitter", type=float, default=0.0)
    a = ap.parse_args()

    if a.fake:
        pages = [p[:-5] if p.endswith(".html") else p for p in a.files] or all_pages()
        print("\n".join(fake(pages, a.jitter)))
        return 0

    lines = []
    if a.files:
        for fn in a.files:
            with open(fn) as f:
                lines.extend(f.read().splitlines())
    else:
        lines = sys.stdin.read().splitlines()
    pages, order = parse_galley(lines)

    areas = {}
    worst, fails, missing = [], [], []
    for name in order:
        exp = load_expected(name)
        if exp is None:
            missing.append(name)
            continue
        t = compare_page(name, pages[name], exp, a.tol, worst, fails)
        parts = name.split("/")
        area = "/".join(parts[:2]) if parts[0] == "wpt" and len(parts) > 2 else parts[0]
        A = areas.setdefault(area, Tally())
        for k in vars(t):
            setattr(A, k, getattr(A, k) + getattr(t, k))

    tot = Tally()
    print("%-12s %16s %16s %16s %16s" % ("area", "pages", "elements", "text", "wpt-expected"))
    for area in sorted(areas):
        A = areas[area]
        for k in vars(A):
            setattr(tot, k, getattr(tot, k) + getattr(A, k))
        print("%-12s %s %4d/%-4d %s %5d/%-5d %s %4d/%-4d %s %4d/%-4d" % (
            area, pct(A.pg_ok, A.pg_n), A.pg_ok, A.pg_n,
            pct(A.el_ok, A.el_n), A.el_ok, A.el_n,
            pct(A.tx_ok, A.tx_n), A.tx_ok, A.tx_n,
            pct(A.wpt_ok, A.wpt_n), A.wpt_ok, A.wpt_n))
    print("%-12s %s %4d/%-4d %s %5d/%-5d %s %4d/%-4d %s %4d/%-4d" % (
        "total", pct(tot.pg_ok, tot.pg_n), tot.pg_ok, tot.pg_n,
        pct(tot.el_ok, tot.el_n), tot.el_ok, tot.el_n,
        pct(tot.tx_ok, tot.tx_n), tot.tx_ok, tot.tx_n,
        pct(tot.wpt_ok, tot.wpt_n), tot.wpt_ok, tot.wpt_n))
    if missing:
        print("\nno expectation for %d pages: %s" % (len(missing), " ".join(missing[:10])))
    if worst and a.worst:
        worst.sort(key=lambda w: -w[0])
        print("\nworst element mismatches (page, element, tag, chrome box, galley box):")
        for d, name, i, tag, eb, gb in worst[:a.worst]:
            fmt = lambda b: "none" if b is None else "[%s]" % " ".join("%g" % round(v, 2) for v in b)
            print("  %-40s %4d %-10s %-28s %s" % (name, i, tag, fmt(eb), fmt(gb)))
    if a.fails and fails:
        print("\nfailing pages:")
        for f in fails:
            print("  " + f)
    if a.strict and (fails or missing):
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
