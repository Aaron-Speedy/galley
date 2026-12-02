#!/bin/sh
# Galley's test runner: builds galley.h and every test program, and runs
# them across the matrix a release needs.
#
#     tests/run.sh          everything (a few minutes)
#     tests/run.sh quick    gcc -O2 only, no sanitizers, no fuzz replay
#
# The matrix:
#   - compilers gcc, clang and avcc (avcc with -DGALLEY_SETJMP), each at
#     -O0 and -O2, with -Wall -Wextra -pedantic -Werror as C99;
#   - clang with AddressSanitizer and UndefinedBehaviorSanitizer;
#   - ThreadSanitizer for the threads test;
#   - the header included from C++ (declarations; the implementation is
#     compiled as C);
#   - the layout comparison with Chromium, against a recorded floor;
#   - the fuzz corpora replayed under the sanitizers;
#   - the browser's own tests (browser/run_tests.sh), when present.
# Exit status 0 only when everything passes.
cd "$(dirname "$0")/.." || exit 1
mode=${1:-full}
tools/build.sh || exit 1
out=.work/tests
mkdir -p $out
status=0
fail() { echo "FAIL: $*"; status=1; }

WARN="-std=c99 -Wall -Wextra -pedantic -Werror"
LIBS="-lm -lpthread"

# name: test program; args: how to run it
tests="html5lib:vendor/html5lib-tests css:vendor/css-parsing-tests style: ext: threads:"

runone() {   # binary name args...
    bin=$1; shift
    name=$1; shift
    args=$(echo "$*" | tr '_' ' ')
    case $name in
    threads) args="-n 4 $(ls tests/layout/block/*.html tests/layout/flex/*.html tests/layout/grid/*.html tests/layout/table/*.html)";;
    esac
    if ! ./$bin $args > $bin.out 2>&1; then
        fail "$bin"; tail -n 20 $bin.out
    else
        printf '%-28s %s\n' "$bin" "$(tail -n 1 $bin.out)"
    fi
}

# The implementation is compiled once per configuration; the test
# programs use only the public API and link against it.
printf '#define GALLEY_IMPLEMENTATION\n#define GALLEY_HOSTED\n#include "../../galley.h"\n' > $out/impl.c
impl() {     # compiler tag flags: builds $out/impl-$tag.o
    if ! nice $1 $3 -c -o $out/impl-$2.o $out/impl.c > $out/impl-$2.log 2>&1; then
        fail "build the implementation with $2"; head -n 20 $out/impl-$2.log; return 1
    fi
}
build() {    # compiler tag flags name: sets $bin; returns nonzero on failure
    cc=$1; tag=$2; flags=$3; name=$4
    bin=$out/$name-$tag
    if ! nice $cc $flags -DGALLEY_NO_IMPL -o $bin tests/$name.c $out/impl-$tag.o $LIBS > $bin.log 2>&1; then
        fail "build $name with $tag"; head -n 20 $bin.log; return 1
    fi
    return 0
}

if [ "$mode" = quick ]; then
    configs="gcc:gcc-O2:-O2"
else
    configs="gcc:gcc-O0:-O0 gcc:gcc-O2:-O2 clang:clang-O0:-O0 clang:clang-O2:-O2"
    command -v avcc > /dev/null && configs="$configs avcc:avcc-O0:-O0 avcc:avcc-O2:-O2"
fi

for cfg in $configs; do
    cc=${cfg%%:*}; rest=${cfg#*:}; tag=${rest%%:*}; opt=${rest#*:}
    flags="$WARN $opt -g"
    [ "$cc" = avcc ] && flags="-std=c99 $opt -DGALLEY_SETJMP"
    echo "== $tag"
    impl $cc $tag "$flags" || continue
    for t in $tests; do
        name=${t%%:*}
        build $cc $tag "$flags" $name || continue
        runone $bin $name ${t#*:}
    done
done

if [ "$mode" != quick ]; then
    echo "== clang ASan+UBSan"
    san="-std=c99 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined"
    impl clang san "$san"
    for t in $tests; do
        name=${t%%:*}
        build clang san "$san" $name || continue
        runone $bin $name ${t#*:}
    done
    echo "== clang TSan"
    impl clang tsan "-std=c99 -O1 -g -fsanitize=thread"
    if build clang tsan "-std=c99 -O1 -g -fsanitize=thread" threads; then
        TSAN_OPTIONS=halt_on_error=1 runone $bin threads
    fi
fi

echo "== C++"
if nice gcc -std=c99 -O1 -c -o $out/impl.o $out/impl.c > $out/cxx.log 2>&1 &&
   nice g++ -std=c++11 -Wall -Wextra -pedantic -Werror -O1 -DGALLEY_HOSTED -o $out/cxx tests/cxx.cpp $out/impl.o $LIBS >> $out/cxx.log 2>&1; then
    $out/cxx || fail "C++ use"
    echo "C++ use of the header: ok"
else
    fail "C++ build"; head -n 20 $out/cxx.log
fi

echo "== layout against Chromium"
if nice gcc -std=c99 -O2 -o $out/layout tests/layout.c $LIBS > $out/layout.log 2>&1; then
    $out/layout tests/layout > $out/layout.out
    python3 tools/layout_compare.py $out/layout.out > $out/layout.cmp
    sed -n '1,15p' $out/layout.cmp
    python3 tools/layout_floor.py $out/layout.cmp tests/layout/floor.txt || fail "layout agreement below the floor"
else
    fail "build layout"
fi

if [ "$mode" != quick ] && [ -d fuzz/corpus ]; then
    echo "== fuzz corpora (replay)"
    for t in html css page; do
        [ -d fuzz/corpus/$t ] || continue
        if nice clang -std=c99 -g -O1 -fsanitize=fuzzer,address,undefined -o $out/fuzz_$t fuzz/fuzz_$t.c > $out/fuzz_$t.log 2>&1; then
            if $out/fuzz_$t -runs=0 fuzz/corpus/$t > $out/fuzz_$t.out 2>&1; then
                echo "fuzz_$t: $(ls fuzz/corpus/$t | wc -l) inputs, no findings"
            else
                fail "fuzz_$t replay"; tail -n 20 $out/fuzz_$t.out
            fi
        else
            fail "build fuzz_$t"
        fi
    done
fi

if [ -x browser/run_tests.sh ]; then
    echo "== browser"
    browser/run_tests.sh || fail "browser tests"
fi

[ $status = 0 ] && echo "ALL PASS" || echo "SOME FAILED"
exit $status
