#!/bin/sh
# Complex arithmetic, C11 generic math dispatch and SysV ABI boundaries.
set -eu
ulimit -c 0
export LC_ALL=C
CC=${CC:-cc}
HAYA=${HAYA:-./haya}
src=tests/complex
out=build/complex
mkdir -p "$out"

check() {
    if timeout 5 "$1"; then return; else status=$?; fi
    echo "$1 failed ($2 line or exit status $status)" >&2
    exit 1
}

for opt in -O0 -O2; do
    "$HAYA" -std=c11 "$opt" "$src/lang.c" -o "$out/lang"
    check "$out/lang" lang.c
    "$HAYA" -std=c11 "$opt" -static "$src/lang.c" -o "$out/static"
    check "$out/static" lang.c
    "$HAYA" -std=c11 "$opt" "$src/generic.c" -lm -o "$out/generic"
    check "$out/generic" generic.c
done

# The compiler and linker are independent choices at each ABI boundary.
for role in caller callee; do
    set --
    if [ "$role" = caller ]; then set -- -DABI_CALLER; fi
    "$CC" -std=c11 -O2 -fno-pie -c "$@" "$src/interop.c" -o "$out/$role.cc.o"
    "$HAYA" -std=c11 -c "$@" "$src/interop.c" -o "$out/$role.haya.o"
    "$HAYA" -std=c11 -S "$@" "$src/interop.c" -o "$out/$role.s"
    "$CC" -c "$out/$role.s" -o "$out/$role.as.o"
done
both_linkers() {
    "$CC" -no-pie "$@" -o "$out/cc"
    check "$out/cc" interop.c
    "$HAYA" "$@" -o "$out/haya"
    check "$out/haya" interop.c
}
both_linkers "$out/caller.cc.o" "$out/callee.haya.o"
both_linkers "$out/caller.haya.o" "$out/callee.cc.o"
both_linkers "$out/caller.as.o" "$out/callee.as.o"
"$HAYA" -static "$out/caller.haya.o" "$out/callee.haya.o" -o "$out/interop"
check "$out/interop" interop.c

reject() {
    status=0
    echo "$1" | "$HAYA" -std=c11 -Werror -fsyntax-only - 2>"$out/err" || status=$?
    if [ "$status" != 1 ] || ! grep -q 'error:' "$out/err"; then
        echo "Expected a diagnostic for $1 (status $status)" >&2
        exit 1
    fi
}
reject 'int _Complex z;'
reject 'double _Complex _Complex z;'
reject 'double _Complex z; int f(void){ return z < z; }'
reject 'double _Complex z; int f(void){ return z % 2; }'
reject 'double _Complex z; void *p(void){ return (void *)z; }'
reject 'double _Complex z; void f(void){ switch(z) {} }'
reject 'double _Complex z = __builtin_complex(1.0, 1.0f);'
echo 'C11 complex arithmetic, generic math and ABI checks passed'
