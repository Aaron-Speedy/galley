#!/usr/bin/env python3
"""Hostile pages for worst-case timing: hostile.py KIND N > page.html"""
import sys
k, n = sys.argv[1], int(sys.argv[2])
if k == "deep":        # deep nesting
    print("<div>" * n + "x" + "</div>" * n)
elif k == "deepstyle":   # deep nesting with descendant selectors
    print("<style>div div div div p{color:red} div > div + div ~ div{margin:1px}</style>" + "<div>" * n + "<p>x</p>" + "</div>" * n)
elif k == "has":       # :has() on every element of a deep tree
    print("<style>div:has(p){color:red} :has(.zz) {margin:1px}</style>" + "<div>" * n + "<p>x</p>" + "</div>" * n)
elif k == "hasflat":   # :has() over wide siblings
    print("<style>div:has(~ p){color:red}</style><body>" + "<div></div>" * n + "<p>x</p>")
elif k == "nthof":     # nth-child(of S) over many siblings
    print("<style>li:nth-child(2n of .x){color:red} li:nth-last-child(3 of :not(.y)){margin:1px}</style><ul>" + "<li class=x>a" * n + "</ul>")
elif k == "siblings":  # sibling combinators
    print("<style>p ~ p ~ p ~ p{color:red} p + p + p{margin:1px}</style>" + "<p>x</p>" * n)
elif k == "vars":      # var() fan-out
    s = "--v0: x;" + "".join(f"--v{i}: var(--v{i-1}) var(--v{i-1});" for i in range(1, n))
    print(f"<style>:root{{{s}}} p{{content: var(--v{n-1})}}</style><p>x")
elif k == "inlines":   # many inline boxes on long lines
    print("<p>" + "<span>a b </span>" * n + "</p>")
elif k == "floats":    # many floats
    print("<style>.f{float:left;width:10px;height:10px}</style>" + "<div class=f></div>x " * n)
elif k == "grid":      # big grid
    print("<style>.g{display:grid;grid-template-columns:repeat(auto-fill, minmax(10px, 1fr));grid-auto-flow:dense}</style><div class=g>" + "".join(f"<div style='grid-column:span {i%7+1}'>x</div>" for i in range(n)) + "</div>")
elif k == "flexnest":  # nested flex (relayouts)
    print("<style>div{display:flex;flex-direction:column}</style>" + "<div>" * n + "x" + "</div>" * n)
elif k == "table":     # big table with spans
    print("<table>" + "".join("<tr>" + "".join(f"<td colspan={(i*j)%3+1} rowspan={(i+j)%2+1}>x</td>" for j in range(20)) + "</tr>" for i in range(n)) + "</table>")
