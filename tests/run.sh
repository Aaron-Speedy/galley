#!/bin/sh
# Build galley.h and run every test program, plain and under ASan+UBSan.
# Add a test program by adding one line to the list below:
#     name  arguments
cd "$(dirname "$0")/.." || exit 1
tools/build.sh || exit 1
mkdir -p .work/tests
CFLAGS="-std=c99 -Wall -Wextra -O2 -g"
SAN="-std=c99 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined"
status=0
run() {
    name=$1; shift
    nice gcc $CFLAGS -o .work/tests/$name tests/$name.c -lpthread -lm 2>.work/tests/$name.log ||
        { echo "BUILD FAIL $name"; cat .work/tests/$name.log; status=1; return; }
    nice clang $SAN -o .work/tests/$name-san tests/$name.c -lpthread -lm 2>>.work/tests/$name.log ||
        { echo "BUILD FAIL $name (sanitizers)"; status=1; return; }
    echo "== $name"
    .work/tests/$name "$@" | tail -n 2 || status=1
    echo "== $name (asan+ubsan)"
    .work/tests/$name-san "$@" > .work/tests/$name-san.out 2>&1 || {
        echo "FAIL under sanitizers"; tail -n 30 .work/tests/$name-san.out; status=1; }
    tail -n 2 .work/tests/$name-san.out
}
# --- test programs ---
run html5lib vendor/html5lib-tests
run css vendor/css-parsing-tests
run style
run ext
run threads -n 4 tests/layout/block/*.html tests/layout/flex/*.html tests/layout/grid/*.html tests/layout/table/*.html
# ---------------------
exit $status
