#!/bin/sh
set -eu
ulimit -c 0
export LC_ALL=C
CC=${CC:-cc}
HAYA=${HAYA:-./haya}
src=tests/sibling
out=build/sibling
mkdir -p "$out"
enable=-foptimize-sibling-calls
disable=-fno-optimize-sibling-calls

"$CC" -O2 -c "$src/peer.c" -o "$out/peer.o"
for frame in -fomit-frame-pointer -fno-omit-frame-pointer; do
    "$HAYA" -O2 "$frame" "$enable" -g -c "$src/wrappers.c" -o "$out/native.o"
    "$HAYA" -O2 "$frame" "$disable" "$enable" -fpic -S -fasynchronous-unwind-tables \
        "$src/wrappers.c" -o "$out/on.s"
    "$CC" -c "$out/on.s" -o "$out/listing.o"
    readelf -wf "$out/listing.o" >"$out/cfi"
    test "$(grep -c ' FDE ' "$out/cfi")" -eq 14
    for func in forward shuffle offset read_marker record iterate; do
        sed -n "/^$func:/,/\.size $func,/p" "$out/on.s" | grep -q '[[:space:]]jmp '
    done
    for func in stack_arg escape truncate_result var_target var_source ms_target ms_source; do
        sed -n "/^$func:/,/\.size $func,/p" "$out/on.s" | grep -q '[[:space:]]call '
    done
    for obj in native listing; do
        "$CC" -no-pie "$out/peer.o" "$out/$obj.o" -o "$out/check"
        # An unoptimized recursive call would overflow even the default stack.
        (ulimit -s 512; timeout 5 "$out/check")
    done
    "$HAYA" -static "$out/native.o" "$src/peer.c" -o "$out/check"
    (ulimit -s 512; timeout 5 "$out/check")
done

for mode in -O0 "$disable"; do
    "$HAYA" -O2 "$enable" "$mode" -S "$src/wrappers.c" -o "$out/off.s"
    sed -n '/^forward:/,/\.size forward,/p' "$out/off.s" | grep -q 'call seven'
done
runner=${QEMU_I386:-$(command -v qemu-i386 || true)}
for regs in 0 3; do
    "$HAYA" -O2 "$enable" -m32 -fpic -fno-omit-frame-pointer -mregparm="$regs" \
        -S "$src/local.c" -o "$out/local.s"
    grep -q 'jmp calc' "$out/local.s"
    as --32 -o "$out/local.o" "$out/local.s"
    ld -m elf_i386 -pie --no-dynamic-linker -z text -o "$out/local" "$out/local.o"
    if [ -n "$runner" ]; then timeout 5 "$runner" "$out/local"; fi
    "$HAYA" -O2 "$enable" -m16 -DCODE16 -mregparm="$regs" -S "$src/local.c" -o "$out/real.s"
    grep -q 'jmp calc' "$out/real.s"
    as --32 -o "$out/real.o" "$out/real.s"
done
echo 'Direct x86 sibling calls, tail recursion and ABI fallback checks passed.'
