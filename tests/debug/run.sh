#!/bin/sh
# Resolve real instruction addresses after direct, partial and host linking.
set -eu
ulimit -c 0
export LC_ALL=C
CC=${CC:-cc}
HAYA=${HAYA:-./haya}
src=tests/debug
out=build/debug
mkdir -p "$out"

check() {
    timeout 5 "$1"
    python3 "$src/check.py" "$1"
}

for opt in -O0 -O2; do
    "$HAYA" -g0 -g "$opt" "$src/main.c" "$src/compute.c" -o "$out/direct"
    check "$out/direct"
    "$HAYA" -g "$opt" -static "$src/main.c" "$src/compute.c" -o "$out/static"
    check "$out/static"
done

both_linkers() {
    "$HAYA" "$@" -o "$out/haya"
    check "$out/haya"
    "$CC" -no-pie "$@" -o "$out/cc"
    check "$out/cc"
}

for unit in main compute; do
    "$HAYA" -g -c "$src/$unit.c" -o "$out/$unit.o"
    "$HAYA" -g -S "$src/$unit.c" -o "$out/$unit.s"
    "$CC" -c "$out/$unit.s" -o "$out/$unit.as.o"
done
both_linkers "$out/main.o" "$out/compute.o"
both_linkers "$out/compute.as.o" "$out/main.as.o"
"$HAYA" -r "$out/compute.o" "$out/main.o" -o "$out/merged.o"
both_linkers "$out/merged.o"
# Section-symbol offsets must survive a second partial link by GNU ld.
"$CC" -r -no-pie -nostdlib "$out/merged.o" -o "$out/again.o"
both_linkers "$out/again.o"

"$HAYA" -s "$out/merged.o" -o "$out/stripped"
"$HAYA" -g -g0 "$src/main.c" "$src/compute.c" -o "$out/plain"
for file in "$out/plain" "$out/stripped"; do
    timeout 5 "$file"
    if readelf -WS "$file" | grep -q '\.debug_'; then
        echo "unexpected debug information in $file" >&2
        exit 1
    fi
done
echo 'DWARF source lines, function names and stripping passed'
