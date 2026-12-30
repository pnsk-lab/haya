#!/bin/sh
set -eu
ulimit -c 0
export LC_ALL=C
CC=${CC:-cc}
HAYA=${HAYA:-./haya}
src=tests/msabi
out=build/msabi
mkdir -p "$out"

check() {
    "$CC" -no-pie "$out/caller.$1.o" "$out/callee.$2.o" "$out/probe.o" -o "$out/check"
    if timeout 5 "$out/check"; then return; else status=$?; fi
    echo "ms_abi failed for $1 caller / $2 callee (line or status $status)" >&2
    exit 1
}

"$CC" -c "$src/probe.S" -o "$out/probe.o"
for role in caller callee; do
    set --
    if [ "$role" = caller ]; then set -- -DABI_CALLER; fi
    "$CC" -std=gnu11 -O2 -fno-pie -c "$@" "$src/interop.c" -o "$out/$role.cc.o"
    for mode in O0 O2; do
        "$HAYA" -std=gnu11 -fno-pie "-$mode" -c "$@" "$src/interop.c" -o "$out/$role.$mode.o"
        "$HAYA" -std=gnu11 -fno-pie "-$mode" -fasynchronous-unwind-tables -S "$@" \
            "$src/interop.c" -o "$out/$role.$mode.s"
        "$CC" -c "$out/$role.$mode.s" -o "$out/$role.$mode.asm.o"
    done
done

check cc cc
for mode in O0 O2 O0.asm O2.asm; do
    check cc "$mode"
    check "$mode" cc
    check "$mode" "$mode"
done
readelf -wf "$out/callee.O2.asm.o" > "$out/cfi.txt"
for reg in 4 5 23 32; do
    grep -q "DW_CFA_expression: r$reg " "$out/cfi.txt"
    grep -q "DW_CFA_restore: r$reg " "$out/cfi.txt"
done

"$HAYA" -O2 -DBYREF_VARARGS -c "$src/interop.c" -o "$out/callee.records.o"
for compiler in "$CC" "$HAYA"; do
    "$compiler" -DABI_CALLER -DBYREF_VARARGS -O2 -c "$src/interop.c" -o "$out/caller.records.o"
    check records records
done

for role in caller callee; do
    set -- -std=gnu11 -Os -ffreestanding -fPIC -mno-red-zone -mno-sse -mno-sse2 -fshort-wchar
    if [ "$role" = caller ]; then set -- "$@" -DABI_CALLER; fi
    "$CC" "$@" -c "$src/firmware.c" -o "$out/$role.fw-cc.o"
    "$HAYA" "$@" -S "$src/firmware.c" -o "$out/$role.fw.s"
    "$CC" -c "$out/$role.fw.s" -o "$out/$role.fw.o"
    if grep -Eq '%(xmm|ymm|zmm|mm)[0-9]' "$out/$role.fw.s"; then
        echo "Unexpected SIMD registers in the firmware $role" >&2
        exit 1
    fi
done
for pair in 'fw fw-cc' 'fw-cc fw' 'fw fw'; do
    set -- $pair
    "$CC" -no-pie "$out/caller.$1.o" "$out/callee.$2.o" -o "$out/fw"
    timeout 5 "$out/fw"
done

invalid() {
    printf '%s\n' "$1" > "$out/invalid.c"
    if "$HAYA" -fsyntax-only "$out/invalid.c" > "$out/error" 2>&1; then
        echo "Unexpected success for $1" >&2
        exit 1
    fi
    grep -q "$2" "$out/error"
}
invalid 'int __attribute__((ms_abi)) f(int); int f(int);' 'conflicting types'
invalid 'int __attribute__((ms_abi,sysv_abi)) f(int);' 'conflicting calling conventions'
invalid 'typedef int __attribute__((ms_abi)) M(int); typedef M __attribute__((sysv_abi)) F;' 'conflicting calling conventions'
invalid 'struct C { _Noreturn void (*f)(void); };' 'invalid storage class'
invalid 'int f(int x, ...) { __builtin_ms_va_list a; __builtin_ms_va_start(a,x); }' 'calling convention'

echo 'MS x64 arguments, callbacks, returns, varargs, nonvolatile registers and EFI ABI passed.'
