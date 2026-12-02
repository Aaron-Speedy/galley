#!/usr/bin/env python3
"""Generate a large, varied HTML page for benchmarks and thread tests.

    genpage.py N > page.html     (N sections, about 40 elements each)
"""
import random, sys
n = int(sys.argv[1]) if len(sys.argv) > 1 else 1000
r = random.Random(7)
words = "lorem ipsum dolor sit amet consectetur adipiscing elit sed do eiusmod tempor incididunt ut labore et dolore magna aliqua".split()
def text(k): return " ".join(r.choice(words) for _ in range(k))
css = []
for i in range(200):
    css.append(f".c{i} {{ margin: {i%7}px {i%5}px; padding: {i%3}px; color: hsl({i*7%360} 50% 40%); }}")
    css.append(f"section:nth-child({i%11+1}n) .c{i} > p {{ line-height: {1 + (i%5)/10}; }}")
    css.append(f"#s{i} .item:hover, #s{i} li:is(.a, .b) span {{ font-weight: bold; }}")
css.append(":root { --gap: 4px; --w: 30% } .grid { display: grid; grid-template-columns: repeat(3, 1fr); gap: var(--gap) }")
css.append(".flex { display: flex; flex-wrap: wrap; gap: calc(var(--gap) * 2) } .flex > div { flex: 1 1 var(--w) }")
css.append("table { border-collapse: collapse } td { border: 1px solid; padding: 2px }")
css.append("@media (min-width: 600px) { .side { float: right; width: 25% } }")
out = ["<!doctype html><html><head><title>bench</title><style>", "\n".join(css), "</style></head><body>"]
for s in range(n):
    c = f"c{r.randrange(200)}"
    out.append(f"<section id=s{s} class='{c} item'><h2>{text(4)}</h2>")
    out.append(f"<div class=side>{text(8)}</div>")
    out.append(f"<p>{text(30)} <a href='#'>{text(2)}</a> <b>{text(3)}</b> <em>{text(2)}</em> {text(20)}</p>")
    out.append("<ul>" + "".join(f"<li class={'a' if i%2 else 'b'}><span>{text(3)}</span></li>" for i in range(5)) + "</ul>")
    out.append("<div class=grid>" + "".join(f"<div>{text(4)}</div>" for i in range(6)) + "</div>")
    out.append("<div class=flex>" + "".join(f"<div>{text(5)}</div>" for i in range(4)) + "</div>")
    if s % 5 == 0:
        out.append("<table>" + "".join("<tr>" + "".join(f"<td>{text(2)}</td>" for j in range(3)) + "</tr>" for i in range(3)) + "</table>")
    out.append("</section>")
out.append("</body></html>")
print("\n".join(out))
