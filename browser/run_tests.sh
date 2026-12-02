#!/bin/sh
# Unlicense (public domain): see LICENSE in the repository root
#
# run_tests.sh [--update]: build the browser and run its tests, headless.
# Nothing here opens a window: pages are rendered with --shot and the
# browser itself is driven with --script, both of which never start a
# video driver.
#
#   1. selftest: URL resolution (RFC 3986's examples), typed input, charsets
#   2. pages: tests/pages/*.html rendered and compared with tests/ref/
#   3. ui: tests/ui.script (palette, inspector, find, zoom, history, view
#      source, help) with its shots compared with tests/ref/
#   4. robustness: hostile pages (bench/hostile.py), random bytes, broken
#      markup, and network failures, under ASan and UBSan when clang is
#      there: each must render and exit cleanly
#
# References depend on the installed fonts (fontconfig); --update rewrites
# them. A page passes when at most 0.3% of its pixels differ by more than
# 24 levels in a channel.
set -u
cd "$(dirname "$0")"
OUT=../.work/browser-tests
UPDATE=0
[ "${1:-}" = "--update" ] && UPDATE=1
mkdir -p "$OUT" tests/ref
fail=0
pass=0
note() { printf '%s\n' "$*"; }
ok() { pass=$((pass + 1)); }
bad() { fail=$((fail + 1)); note "FAIL $*"; }

make -s CC="${CC:-cc}" >"$OUT/build.log" 2>&1 || { cat "$OUT/build.log"; echo "build failed"; exit 1; }
B=../.work/browser/galley-browser
SAN=$B
if command -v clang >/dev/null 2>&1 && [ "${GB_NO_ASAN:-0}" != 1 ]; then
    if make -s asan >"$OUT/asan.log" 2>&1; then SAN=../.work/browser-asan/galley-browser
    else note "note: ASan build failed (see $OUT/asan.log); robustness runs use the release build"; fi
fi
export ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1

# 1. selftest
if $SAN --selftest >"$OUT/selftest.log" 2>&1; then ok; else bad selftest; cat "$OUT/selftest.log"; fi

check() {   # check NAME: compare $OUT/NAME.png with tests/ref/NAME.png
    if [ $UPDATE = 1 ] || [ ! -f "tests/ref/$1.png" ]; then
        cp "$OUT/$1.png" "tests/ref/$1.png"; note "ref  $1 (written)"; ok; return
    fi
    if r=$($B --diff "$OUT/$1.png" "tests/ref/$1.png" --tol 24 --max-pct 0.3 --diff-out "$OUT/$1-diff.png"); then ok
    else bad "$1: $r (see $OUT/$1-diff.png)"; fi
}

# 2. pages
for p in tests/pages/*.html; do
    n=$(basename "$p" .html)
    if $B --shot "$p" "$OUT/$n.png" --size 800x600 2>"$OUT/$n.log"; then check "$n"
    else bad "$n: render failed"; fi
done
if $B --shot tests/pages/text.html "$OUT/text-zoom2.png" --size 600x400 --zoom 1.5 --dpr 2 2>/dev/null; then check text-zoom2
else bad "text-zoom2: render failed"; fi

# 3. the browser, scripted
rm -f "$OUT"/ui-*.png
if $SAN --script tests/ui.script >"$OUT/ui.log" 2>&1; then
    for s in page palette inspector find zoom-outlines source scroll fragment help; do
        if [ -f "$OUT/ui-$s.png" ]; then check "ui-$s"; else bad "ui-$s: no shot"; fi
    done
    grep -q "Boxes" "$OUT/ui.log" && ok || bad "ui: history did not return to boxes.html ($(cat "$OUT/ui.log"))"
else bad "ui script (see $OUT/ui.log)"; fi

# 4. robustness: every page must render and exit 0
H="$OUT/hostile"
mkdir -p "$H"
if command -v python3 >/dev/null 2>&1; then
    for k in "deep 5000" "deepstyle 2000" "inlines 20000" "floats 3000" "grid 2000" "flexnest 400" "table 200" "vars 24" "siblings 5000"; do
        set -- $k
        python3 ../bench/hostile.py "$1" "$2" >"$H/$1.html"
    done
    python3 - "$H" <<'PY'
import random, sys
d = sys.argv[1]
r = random.Random(7)
open(d + "/bytes.html", "wb").write(bytes(r.randrange(256) for _ in range(200000)))
tags = ["<div", "<p", "<table", "<td", "<tr", "<span", "<b", "<i", "<a href=#", "<img src=x", "<li", "<ul", "</div>", "</table>",
        "<style>", "</style>", "{", "}", ":", ";", "float:left", "position:absolute", "display:grid", "display:flex", "width:", "%", "calc(",
        "<svg>", "<math>", "<select>", "<option>", "<textarea>", "<!--", "-->", "&amp", "&#x", "\"", "'", ">", "<", "\0", "‮", "😀"]
open(d + "/soup.html", "w").write("".join(r.choice(tags) + str(r.randrange(100)) for _ in range(40000)))
css = "".join(r.choice(["*{", "}", "div:has(", ")", "@media (", "@import url(", "@layer a{", "--v:", "var(--v)", "calc(1px/0)",
    "border-radius:1e30px;", "box-shadow:0 0 1e9px red;", "background:linear-gradient(", "red,", "1e9%", "text-shadow:0 0 500px #000;",
    "font-size:1e9px;", "letter-spacing:-1e9px;", "outline:1e9px solid;", "background-size:0.0001px;", "background:url(x.png) repeat;"])
    for _ in range(20000))
open(d + "/css.html", "w").write("<style>" + css + "</style><div><p>text <b>bold</b><img src=x><table><td>cell</table>")
open(d + "/huge.html", "w").write("<style>div{width:1e9px;height:1e9px;border:1e6px dashed red;border-radius:50%;box-shadow:inset 0 0 99px #000;"
    "background:repeating-radial-gradient(red 0 1px, blue 1px 2px)}p{font-size:400px;text-shadow:0 0 90px red}</style><div><p>x</div>")
PY
fi
for f in "$H"/*.html; do
    n=$(basename "$f" .html)
    if timeout 120 $SAN --shot "$f" "$H/$n.png" --size 800x600 >"$H/$n.log" 2>&1; then ok
    else bad "hostile $n: exit $? (see $H/$n.log)"; fi
done
for u in tests/missing.html gopher://example.org/ http://127.0.0.1:9/ "http://nonexistent.invalid/" "data:text/html,<p>data" \
         "data:image/png;base64,AAAA" "view-source:tests/pages/text.html" "about:nothing" tests/pages/img/ tests/pages/img/p.jpg; do
    if timeout 60 $SAN --shot "$u" "$H/net.png" --size 400x300 >"$H/net.log" 2>&1; then ok
    else bad "load $u: exit $? (see $H/net.log)"; fi
done

note "browser tests: $pass passed, $fail failed"
[ $fail = 0 ]
