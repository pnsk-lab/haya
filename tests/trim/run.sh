#!/bin/sh
# Only the built-in runtime may lose functions. Explicit input stays intact.
set -eu
ulimit -c 0
HAYA=${HAYA:-./haya}
out=build/trim
mkdir -p "$out"
echo 'int keep_me(void) { return 7; } int main(void) { return 0; }' > "$out/main.c"
"$HAYA" -static "$out/main.c" -lm -o "$out/small"
"$HAYA" -static -rdynamic "$out/main.c" -lm -o "$out/all"
for image in small all; do
    timeout 5 "$out/$image"
    nm -g --defined-only "$out/$image" > "$out/$image.syms"
    grep -q ' T keep_me$' "$out/$image.syms"
    grep -q ' T __haya_start$' "$out/$image.syms"
done
for name in qsort cos; do
    grep -q " T $name\$" "$out/all.syms"
    if grep -q " T $name\$" "$out/small.syms"; then
        echo "Unused runtime function $name survived" >&2
        exit 1
    fi
done
[ "$(wc -c < "$out/small")" -lt "$(wc -c < "$out/all")" ]

# Data references, startup callbacks and calls between both runtimes.
cat > "$out/callback.c" <<'END'
#include <math.h>
#include <stdio.h>
#include <string.h>
size_t (*measure)(const char *) = strlen;
double (*square_root)(double) = sqrt;
static int n;
__attribute__((constructor)) static void init(void) { n = measure("nine"); }
int main(void) { printf("%d %.1f\n", n, square_root(9)); }
END
"$HAYA" -static -s "$out/callback.c" -lm -o "$out/callback"
[ "$(timeout 5 "$out/callback")" = '4 3.0' ]

# A custom entry is a root without a relocation. This link-only check has
# no C startup, so unused math functions must not drag in errno dependencies.
"$HAYA" -static -nostdlib -e fabs "$out/main.c" -lm -o "$out/entry"
nm -g --defined-only "$out/entry" | grep -q ' T fabs$'
echo 'Static runtime trimming passed'
