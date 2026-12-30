#!/bin/sh
set -eu
ulimit -c 0
export LC_ALL=C
CC=${CC:-cc}
HAYA=${HAYA:-./haya}
src=tests/abi128/interop.c
out=build/abi128
mkdir -p "$out"

check() {
    "$CC" -no-pie "$out/caller.$1.o" "$out/callee.$2.o" -o "$out/check"
    if timeout 5 "$out/check"; then return; else status=$?; fi
    echo "int128 ABI failed for $1 caller / $2 callee (line or status $status)" >&2
    exit 1
}

for role in caller callee; do
    set --
    if [ "$role" = caller ]; then set -- -DABI_CALLER; fi
    "$CC" -std=gnu11 -O2 -fno-pie -c "$@" "$src" -o "$out/$role.cc.o"
    for mode in O0 O2 kernel; do
        case $mode in
            kernel) flags='-O2 -ffreestanding -mcmodel=kernel -mno-red-zone -mno-sse -mno-sse2 -mno-80387' ;;
            *) flags="-$mode" ;;
        esac
        "$HAYA" -std=gnu11 -fno-pie $flags -c "$@" "$src" -o "$out/$role.$mode.o"
    done
    objdump -d "$out/$role.kernel.o" > "$out/$role.dis"
    if grep -Eq '%(xmm|ymm|zmm|mm)[0-9]' "$out/$role.dis"; then
        echo "Unexpected SIMD register in kernel $role" >&2
        exit 1
    fi
done
for mode in O0 O2 kernel; do
    check cc "$mode"
    check "$mode" cc
    check "$mode" "$mode"
done
echo 'SysV __int128 arguments, returns, varargs and kernel checks passed'
