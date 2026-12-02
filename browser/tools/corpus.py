#!/usr/bin/env python3
# Unlicense (public domain): see LICENSE in the repository root
"""corpus.py: score Galley against headless Chromium on real sites.

Usage:
    browser/tools/corpus.py [--out DIR] [--only PATTERN] [--galley-only] [--jobs N] [--score-only]

Every site of tests/corpus/sites.txt is shot full page at 1024 wide by
galley-browser (g.png) and by headless Chromium with scripts off (c.png,
what Galley should match) and on (j.png). Never opens a window. Scores
are galley-browser --score over the top 4096 px (percent of 16 px cells
that match):
    galley  Galley against Chromium with scripts off
    js      Chromium with scripts on against off: low marks a page whose
            look depends on scripts, so its no-JS rendering is not the
            page people see (not a Galley bug)
DIR (default .work/corpus) gets a folder per site and scores.tsv.
--galley-only reshoots Galley and keeps Chromium's shots (after a fix).
--jobs N runs at most N renderers at once (default 5: Chromium and four
Galley shots; with 1, Chromium's shots first, then Galley's).
--score-only scores the shots already in DIR (taken on another machine).
"""
import os, re, subprocess, sys, time
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
GB = os.path.join(ROOT, ".work", "browser", "galley-browser")


def sites(pattern):
    out = []
    for line in open(os.path.join(HERE, "..", "tests", "corpus", "sites.txt")):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        kind, url = line.split(None, 1)
        if pattern and not re.search(pattern, line):
            continue
        name = re.sub(r"^https?://(www\.)?", "", url)
        name = re.sub(r"[^A-Za-z0-9.]+", "_", name).strip("_")
        out.append((kind, url, name))
    return out


def galley(url, d):
    t0 = time.time()
    try:
        r = subprocess.run([GB, "--shot", url, os.path.join(d, "g.png"), "--full"],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120)
        code = r.returncode
        log = r.stdout
    except subprocess.TimeoutExpired as e:
        code, log = "timeout", e.stdout or b""
    open(os.path.join(d, "g.log"), "wb").write(log or b"")
    return code, time.time() - t0


BLOCKED = re.compile(r"access denied|you have been blocked|enable javascript and cookies|just a moment\.\.\.|"
                     r"verify you are human|are you a robot|request unsuccessful|attention required|"
                     r"pardon our interruption|unusual traffic|making sure you(&#x27;|')re not a bot|prove your humanity|"
                     r"oh noes|system maintenance|please enable js and disable any ad blocker|"
                     r"experiencing an access issue|bots use duckduckgo too", re.I)


def visible_text(html):
    """The page's title and text, without scripts, styles and tags (so a
    reCAPTCHA script on a normal page is not taken for a bot check)."""
    html = re.sub(r"(?is)<(script|style|noscript|template)\b.*?</\1>", " ", html)
    html = re.sub(r"(?s)<!--.*?-->", " ", html)
    return re.sub(r"\s+", " ", re.sub(r"<[^>]*>", " ", html))


def blocked(d):
    """Why a site cannot be compared, or None: a site that refuses one of
    the two browsers (a bot check, an error page, an empty page) says
    nothing about Galley."""
    try:
        html = open(os.path.join(d, "c.html"), errors="replace").read()
        text = visible_text(html)
        m = BLOCKED.search(text[:20000])
        if m:
            return "chromium blocked: " + m.group(0).lower()
        if "captcha-delivery.com" in html or len(text.strip()) < 40:
            return "chromium blocked: empty page"
    except OSError:
        pass
    try:
        log = open(os.path.join(d, "g.log"), errors="replace").read()
        if "HTTP status" in log or "Could not resolve" in log or "timed out" in log.lower():
            return "galley: " + log.strip().splitlines()[-1][len("galley-browser: "):]
    except OSError:
        pass
    return None


def score(a, b):
    if not (os.path.exists(a) and os.path.exists(b)):
        return None, None, None
    r = subprocess.run([GB, "--score", a, b, "--limit", "4096"], stdout=subprocess.PIPE, text=True)
    m = re.match(r"score ([\d.]+) heights (\d+) (\d+)", r.stdout)
    return (float(m.group(1)), int(m.group(2)), int(m.group(3))) if m else (None, None, None)


def main():
    args = sys.argv[1:]
    out = os.path.join(ROOT, ".work", "corpus")
    only, gonly, jobs, sonly = None, False, 5, False
    while args:
        a = args.pop(0)
        if a == "--out":
            out = args.pop(0)
        elif a == "--only":
            only = args.pop(0)
        elif a == "--galley-only":
            gonly = True
        elif a == "--score-only":
            sonly = True
        elif a == "--jobs":
            jobs = max(1, int(args.pop(0)))
        else:
            print(__doc__)
            return 2
    ss = sites(only)
    for _, _, n in ss:
        os.makedirs(os.path.join(out, n), exist_ok=True)
    def chrome():
        # one Chromium at a time: they share the profile folder
        for flag, f in (([], "c.png"), (["--js"], "j.png")):
            pairs = []
            for _, u, n in ss:
                pairs += [u, os.path.join(out, n, f)]
            with open(os.path.join(out, "chrome-%s.log" % f[0]), "w") as log:
                subprocess.run([sys.executable, os.path.join(HERE, "chrome_shot.py"), "--full"] + flag + pairs,
                               stdout=log, stderr=log)
    if sonly:
        gres = [("-", 0.0)] * len(ss)
    elif jobs == 1 and not gonly:   # one renderer at a time: Chromium first
        chrome()
        gres = [galley(u, os.path.join(out, n)) for _, u, n in ss]
    else:
        with ThreadPoolExecutor(1) as cx, ThreadPoolExecutor(max(1, jobs - (0 if gonly else 1))) as ex:
            cf = None if gonly else cx.submit(chrome)
            gres = list(ex.map(lambda s: galley(s[1], os.path.join(out, s[2])), ss))
            if cf:
                cf.result()
    rows = []
    for (kind, url, n), (code, secs) in zip(ss, gres):
        d = os.path.join(out, n)
        gs, hc, hg = score(os.path.join(d, "c.png"), os.path.join(d, "g.png"))
        js, _, hj = score(os.path.join(d, "c.png"), os.path.join(d, "j.png"))
        rows.append((kind, url, n, gs, js, hg, hc, hj, code, secs, blocked(d)))
    with open(os.path.join(out, "scores.tsv"), "w") as f:
        f.write("kind\turl\tname\tgalley\tjs\th_galley\th_chrome\th_js\texit\tseconds\tblocked\n")
        for r in rows:
            f.write("\t".join("-" if v is None else ("%.1f" % v if isinstance(v, float) else str(v)) for v in r) + "\n")
    rows.sort(key=lambda r: -1 if r[3] is None else r[3])
    for r in rows:
        print("%-9s %-55s galley %5s  js %5s  h %s/%s  exit %s %.0fs%s" % (
            r[0], r[1][:55], "-" if r[3] is None else "%.1f" % r[3], "-" if r[4] is None else "%.1f" % r[4],
            r[5], r[6], r[8], r[9], "  [%s]" % r[10] if r[10] else ""))
    ok = [r for r in rows if r[3] is not None and not r[10]]
    if ok:
        print("sites %d, blocked or failed %d, compared %d: galley >= 90: %d, >= 75: %d, mean %.1f" % (
            len(rows), len(rows) - len(ok), len(ok), sum(r[3] >= 90 for r in ok), sum(r[3] >= 75 for r in ok),
            sum(r[3] for r in ok) / len(ok)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
