#!/bin/sh
set -eu
ulimit -c 0
CC=${CC:-cc}
HAYA=${HAYA:-./haya}
out=build/cleanup
mkdir -p "$out"

# GCC 14 bypasses cleanups on a taken asm goto. Use the equivalent C
# edges as the reference for leaving zero, one or two nested scopes.
for opt in -O0 -O2; do
    "$CC" -std=gnu11 "$opt" -DC_EDGES tests/cleanup/edges.c -o "$out/ref"
    timeout 5 "$out/ref"
    "$HAYA" -std=gnu11 "$opt" -S tests/cleanup/edges.c -o "$out/edges.s"
    "$CC" -c "$out/edges.s" -o "$out/edges.o"
    "$HAYA" -static "$out/edges.o" -o "$out/edges"
    timeout 5 "$out/edges"
done

reject() {
    printf '#define DROP(f) __attribute__((cleanup(f)))\n%s\n' "$1" >"$out/reject.c"
    if "$HAYA" -std=gnu11 -fsyntax-only "$out/reject.c" 2>"$out/reject.log"; then
        echo "accepted invalid cleanup: $1" >&2
        exit 1
    fi
    grep -q 'error: .*cleanup' "$out/reject.log" || { cat "$out/reject.log" >&2; exit 1; }
}

reject 'void f(void) { int x DROP(missing); }'
reject 'void f(void) { int n; int x DROP(n); }'
reject 'void drop(void); void f(void) { int x DROP(drop); }'
reject 'void drop(int *, int); void f(void) { int x DROP(drop); }'
reject 'void drop(int); void f(void) { int x DROP(drop); }'
reject 'void drop(double *); void f(void) { int x DROP(drop); }'
reject 'void drop(int *); void f(void) { static int x DROP(drop); }'
reject 'void drop(int *); int x DROP(drop);'
echo 'GNU cleanup edge and diagnostic checks passed'
