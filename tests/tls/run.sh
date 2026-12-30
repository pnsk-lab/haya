#!/bin/sh
# ELF local-exec and initial-exec TLS, from declarations through initialization.
set -eu
ulimit -c 0
export LC_ALL=C
CC=${CC:-cc}
HAYA=${HAYA:-./haya}
src=tests/tls
out=build/tls
mkdir -p "$out"

check() {
    if timeout 5 "$1"; then return; else status=$?; fi
    echo "TLS test failed in $1 (main.c line or exit status $status)" >&2
    exit 1
}

for opt in -O0 -O2; do
    "$HAYA" -std=c11 "$opt" -pthread "$src/main.c" "$src/state.c" -o "$out/threads"
    check "$out/threads"
    "$HAYA" -std=c11 "$opt" -DSINGLE_THREAD -static "$src/main.c" "$src/state.c" -o "$out/single"
    check "$out/single"
done
readelf -Wl "$out/threads" | grep -q ' TLS '
if readelf -Wl "$out/single" | grep -Eq 'INTERP|DYNAMIC'; then exit 1; fi

# A TLS segment may have only initialized bytes or only zero-filled storage.
for value in 0 9; do
    init=
    if [ "$value" != 0 ]; then init="= $value"; fi
    echo "_Thread_local int x $init; int main(void) { return ++x != $((value + 1)); }" >"$out/one.c"
    "$HAYA" "$out/one.c" -o "$out/one"
    check "$out/one"
    "$HAYA" -static "$out/one.c" -o "$out/one"
    check "$out/one"
done

for unit in main state; do
    "$CC" -std=c11 -O2 -fno-pie -ftls-model=local-exec -pthread -c "$src/$unit.c" -o "$out/$unit.cc.o"
    "$HAYA" -std=c11 -pthread -c "$src/$unit.c" -o "$out/$unit.haya.o"
    "$HAYA" -std=c11 -pthread -S "$src/$unit.c" -o "$out/$unit.s"
    "$CC" -c "$out/$unit.s" -o "$out/$unit.as.o"
done
"$HAYA" -r "$out/main.haya.o" "$out/state.haya.o" -o "$out/merged.o"
both_linkers() {
    "$CC" -pthread -no-pie "$@" -o "$out/cc"
    check "$out/cc"
    "$HAYA" -pthread "$@" -o "$out/haya"
    check "$out/haya"
}
both_linkers "$out/main.cc.o" "$out/state.haya.o"
both_linkers "$out/main.haya.o" "$out/state.cc.o"
both_linkers "$out/main.as.o" "$out/state.as.o"
both_linkers "$out/merged.o"
# A GCC client can also request offsets through the GOT.
"$CC" -std=c11 -O2 -fPIC -ftls-model=initial-exec -pthread -c "$src/main.c" -o "$out/initial.o"
both_linkers "$out/initial.o" "$out/state.haya.o"

reject() {
    status=0
    echo "$1" | "$HAYA" -std=c11 -Werror -fsyntax-only - 2>"$out/err" || status=$?
    if [ "$status" != 1 ] || ! grep -q 'error:' "$out/err"; then
        echo "Expected a diagnostic for $1 (status $status)" >&2
        exit 1
    fi
}
reject '_Thread_local void f(void);'
reject 'void f(void) { _Thread_local int x; }'
reject 'extern int x; extern _Thread_local int x;'
reject '_Thread_local int x; int *p = &x;'
reject 'typedef _Thread_local int T;'
reject '_Thread_local _Thread_local int x;'
echo 'C11 thread-local storage and linker checks passed'
