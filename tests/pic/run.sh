#!/bin/sh
# Exercise Haya's native objects and reassembled listings as startup DSOs.
set -eu
ulimit -c 0
export LC_ALL=C
HAYA=${HAYA:-./haya}
CC=${CC:-cc}
src=tests/pic
out=build/pic
mkdir -p "$out"

# Each client is built independently by both compilers. A client defining
# visible data, a function and a TLS variable overrides the library copies.
check() {
    obj=$1
    readelf -Wr "$obj" > "$out/relocs"
    grep -Eq 'GOTPCREL(X)? .* shared_count - 4' "$out/relocs"
    grep -Eq 'GOTPCREL(X)? .* private_data - 4' "$out/relocs"
    grep -Eq 'GOTPCREL(X)? .* private_hook - 4' "$out/relocs"
    grep -Eq 'PLT32 .* add_one - 4' "$out/relocs"
    grep -Eq 'GOTTPOFF .* total - 4' "$out/relocs"
    if grep -Eq 'R_X86_64_TPOFF32' "$out/relocs"; then exit 1; fi
    ld -shared -z text -z relro -soname libpic.so "$obj" -o "$out/libpic.so"
    readelf -Wd "$out/libpic.so" > "$out/tags"
    grep -q STATIC_TLS "$out/tags"
    if grep -q TEXTREL "$out/tags"; then exit 1; fi
    for mode in -DIMPORT -DOVERRIDE; do
        set -- -std=c11 -fPIC -rdynamic -pthread "$mode" "$src/client.c" -L"$out" -lpic '-Wl,-rpath,$ORIGIN'
        "$HAYA" "$@" -o "$out/native"
        "$CC" "$@" -o "$out/host"
        readelf -Wr "$out/native" | grep -Eq 'R_X86_64_TPOFF64 .* total '
        timeout 5 "$out/native"
        timeout 5 "$out/host"
    done
}

for pic in '-fpic -O0' '-fPIC -O2 -ffunction-sections -fdata-sections'; do
    set -- $pic
    "$HAYA" "$@" -c "$src/library.c" -o "$out/lib.o"
    "$HAYA" "$@" -DLISTING -S "$src/library.c" -o "$out/lib.s"
    as --64 "$out/lib.s" -o "$out/listing.o"
    for obj in "$out/lib.o" "$out/listing.o"; do
        readelf -SW "$obj" | grep -Eq '\.data\.rel\.ro(\.dispatch)? +PROGBITS .* WA '
        readelf -SW "$obj" | grep -Eq '\.ops +PROGBITS .* WA '
        check "$obj"
    done
done

# A local-exec displacement cannot address storage in another image.
if "$HAYA" -fPIC -fno-pic "$src/client.c" "$out/libpic.so" -o "$out/local" 2>"$out/log"; then
    echo "invalid local-exec TLS import accepted" >&2
    exit 1
fi
grep -q 'undefined thread-local symbol' "$out/log"

# Check the last PIC option wins, without macro redefinition diagnostics.
echo 'extern _Thread_local int x; int *get(void) { return &x; }' > "$out/get.c"
"$HAYA" -Werror -fpie -fPIC -E -dM "$out/get.c" > "$out/macros"
grep -qx '#define __PIC__ 2' "$out/macros"
if grep -Eq '^#define __(PIE|pie)__ ' "$out/macros"; then exit 1; fi
"$HAYA" -Werror -fpic -fPIE -S "$out/get.c" -o "$out/get.s"
grep -q 'x@TPOFF' "$out/get.s"

# Explicit translation-unit and declaration models are independent of PIC.
"$HAYA" -ftls-model=initial-exec "$src/client.c" -L"$out" -lpic \
    '-Wl,-rpath,$ORIGIN' -o "$out/initial"
timeout 5 "$out/initial"
cat > "$out/models.c" <<'C'
_Thread_local int ordinary;
extern _Thread_local int other __attribute__((tls_model("initial-exec")));
int sum(void) {
    static _Thread_local int private __attribute__((__tls_model__("local-exec")));
    return ordinary + other + private;
}
C
"$HAYA" -fPIC -ftls-model=local-exec -S "$out/models.c" -o "$out/models.s"
grep -q 'ordinary@TPOFF' "$out/models.s"
grep -q 'other@GOTTPOFF' "$out/models.s"
grep -q 'private@TPOFF' "$out/models.s"
if "$HAYA" -ftls-model=not-a-model -c "$out/models.c" -o "$out/bad.o" 2>"$out/log"; then
    exit 1
fi
grep -q 'unsupported TLS model' "$out/log"

# Check visibility across forced includes, nested _Pragma, attributes and
# redeclarations. Round-trip through both preprocessing and assembly.
echo '#pragma GCC visibility push(hidden)' > "$out/hidden.h"
set -- -fPIC -include "$out/hidden.h" "$src/visibility.c"
"$HAYA" "$@" -c -o "$out/vis.o"
"$HAYA" "$@" -E -o "$out/vis.i"
"$HAYA" -fPIC -S "$out/vis.i" -o "$out/vis.s"
as --64 "$out/vis.s" -o "$out/vis-list.o"
"$CC" -O2 "$@" -c -o "$out/vis-cc.o"
"$HAYA" -r "$out/vis-cc.o" -o "$out/vis-merged.o"
for obj in "$out/vis.o" "$out/vis-list.o" "$out/vis-merged.o"; do
    readelf -Ws "$obj" > "$out/vis.sym"
    for name in bytes lookup; do
        grep -Eq "GLOBAL +HIDDEN +[0-9]+ +$name$" "$out/vis.sym"
    done
    for name in exported visible main; do
        grep -Eq "GLOBAL +DEFAULT +[0-9]+ +$name$" "$out/vis.sym"
    done
    grep -Eq 'GLOBAL +PROTECTED +[0-9]+ +sealed$' "$out/vis.sym"
    grep -Eq 'GLOBAL +INTERNAL +[0-9]+ +private_count$' "$out/vis.sym"
    readelf -Wr "$obj" | grep -Eq 'R_X86_64_PC32 .* bytes - 1'
    "$HAYA" -static "$obj" -o "$out/vis"
    timeout 5 "$out/vis"
done

# -fvisibility applies to definitions. Pragmas also affect extern declarations.
echo 'extern int x; int *get(void) { return &x; }' > "$out/default.c"
"$HAYA" -fPIC -fvisibility=internal -c "$out/default.c" -o "$out/default.o"
readelf -Ws "$out/default.o" > "$out/default.sym"
grep -Eq 'GLOBAL +INTERNAL +[0-9]+ +get$' "$out/default.sym"
grep -Eq 'GLOBAL +DEFAULT +UND +x$' "$out/default.sym"

# A PIC client can still link against a regular definition in a static ELF.
"$HAYA" -fPIC -static -DSINGLE_THREAD tests/tls/main.c tests/tls/state.c -o "$out/static"
timeout 5 "$out/static"
echo 'PIC data, function and TLS interposition and initial-exec imports passed.'
