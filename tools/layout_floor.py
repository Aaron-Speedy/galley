#!/usr/bin/env python3
"""layout_floor.py CMP FLOOR: fail when any area's page or element
agreement (from layout_compare.py's table) falls below the recorded
floor. FLOOR lines: "<area> <pages-passed> <elements-passed>"."""
import sys
got = {}
for line in open(sys.argv[1]):
    f = line.split()
    if len(f) >= 5 and '/' in f[2] and '/' in f[4]:
        got[f[0]] = (int(f[2].split('/')[0]), int(f[4].split('/')[0]))
bad = 0
for line in open(sys.argv[2]):
    f = line.split()
    if len(f) != 3 or f[0].startswith('#'):
        continue
    a, p, e = f[0], int(f[1]), int(f[2])
    g = got.get(a)
    if not g or g[0] < p or g[1] < e:
        print(f"layout floor: {a} has {g} (pages, elements), floor ({p}, {e})")
        bad = 1
sys.exit(bad)
