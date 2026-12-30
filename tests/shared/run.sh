#!/bin/sh
# Link Haya and foreign PIC objects with Haya. Test startup TLS separately
# from dlopen, which must not rely on spare static TLS storage.
set -eu
ulimit -c 0
export LC_ALL=C
HAYA=$(command -v "${HAYA:-./haya}")
CC=${CC:-cc}
out=build/shared
src=tests/shared
mkdir -p "$out"

image() {
    readelf -Whld "$1" > "$out/image"
    grep -q 'Type:.*DYN' "$out/image"
    grep -Fq "Library soname: [$2]" "$out/image"
    grep -q GNU_RELRO "$out/image"
    if grep -Eq 'TEXTREL|INTERP|LOAD.*RWE|FLAGS_1.*PIE' "$out/image"; then
        echo "Unexpected loader requirements in $1" >&2
        exit 1
    fi
    readelf -W --dyn-syms "$1" > "$out/symbols"
    if grep -Eq ' (hidden_count|hidden_add|private_data|private_hook|_start)$' "$out/symbols"; then
        echo "Private symbol exported by $1" >&2
        exit 1
    fi
}

# A relocation-bearing constant must fit entirely in the loader's RELRO
# range. Check both direct C inputs and objects with .data.rel.ro sections.
relro_object() {
    symbol=$1
    set -- $(awk -v name="$symbol" '
        $1 == "GNU_RELRO" { print $3, $6 }
        $4 == "OBJECT" && $NF == name { print "0x" $2, $3 }
    ' "$out/image" "$out/symbols")
    if [ "$#" -ne 4 ] || [ "$(($3 >= $1 && $3 + $4 <= $1 + $2))" -ne 1 ]; then
        echo "Expected $symbol inside GNU_RELRO" >&2
        exit 1
    fi
}

# Reuse the thread and interposition probes with a natively linked DSO.
for producer in native foreign; do
    if [ "$producer" = native ]; then
        "$HAYA" -fPIC -ffunction-sections -fdata-sections -c tests/pic/library.c -o "$out/pic.o"
    else
        "$CC" -O2 -fPIC -ftls-model=initial-exec -c tests/pic/library.c -o "$out/pic.o"
    fi
    PATH= "$HAYA" -shared "$out/pic.o" -Wl,-soname,libpicture.so,-z,defs,-z,relro,-z,text \
        -o "$out/libpicture.so"
    image "$out/libpicture.so" libpicture.so
    relro_object public_counter
    relro_object dispatch
    grep -q ' TLS ' "$out/image"
    grep -Eq 'TLS +GLOBAL .* total$' "$out/symbols"
    readelf -Wr "$out/libpicture.so" | grep -q R_X86_64_TPOFF64
    for mode in -DIMPORT -DOVERRIDE; do
        for compiler in "$HAYA" "$CC"; do
            "$compiler" -fPIC -rdynamic -pthread "$mode" tests/pic/client.c \
                -L"$out" -lpicture '-Wl,-rpath,$ORIGIN' -o "$out/client"
            timeout 5 "$out/client"
        done
    done
done

# The executable links only to the bridge. Its dependency must provide
# preemptible data, an alias and aligned TLS with a pointer initializer.
for producer in "$HAYA" "$CC"; do
    set -- -std=c11 -O2 -fPIC -ftls-model=initial-exec -c "$src/chain.c"
    "$producer" "$@" -DORIGIN -o "$out/origin.o"
    "$producer" "$@" -DBRIDGE -o "$out/bridge.o"
    PATH= "$HAYA" -shared -Wl,-z,defs,-soname,liborigin.so "$out/origin.o" -o "$out/liborigin.so"
    PATH= "$HAYA" -shared -Wl,-z,defs,-soname,libbridge.so '-Wl,-rpath,$ORIGIN' \
        "$out/bridge.o" -L"$out" -lorigin -o "$out/libbridge.so"
    image "$out/liborigin.so" liborigin.so
    image "$out/libbridge.so" libbridge.so
    grep -Fq 'Shared library: [liborigin.so]' "$out/image"
    for compiler in "$HAYA" "$CC"; do
        for mode in -DIMPORT -DOVERRIDE; do
            "$compiler" -fPIE -pie -pthread -rdynamic "$mode" "$src/chain.c" \
                -L"$out" -lbridge '-Wl,-rpath,$ORIGIN' -o "$out/chain"
            timeout 5 "$out/chain"
        done
    done
done

# This DSO also contains a strong callback supplied only by its loader.
PATH= "$HAYA" -fPIC -shared "$src/plugin.c" -Wl,--soname=plugin.so,-z,now -o "$out/plugin.so"
image "$out/plugin.so" plugin.so
relro_object dispatch_table
grep -Eq 'WEAK .* weak_add$' "$out/symbols"
grep -Eq 'WEAK .* UND plugin_hook$' "$out/symbols"
grep -Eq 'GLOBAL .* UND record_plugin_event$' "$out/symbols"
for compiler in "$HAYA" "$CC"; do
    for mode in -DIMPORT -DOVERRIDE; do
        "$compiler" -std=c11 -rdynamic -fPIE -pie "$mode" "$src/loader.c" -ldl -o "$out/loader"
        timeout 5 "$out/loader" "$out/plugin.so"
    done
done

# Protection applies to definitions in the library even when the executable
# exports the same names. The symbolic options change default visibility
# references, including those inside initialized pointer tables.
PATH= "$HAYA" -DLIBRARY -fPIC -fvisibility=hidden -c "$src/binding.c" -o "$out/binding.o"
binding() {
    object=$1; fn=$2; shift 2
    PATH= "$HAYA" -shared "$@" "$out/binding.o" -Wl,-soname,libbind.so -o "$out/libbind.so"
    image "$out/libbind.so" libbind.so
    grep -Eq 'PROTECTED .* fixed_number$' "$out/symbols"
    grep -Eq 'PROTECTED .* fixed_value$' "$out/symbols"
    if grep -q ' implicit$' "$out/symbols"; then exit 1; fi
    "$CC" -rdynamic -DOBJECT="$object" -DFUNCTION="$fn" "$src/binding.c" \
        -L"$out" -lbind '-Wl,-rpath,$ORIGIN' -o "$out/binding"
    timeout 5 "$out/binding"
}
binding 30 50
binding 30 5 -Wl,-Bsymbolic-functions
binding 3 5 -Wl,-Bsymbolic

for flag in -Wl,-z,defs -Wl,--no-undefined; do
    if "$HAYA" -fPIC -shared "$flag" "$src/plugin.c" -o "$out/bad.so" 2>"$out/error"; then
        echo "Unexpected successful link of undefined callback with $flag" >&2
        exit 1
    fi
    grep -q record_plugin_event "$out/error"
done
echo 'Native shared libraries, cross-compiler TLS, symbol preemption and dlopen lifecycle passed.'
