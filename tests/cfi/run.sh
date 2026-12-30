#!/bin/sh
# The host unwinder must recover every return address and saved GP register.
set -eu
ulimit -c 0
export LC_ALL=C
CC=${CC:-cc}
HAYA=${HAYA:-./haya}
src=tests/cfi
out=build/cfi
mkdir -p "$out"

"$CC" -O2 -fasynchronous-unwind-tables -c "$src/probe.c" -o "$out/probe.o"
for opt in -O0 -O2; do
    "$HAYA" "$opt" -S -fno-unwind-tables -fasynchronous-unwind-tables \
        "$src/frames.c" -o "$out/on.s"
    "$HAYA" "$opt" -S -funwind-tables -fno-asynchronous-unwind-tables \
        "$src/frames.c" -o "$out/off.s"
    sed '/^[[:space:]]*\.cfi_/d' "$out/on.s" > "$out/plain.s"
    cmp "$out/plain.s" "$out/off.s"
    "$CC" -c "$out/on.s" -o "$out/frames.o"
    readelf -wf "$out/frames.o" > "$out/frames.txt"
    test "$(grep -c ' FDE ' "$out/frames.txt")" -eq 7
    grep -q 'DW_CFA_def_cfa_expression' "$out/frames.txt"
    grep -q 'DW_CFA_expression: r15 ' "$out/frames.txt"
    grep -q 'DW_CFA_restore: r15 ' "$out/frames.txt"
    "$CC" -no-pie "$out/frames.o" "$out/probe.o" -o "$out/probe"
    timeout 5 "$out/probe"
    "$HAYA" "$opt" -S -fasynchronous-unwind-tables "$src/flow.c" -o "$out/flow.s"
    "$CC" -c "$out/flow.s" -o "$out/flow.o"
    readelf -wf "$out/flow.o" > "$out/flow.txt"
    test "$(grep -c ' FDE ' "$out/flow.txt")" -eq 4
    # Only escape() needs a return instruction.
    test "$(grep -c '^[[:space:]]*ret' "$out/flow.s")" -eq 1
    "$HAYA" "$opt" -DRUN -static "$src/flow.c" -o "$out/flow"
    timeout 5 "$out/flow"
done
for flags in "" "-g"; do
    "$HAYA" -O2 $flags -c "$src/spans.c" -o "$out/spans.o"
    if nm -u "$out/spans.o" | grep -q must_disappear; then exit 1; fi
    "$HAYA" -static "$out/spans.o" -o "$out/spans"
    timeout 5 "$out/spans"
done
"$HAYA" -O2 -S -DTEXT -fasynchronous-unwind-tables "$src/spans.c" -o "$out/spans.s"
"$CC" -no-pie "$out/spans.s" -o "$out/spans"
timeout 5 "$out/spans"
echo 'GNU CFI passed. Unwound ordinary, realigned and VLA frames with live register checks.'
