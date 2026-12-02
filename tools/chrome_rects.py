#!/usr/bin/env python3
"""chrome_rects.py: record Chromium's layout of test pages as JSON.

Usage:
    tools/chrome_rects.py [-j N] [--out DIR] [--root DIR] PAGE_OR_DIR...

Every page (an .html file, or every .html under a directory, recursively)
is loaded in one headless Chromium (no window is ever shown), driven over
the DevTools protocol on a pipe (--remote-debugging-pipe), with a viewport
of 800x600 CSS px, device scale factor 1, and scrollbars hidden (so a
tall page keeps an 800px wide initial containing block). Up to N pages
load at once, each in its own tab.

For each page, once fonts are ready, a script records:

  elements  every element in tree order (document.querySelectorAll('*'),
            html first; an open shadow root as galley keeps it: a
            "template" with no box, then the shadow tree, then the
            host's children; an inert template's content follows the
            template, boxless, as galley keeps it): its local name, its border box from
            getBoundingClientRect (x, y, w, h in CSS px, page coordinates
            at scroll 0), or null when it generates no box (display:none,
            inside one, or display:contents: getClientRects() is empty);
            its computed display; its per-fragment client rects when it
            has more than one (inlines split across lines); and, when the
            element has data-expected-* or data-offset-* attributes (WPT's
            check-layout-th.js), those values together with Chromium's own
            offsetWidth/Height/Left/Top, the index of its offsetParent and
            that parent's clientLeft/Top, so a comparer can check them.
  texts     every text node with at least one client rect, in document
            order: the index of its parent element, and the rects of a
            Range over its contents (one per line fragment), the first 40
            characters of its data for reading the output, and whether the
            parent's font-family starts with Ahem.

The JSON goes to OUT/<path relative to ROOT, .html replaced by .json>.
ROOT defaults to tests/layout and OUT to tests/layout/expected.

The script checks that the Ahem font loaded (a span of "XXXX" at 10px
Ahem must be 40px wide) and fails loudly for any page where it did not.
Only imported WPT pages (under wpt/) may lack Ahem altogether (font_ok is
then null); tools/import_wpt.py prune drops those that show other text.

Chromium is started in its own process group and that group is killed at
exit, so no browser processes outlive the script. The profile lives in
.work/chrome-profile under the repository, never in /tmp.
"""

import argparse
import json
import os
import signal
import sys
import threading
import time

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CHROMIUM = os.environ.get("CHROMIUM", "/usr/lib/chromium/chromium")
VIEW_W, VIEW_H = 800, 600

MEASURE_JS = r"""
(async () => {
  const hasAhem = Array.from(document.fonts).some(f => /ahem/i.test(f.family));
  if (hasAhem) await document.fonts.load('10px Ahem');
  await document.fonts.ready;
  const r4 = (r) => [+r.x.toFixed(4), +r.y.toFixed(4), +r.width.toFixed(4), +r.height.toFixed(4)];
  // Font check: a probe outside the page's flow, removed again.
  const probe = document.createElement('galley-probe');
  probe.style.cssText = 'all:initial;position:absolute;left:0;top:0;font:10px Ahem;white-space:pre;line-height:normal';
  probe.textContent = 'XXXX';
  (document.body || document.documentElement).appendChild(probe);
  const pr = probe.getBoundingClientRect();
  const fontOk = !hasAhem ? null : Math.abs(pr.width - 40) < 0.01 && Math.abs(pr.height - 10) < 0.01;
  probe.remove();

  // Content of a closed <details> (all but its first <summary>) is not
  // rendered (content-visibility: hidden), but geometry queries force a
  // layout of it: treat it as having no boxes.
  const hidden = (nd) => {
    for (let e = nd; e; e = e.parentNode) {
      const d = e.parentElement;
      if (d && d.localName === 'details' && !d.hasAttribute('open') &&
          !(e.nodeType === 1 && e.localName === 'summary' && d.querySelector(':scope > summary') === e)) return true;
    }
    return false;
  };
  // Elements in tree order. A declarative shadow root (open) is walked
  // where galley keeps its <template>: a placeholder for the template, then
  // the shadow tree, then the host's light children (tests put the
  // template first in its host).
  const els = [];
  const shadowed = [];
  const index = new Map();
  const walk = (root) => {
    for (const c of root.children) {
      els.push(c);
      if (c.shadowRoot) { index.set(c.shadowRoot, els.length); els.push({template: true}); shadowed.push(c.shadowRoot); walk(c.shadowRoot); }
      walk(c);
      // an inert template's content: galley keeps it under the template
      if (c.localName === 'template' && c.content) walk(c.content);
    }
  };
  walk(document);
  els.forEach((e, i) => index.set(e, i));
  const elements = els.map((e, i) => {
    if (e.template) return {i: i, tag: 'template', box: null, display: 'none'};
    const o = {i: i, tag: e.localName};
    const rects = hidden(e) ? [] : e.getClientRects();
    if (rects.length === 0) {
      o.box = null;
    } else {
      o.box = r4(e.getBoundingClientRect());
      if (rects.length > 1) o.rects = Array.from(rects).map(r4);
    }
    o.display = getComputedStyle(e).display;
    const ex = {};
    for (const a of e.getAttributeNames()) {
      if (a.startsWith('data-expected-') || a.startsWith('data-offset-') || a === 'data-total-x' || a === 'data-total-y')
        ex[a] = e.getAttribute(a);
    }
    if (Object.keys(ex).length) {
      o.expect = ex;
      if (e instanceof HTMLElement) {
        const op = e.offsetParent;
        o.chrome_offset = {
          width: e.offsetWidth, height: e.offsetHeight,
          left: e.offsetLeft, top: e.offsetTop,
          client_width: e.clientWidth, client_height: e.clientHeight,
          scroll_width: e.scrollWidth, scroll_height: e.scrollHeight,
          parent: op ? index.get(op) : null,
          parent_client_left: op ? op.clientLeft : 0,
          parent_client_top: op ? op.clientTop : 0,
        };
      }
    }
    return o;
  });

  const texts = [];
  const range = document.createRange();
  const textnodes = [];
  for (const root of [document.documentElement, ...shadowed]) {
    const tw = document.createTreeWalker(root, NodeFilter.SHOW_TEXT);
    for (let n = tw.nextNode(); n; n = tw.nextNode()) textnodes.push(n);
  }
  for (const n of textnodes) {
    // a text directly in a shadow root belongs to its template placeholder
    const p = n.parentElement || n.parentNode;
    if (!p || !index.has(p) || hidden(n)) continue;
    range.selectNodeContents(n);
    const rs = Array.from(range.getClientRects());
    if (!rs.length) continue;
    texts.push({p: index.get(p), rects: rs.map(r4), text: n.data.slice(0, 40),
                 ahem: /^\s*["']?ahem\b/i.test(getComputedStyle(p.host || p).fontFamily)});
  }
  return JSON.stringify({
    viewport: [innerWidth, innerHeight],
    client_width: document.documentElement.clientWidth,
    font_ok: fontOk, probe: r4(pr),
    elements: elements, texts: texts,
  });
})()
"""


class Browser:
    """One Chromium driven over --remote-debugging-pipe (fd 3 in, fd 4 out;
    messages are JSON terminated by NUL)."""

    def __init__(self):
        profile = os.path.join(REPO, ".work", "chrome-profile")
        os.makedirs(profile, exist_ok=True)
        to_chrome_r, self.to_chrome_w = os.pipe()
        self.from_chrome_r, from_chrome_w = os.pipe()

        args = [CHROMIUM, "--headless=new", "--remote-debugging-pipe",
                "--user-data-dir=" + profile, "--no-first-run",
                "--no-default-browser-check", "--disable-gpu",
                "--hide-scrollbars", "--allow-file-access-from-files",
                "--disable-extensions", "--disable-background-networking",
                "--disable-renderer-backgrounding", "--mute-audio",
                "--force-device-scale-factor=1",
                "--window-size=%d,%d" % (VIEW_W, VIEW_H), "about:blank"]
        null = os.open(os.devnull, os.O_RDWR)
        log = os.open(os.path.join(REPO, ".work", "chrome-stderr.log"),
                      os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o644)
        acts = [(os.POSIX_SPAWN_DUP2, null, 0), (os.POSIX_SPAWN_DUP2, null, 1),
                (os.POSIX_SPAWN_DUP2, log, 2),
                (os.POSIX_SPAWN_DUP2, to_chrome_r, 3),
                (os.POSIX_SPAWN_DUP2, from_chrome_w, 4)]
        # setsid: the browser and its children form our own process group.
        self.pid = os.posix_spawn(CHROMIUM, args, dict(os.environ),
                                  file_actions=acts, setsid=True)
        os.close(null)
        os.close(log)
        os.close(to_chrome_r)
        os.close(from_chrome_w)
        self.lock = threading.Lock()
        self.next_id = 1
        self.waiters = {}      # id -> [event, result]
        self.events = {}       # sessionId -> list of (method, params)
        self.event_cv = threading.Condition()
        self.reader = threading.Thread(target=self._read, daemon=True)
        self.reader.start()

    def _read(self):
        buf = b""
        while True:
            try:
                chunk = os.read(self.from_chrome_r, 1 << 16)
            except OSError:
                break
            if not chunk:
                break
            buf += chunk
            while b"\0" in buf:
                msg, buf = buf.split(b"\0", 1)
                m = json.loads(msg)
                if "id" in m:
                    w = self.waiters.pop(m["id"], None)
                    if w:
                        w[1] = m
                        w[0].set()
                else:
                    with self.event_cv:
                        self.events.setdefault(m.get("sessionId"), []).append(
                            (m.get("method"), m.get("params")))
                        self.event_cv.notify_all()
        # wake everyone on exit
        for w in list(self.waiters.values()):
            w[0].set()
        with self.event_cv:
            self.event_cv.notify_all()

    def send(self, method, params=None, session=None, timeout=60):
        with self.lock:
            i = self.next_id
            self.next_id += 1
            w = [threading.Event(), None]
            self.waiters[i] = w
            m = {"id": i, "method": method, "params": params or {}}
            if session:
                m["sessionId"] = session
            os.write(self.to_chrome_w, json.dumps(m).encode() + b"\0")
        if not w[0].wait(timeout):
            raise RuntimeError("timeout waiting for " + method)
        if w[1] is None:
            raise RuntimeError("browser exited during " + method)
        if "error" in w[1]:
            raise RuntimeError("%s: %s" % (method, w[1]["error"]))
        return w[1].get("result", {})

    def wait_event(self, session, method, timeout=30):
        end = time.time() + timeout
        with self.event_cv:
            while True:
                evs = self.events.get(session, [])
                for k, (meth, params) in enumerate(evs):
                    if meth == method:
                        del evs[:k + 1]
                        return params
                left = end - time.time()
                if left <= 0:
                    raise RuntimeError("timeout waiting for " + method)
                self.event_cv.wait(left)

    def close(self):
        try:
            self.send("Browser.close", timeout=5)
        except Exception:
            pass
        end = time.time() + 5
        while time.time() < end:
            if os.waitpid(self.pid, os.WNOHANG)[0]:
                break
            time.sleep(0.05)
        # Kill only our own process group (the browser and its children).
        try:
            os.killpg(self.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        try:
            os.waitpid(self.pid, 0)
        except ChildProcessError:
            pass


def measure(b, path):
    t = b.send("Target.createTarget", {"url": "about:blank"})
    tid = t["targetId"]
    try:
        s = b.send("Target.attachToTarget", {"targetId": tid, "flatten": True})["sessionId"]
        b.send("Emulation.setDeviceMetricsOverride",
               {"width": VIEW_W, "height": VIEW_H, "deviceScaleFactor": 1,
                "mobile": False}, s)
        b.send("Page.enable", None, s)
        # Galley has no scripting: a page marked <html data-noscript> loads
        # with scripts off (canvas fallback, noscript), as the corpus does
        with open(path, errors="replace") as f:
            if "<html data-noscript" in f.read(4096):
                b.send("Emulation.setScriptExecutionDisabled", {"value": True}, s)
        b.send("Page.navigate", {"url": "file://" + os.path.abspath(path)}, s)
        b.wait_event(s, "Page.loadEventFired")
        r = b.send("Runtime.evaluate", {"expression": MEASURE_JS,
                                        "awaitPromise": True,
                                        "returnByValue": True}, s)
        if "exceptionDetails" in r:
            raise RuntimeError("script failed: %s" % r["exceptionDetails"])
        return json.loads(r["result"]["value"])
    finally:
        b.send("Target.closeTarget", {"targetId": tid})


def collect(args):
    pages = []
    for a in args:
        if os.path.isdir(a):
            for dp, dn, fn in os.walk(a):
                dn[:] = sorted(d for d in dn if d != "expected")
                for f in sorted(fn):
                    if f.endswith(".html"):
                        pages.append(os.path.join(dp, f))
        else:
            pages.append(a)
    return pages


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("paths", nargs="+")
    ap.add_argument("-j", type=int, default=8, help="pages at once")
    ap.add_argument("--root", default=os.path.join(REPO, "tests", "layout"))
    ap.add_argument("--out", default=os.path.join(REPO, "tests", "layout", "expected"))
    a = ap.parse_args()
    pages = collect(a.paths)
    root = os.path.abspath(a.root)
    b = Browser()
    failed = []
    done = 0
    lock = threading.Lock()
    todo = list(pages)

    def worker():
        nonlocal done
        while True:
            with lock:
                if not todo:
                    return
                p = todo.pop(0)
            rel = os.path.relpath(os.path.abspath(p), root)
            try:
                res = measure(b, p)
                res = {"page": rel, **res}
                if res["font_ok"] is False or (res["font_ok"] is None and not rel.startswith("wpt/")):
                    raise RuntimeError("Ahem did not load (probe %s)" % res["probe"])
                if res["viewport"] != [VIEW_W, VIEW_H] or res["client_width"] != VIEW_W:
                    raise RuntimeError("viewport %s client width %s"
                                       % (res["viewport"], res["client_width"]))
                out = os.path.join(a.out, rel[:-5] + ".json")
                os.makedirs(os.path.dirname(out), exist_ok=True)
                with open(out, "w") as f:
                    json.dump(res, f, indent=None, separators=(",", ":"))
                    f.write("\n")
            except Exception as e:
                with lock:
                    failed.append((rel, str(e)))
            with lock:
                done += 1

    try:
        ts = [threading.Thread(target=worker) for _ in range(max(1, a.j))]
        for t in ts:
            t.start()
        for t in ts:
            t.join()
    finally:
        b.close()
    print("%d pages, %d failed" % (len(pages), len(failed)))
    for rel, e in failed:
        print("FAIL %s: %s" % (rel, e), file=sys.stderr)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
