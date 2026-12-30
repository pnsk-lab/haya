#!/bin/sh
# Check the loader contract, nested pointer initializers, and independent inputs.
set -eu
ulimit -c 0
export LC_ALL=C
CC=${CC:-cc}
HAYA=${HAYA:-./haya}
src=tests/pie
out=build/pie
mkdir -p "$out"

check() {
    PATH= "$HAYA" -pie "$@" -o "$out/main"
    timeout 5 "$out/main" >"$out/stdout"
    printf 'pass\ndone\n' | cmp - "$out/stdout"
    readelf -Whld "$out/main" >"$out/image"
    grep -q 'Type:.*DYN' "$out/image"
    grep -q 'FLAGS_1.*PIE' "$out/image"
    grep -q 'RELACOUNT' "$out/image"
    grep -q 'GNU_RELRO' "$out/image"
    grep -q ' TLS ' "$out/image"
    if grep -Eq 'TEXTREL|LOAD.*RWE' "$out/image"; then exit 1; fi
}
check -fPIE -O0 "$src/positions.c"
check -s -O2 "$src/positions.c"
check -g -fpie "$src/positions.c"
addr=$(nm "$out/main" | awk '$3 == "main" {print $1}')
addr2line -e "$out/main" "$addr" | grep -q 'positions.c:'
"$HAYA" -fPIE -fdata-sections -c "$src/positions.c" -o "$out/haya.o"
check "$out/haya.o"
readelf -WS "$out/main" | grep -q '\.data\.rel\.ro'
"$CC" -std=c11 -fPIE -c "$src/positions.c" -o "$out/host.o"
check "$out/host.o"

# Foreign objects may require COPY for shared objects or GOT slots for
# both data and function pointers. Their callback must resolve in the PIE.
"$CC" -fPIC -shared tests/elfexe/probe.c -Wl,--version-script=tests/elfexe/probe.map \
    -Wl,-soname,libprobe.so -o "$out/libprobe.so"
for flags in -fPIE -fPIC; do
    "$CC" "$flags" -c tests/elfexe/client.c -o "$out/client.o"
    "$HAYA" -Wl,-pie "$out/client.o" -L"$out" -lprobe '-Wl,-rpath,$ORIGIN' -o "$out/client"
    timeout 5 "$out/client"
    readelf -Wr "$out/client" | grep -q 'probe@PROBE_2'
done
"$HAYA" -pie -no-pie "$src/positions.c" -o "$out/fixed"
readelf -Wh "$out/fixed" | grep -q 'Type:.*EXEC'

reject() {
    pattern=$1; shift
    if "$HAYA" -pie "$@" -o "$out/rejected" 2>"$out/error"; then
        echo "Unexpected PIE success with $*" >&2
        exit 1
    fi
    grep -q "$pattern" "$out/error" || { cat "$out/error" >&2; exit 1; }
}
reject 'cannot combine' -static "$out/haya.o"
reject 'cannot combine' -r "$out/haya.o"
reject 'requires dynamic linking' -nostdlib "$out/haya.o"
for width in long quad; do
    printf '.text\n.globl main\nmain:\nret\n.%s main\n' "$width" >"$out/bad.s"
    "$CC" -c "$out/bad.s" -o "$out/bad.o"
    reject 'absolute relocation' "$out/bad.o"
done
echo 'Dynamic PIE, relocated pointers, loader arrays and cross-compiler inputs passed.'
