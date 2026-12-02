#!/bin/sh
# Build the fuzz targets and run them for a while, in the background-safe
# way core-customs needs: niced, memory capped, a few workers each.
#
#     fuzz/run.sh SECONDS [WORKERS]
#
# Corpora and logs go in .work/fuzz/<target>/; crashes in .work/fuzz/crashes.
cd "$(dirname "$0")/.." || exit 1
secs=${1:-3600}
workers=${2:-3}
out=.work/fuzz
mkdir -p $out/crashes
for t in html css page; do
    clang -std=c99 -g -O1 -fsanitize=fuzzer,address,undefined -o $out/fuzz_$t fuzz/fuzz_$t.c || exit 1
done
# seeds
mkdir -p $out/html $out/css $out/page
for f in tests/layout/*/*.html; do
    k=$(echo "$f" | md5sum | cut -c1-12)
    cp "$f" $out/html/$k
    (printf '1'; cat "$f"; printf '\0'; cat tests/layout/ahem.css) > $out/page/$k
done
cp vendor/css-parsing-tests/*.json $out/css/
grep -h -o '"[^"]*"' vendor/html5lib-tests/tokenizer/*.test | head -2000 | split -l 50 - $out/html/tok_
# each target runs in its own directory (libFuzzer writes fuzz-N.log
# files to the current directory); corpora grow in $out/<target>
[ -d fuzz/corpus ] && for t in html css page; do [ -d fuzz/corpus/$t ] && cp fuzz/corpus/$t/* $out/$t/ 2>/dev/null; done
for t in html css page; do
    mkdir -p $out/run-$t
    (cd $out/run-$t && nice -n 19 ../fuzz_$t -max_total_time=$secs -timeout=20 -rss_limit_mb=2048 \
        -max_len=65536 -jobs=$workers -workers=$workers -artifact_prefix=../crashes/$t- \
        ../$t > ../$t.log 2>&1) &
done
wait
ls $out/crashes
