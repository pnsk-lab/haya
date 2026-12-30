#!/bin/sh
# Generate the oracle once. Native code and GNU assembly must agree with it.
set -eu
ulimit -c 0
export LC_ALL=C
CC=${CC:-cc}
HAYA=${HAYA:-./haya}
src=tests/wide/arithmetic.c
d=build/wide
mkdir -p "$d"

compare() {
    timeout 10 "$d/$1" >"$d/$1.out"
    diff -u "$d/reference.out" "$d/$1.out"
}

"$CC" -std=gnu11 -O2 "$src" -o "$d/reference"
timeout 10 "$d/reference" >"$d/reference.out"
for level in -O0 -O2; do
    "$HAYA" -std=gnu11 "$level" -c "$src" -o "$d/test.o"
    "$HAYA" "$d/test.o" -o "$d/native$level"
    compare "native$level"
    "$HAYA" -static "$d/test.o" -o "$d/static$level"
    compare "static$level"
    "$HAYA" -std=gnu11 "$level" -S "$src" -o "$d/test.s"
    "$CC" -no-pie "$d/test.s" -o "$d/asm$level"
    compare "asm$level"
done
echo 'GNU __int128 arithmetic, updates, conversions and assembly checks passed'
