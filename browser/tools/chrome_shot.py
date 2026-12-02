#!/usr/bin/env python3
# Unlicense (public domain): see LICENSE in the repository root
"""chrome_shot.py: headless Chromium screenshots, for comparison with
galley-browser --shot.

Usage:
    browser/tools/chrome_shot.py [--size WxH] [--full] [--js] URL OUT.png [URL OUT.png ...]

Chromium runs headless over the DevTools protocol (tools/chrome_rects.py's
Browser: a pipe, a throwaway profile of its own under .work/, never a
window), with
scripts disabled, since Galley runs none, so both see the same document;
device scale factor 1. --js runs scripts, to tell no-JS differences
from Galley bugs. Local paths become file:// URLs. The shot is taken
after the load event and a short settle for late images.
"""
import base64, os, shutil, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import chrome_rects  # noqa: E402


def shoot(b, url, out, w, h, full, js=False):
    t = b.send("Target.createTarget", {"url": "about:blank"})
    tid = t["targetId"]
    try:
        s = b.send("Target.attachToTarget", {"targetId": tid, "flatten": True})["sessionId"]
        b.send("Emulation.setDeviceMetricsOverride",
               {"width": w, "height": h, "deviceScaleFactor": 1, "mobile": False}, s)
        b.send("Emulation.setScriptExecutionDisabled", {"value": not js}, s)
        b.send("Page.enable", None, s)
        b.send("Page.navigate", {"url": url}, s)
        try:
            b.wait_event(s, "Page.loadEventFired", timeout=45)
        except RuntimeError:
            pass
        time.sleep(1.0)
        params = {"format": "png"}
        if full:
            m = b.send("Page.getLayoutMetrics", None, s)
            ch = m.get("cssContentSize", m.get("contentSize"))
            params["clip"] = {"x": 0, "y": 0, "width": w, "height": min(16384, ch["height"]), "scale": 1}
            params["captureBeyondViewport"] = True
        r = b.send("Page.captureScreenshot", params, s)
        with open(out, "wb") as f:
            f.write(base64.b64decode(r["data"]))
        # the document as Chromium has it, to tell a site's block or
        # challenge page from the real one
        try:
            root = b.send("DOM.getDocument", {"depth": 0}, s)["root"]["nodeId"]
            html = b.send("DOM.getOuterHTML", {"nodeId": root}, s)["outerHTML"]
            with open(os.path.splitext(out)[0] + ".html", "w") as f:
                f.write(html)
        except Exception:
            pass
    finally:
        b.send("Target.closeTarget", {"targetId": tid})


def main():
    args = sys.argv[1:]
    w, h, full, js = 1024, 768, False, False
    pairs = []
    while args:
        a = args.pop(0)
        if a == "--size":
            w, h = (int(v) for v in args.pop(0).split("x"))
        elif a == "--full":
            full = True
        elif a == "--js":
            js = True
        else:
            pairs.append((a, args.pop(0)))
    if not pairs:
        print(__doc__)
        return 2
    # a profile of our own, so that several shooters (and chrome_rects)
    # can run at once
    root = chrome_rects.REPO
    own = os.path.join(root, ".work", "chrome-shot-%d" % os.getpid())
    chrome_rects.REPO = own
    os.makedirs(os.path.join(own, ".work"), exist_ok=True)
    b = chrome_rects.Browser()
    try:
        for url, out in pairs:
            if "://" not in url and not url.startswith(("data:", "about:")):
                url = "file://" + os.path.abspath(url)
            try:
                shoot(b, url, out, w, h, full, js)
            except Exception as e:
                print("chrome_shot: %s: %s" % (url, e), file=sys.stderr)
    finally:
        b.close()
        shutil.rmtree(own, ignore_errors=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
