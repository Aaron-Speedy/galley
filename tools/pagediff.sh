#!/bin/sh
# Compare galley and Chromium on pages: tools/pagediff.sh block/foo [...]
cd "$(dirname "$0")/.." || exit 1
for p in "$@"; do
    .work/layout tests/layout/$p.html > .work/one.out
    echo "== $p"; sed -n '/<body/,$p' tests/layout/$p.html | head -30
    python3 tools/layout_compare.py --worst 12 .work/one.out | sed -n '/worst/,$p'
    grep '^T' .work/one.out | head -8
    python3 -c "
import json,sys
d=json.load(open('tests/layout/expected/$p.json'))
for t in d['texts'][:8]: print('chrome T', t['p'], t['rects'])"
done
