#!/bin/sh
# Record performance: times on deterministic generated inputs, appended
# with the commit to bench/history.tsv, so regressions show.
#
#     bench/perf.sh [THREADS]
cd "$(dirname "$0")/.." || exit 1
threads=${1:-8}
mkdir -p .work/perf
python3 bench/genpage.py 2000 > .work/perf/page.html
python3 - <<'PY'
import re
h = open('.work/perf/page.html').read()
css = re.search(r'<style>(.*?)</style>', h, re.S).group(1)
open('.work/perf/sheet.css', 'w').write(css * 10)
PY
nice gcc -std=c99 -O2 -o .work/perf/perf bench/perf.c -lm -lpthread || exit 1
res=$(.work/perf/perf .work/perf/page.html .work/perf/sheet.css 5 $threads) || exit 1
echo "$res"
commit=$(git rev-parse --short HEAD)
line="$(date -u +%Y-%m-%dT%H:%MZ)\t$commit\t$(nproc)cpu"
for v in $(echo "$res" | awk '{print $2}'); do line="$line\t$v"; done
[ -f bench/history.tsv ] || printf 'date\tcommit\tcpus\tparse_ms\tsheet_ms\tstyle_ms\tlayout_ms\tstyle_Nt_ms\tlayout_Nt_ms\n' > bench/history.tsv
printf "$line\n" >> bench/history.tsv
tail -n 3 bench/history.tsv
