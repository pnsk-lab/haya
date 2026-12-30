#!/bin/sh
# Compile in both PIC and non-PIC modes, then exercise both linkers.
set -eu
ulimit -c 0
HAYA=${HAYA:-./haya}
CC=${CC:-cc}
out=build/elfobj
mkdir -p "$out"

"$HAYA" -c tests/elfobj/consumer.c -o "$out/consumer.o"
"$HAYA" -c tests/elfobj/consumer.c -o "$out/repeat.o"
cmp "$out/consumer.o" "$out/repeat.o"
for flag in -fPIC -fno-pie; do
    "$CC" -std=c11 -O2 -g "$flag" -fcommon -ffunction-sections -fdata-sections \
        -c tests/elfobj/provider.c -o "$out/provider.o"
    "$CC" -no-pie "$out/consumer.o" "$out/provider.o" -o "$out/host"
    "$HAYA" "$out/consumer.o" "$out/provider.o" -o "$out/native"
    timeout 5 "$out/host"
    timeout 5 "$out/native"
done
python3 tests/elfobj/check.py "$HAYA" "$out"
