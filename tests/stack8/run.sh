#!/bin/sh
set -eu
ulimit -c 0
CC=${CC:-cc}
HAYA=${HAYA:-./haya}
src=tests/stack8
out=build/stack8
mkdir -p "$out"
"$CC" -c "$src/probe.S" -o "$out/probe.o"
for flags in -mgeneral-regs-only -DWITH_FP; do
    for mode in -O0 -O2; do
        set -- -ffreestanding -mno-red-zone -mpreferred-stack-boundary=3 "$mode" "$flags" "$src/stack.c"
        "$HAYA" "$@" -c -o "$out/native.o"
        "$HAYA" "$@" -S -fasynchronous-unwind-tables -o "$out/stack.s"
        "$CC" -c "$out/stack.s" -o "$out/listing.o"
        for obj in native listing; do
            "$HAYA" -nostdlib "$out/probe.o" "$out/$obj.o" -o "$out/check"
            timeout 5 "$out/check"
        done
    done
done

# One fixed word and one outgoing word must require just eight bytes each.
for fn in frame outgoing; do
    sed -n "/^$fn:/,/\.size $fn,/p" "$out/stack.s" | grep -Fq 'subq $8, %rsp'
done
"$HAYA" "$@" -mpreferred-stack-boundary=4 -S -o "$out/default.s"
sed -n '/^frame:/,/\.size frame,/p' "$out/default.s" | grep -Fq 'subq $16, %rsp'
if "$HAYA" "$@" -m16 -fsyntax-only >"$out/error" 2>&1; then
    echo '8-byte stack option unexpectedly accepted for real mode' >&2
    exit 1
fi
grep -q 'requires -m32 or -m64' "$out/error"
# Kbuild also passes the 8-byte boundary to 32-bit compatibility vDSOs.
runner=${QEMU_I386:-$(command -v qemu-i386 || true)}
as --32 "$src/probe32.s" -o "$out/probe32.o"
for mode in -O0 -O2; do
    "$HAYA" -m32 -msoft-float -mpreferred-stack-boundary=3 -fpic "$mode" -S \
        "$src/stack32.c" -o "$out/stack32.s"
    as --32 "$out/stack32.s" -o "$out/stack32.o"
    ld -m elf_i386 -pie --no-dynamic-linker -z text "$out/probe32.o" "$out/stack32.o" -o "$out/check32"
    if [ -n "$runner" ]; then timeout 5 "$runner" "$out/check32"; fi
done
echo '8-byte x86 stacks, realignment, varargs and MS calls passed.'
