#!/bin/sh
# The host compiler prepares independent ELF inputs for Haya's linker.
set -eu
ulimit -c 0
export LC_ALL=C
HAYA=${HAYA:-./haya}
CC=${CC:-cc}
src=tests/elfexe
out=build/elfexe
mkdir -p "$out"

"$CC" -fPIC -shared "$src/probe.c" -Wl,--version-script="$src/probe.map" \
    -Wl,-soname,libprobe.so -o "$out/libprobe.so"
check_client() {
    "$HAYA" "$@" -L"$out" -lprobe '-Wl,-rpath,$ORIGIN' -s -o "$out/client"
    timeout 5 "$out/client"
    readelf -W --dyn-syms "$out/client" > "$out/symbols"
    grep -q 'probe@PROBE_2' "$out/symbols"
    grep -q ' callback$' "$out/symbols"
    readelf -Wd "$out/client" > "$out/tags"
    grep -q 'RUNPATH.*\[$ORIGIN\]' "$out/tags"
    grep -q BIND_NOW "$out/tags"
    if grep -q TEXTREL "$out/tags"; then exit 1; fi
    readelf -Wl "$out/client" > "$out/segments"
    grep -q GNU_RELRO "$out/segments"
    grep -q 'GNU_STACK.* RW ' "$out/segments"
    if grep -q 'LOAD.*RWE' "$out/segments"; then exit 1; fi
    if readelf -WS "$out/client" | grep -q '\.symtab'; then exit 1; fi
}

# Compare Haya's own addressing with both direct and indirect relocations
# from independently compiled code. A COPY relocation must preserve identity.
check_client "$src/client.c" -rdynamic
grep -q ' main$' "$out/symbols"
for flag in -fPIC -fno-pie; do
    "$CC" -std=c11 -O0 "$flag" -c "$src/client.c" -o "$out/client.o"
    check_client "$out/client.o"
    if grep -q ' main$' "$out/symbols"; then exit 1; fi
done
readelf -Wr "$out/client" | grep -q 'R_X86_64_COPY.*shared_state'

"$CC" -c "$src/start.s" -o "$out/start.o"
"$HAYA" -nostdlib -static -e begin "$out/start.o" -o "$out/standalone"
timeout 5 "$out/standalone"
if readelf -Wl "$out/standalone" | grep -Eq 'INTERP|DYNAMIC'; then exit 1; fi
echo "Executable linker checks passed"
