#!/bin/sh
set -eu
ulimit -c 0
HAYA=${HAYA:-./haya}
CC=${CC:-cc}
out=build/prune
mkdir -p "$out"

# An unused local pointer table must not force dynamic relocations in a
# freestanding position-independent library.
cat > "$out/table.c" <<'END'
static inline const char *lookup(int i) {
    static const char *const values[] = {"discard-marker", "second", "third"};
    return values[i];
}
int identity(int n) { return n; }
END
for path in native asm; do
    base=$out/table-$path
    if [ "$path" = asm ]; then
        "$HAYA" -Os -ffreestanding -S "$out/table.c" -o "$base.s"
        "$CC" -c "$base.s" -o "$base.o"
    else
        "$HAYA" -Os -ffreestanding -c "$out/table.c" -o "$base.o"
    fi
    readelf -rW "$base.o" > "$base.relocs"
    if grep -q R_X86_64_64 "$base.relocs" || grep -aFq discard-marker "$base.o"; then
        echo "dead data in $base.o" >&2
        exit 1
    fi
done

# Immutable pointer reads in a PIE must not leave absolute relocations.
# Addressed storage, aliases, volatile loads and mutable pointers survive.
src=tests/prune/constptr.c
for variant in PLAIN STORAGE; do
    base=$out/ptr-$variant
    "$CC" -O2 "-D$variant" "$src" -o "$base-host"
    timeout 5 "$base-host"
    "$HAYA" -O2 -fPIE "-D$variant" -c "$src" -o "$base-native.o"
    "$HAYA" -Os -fPIE "-D$variant" -ffreestanding -S "$src" -o "$base.s"
    "$CC" -c "$base.s" -o "$base-asm.o"
    for path in native asm; do
        obj=$base-$path.o
        readelf -rW "$obj" > "$obj.relocs"
        if [ "$variant" = PLAIN ] && grep -q R_X86_64_64 "$obj.relocs"; then
            echo "absolute relocation in $obj" >&2
            exit 1
        fi
        "$CC" -no-pie "$obj" -o "$base-$path"
        timeout 5 "$base-$path"
    done
done
nm -a "$out/ptr-STORAGE-native.o" | grep -q '\.observed$'

# Direct tests of private function addresses fold away. Keep weak symbols,
# arbitrary linker addresses and pointer-to-integer truncations observable.
src=tests/prune/function.c
"$HAYA" -O2 -ffreestanding -c "$src" -o "$out/function.o"
"$HAYA" -Os -ffreestanding -S "$src" -o "$out/function.s"
for input in "$out/function.o" "$out/function.s"; do
    "$CC" -no-pie -Wl,--defsym,linker_zero=0 "$input" -o "$out/function"
    timeout 5 "$out/function"
done

src=tests/prune/tables.c
for mode in native asm; do
    base=$out/tables-$mode
    if [ "$mode" = asm ]; then
        "$HAYA" -O2 -DRAW -S "$src" -o "$base.s"
        "$CC" -c "$base.s" -o "$base.o"
    else
        "$HAYA" -O2 -c "$src" -o "$base.o"
    fi
    nm "$base.o" > "$base.syms"
    if grep -Eq ' (missing_callback|disabled|unused_table|unused_array)$' "$base.syms"; then
        echo "unneeded callback root in $base.o" >&2
        exit 1
    fi
    for table in named_callback metadata used_table; do
        grep -q " $table$" "$base.syms"
    done
    "$CC" -no-pie "$base.o" -o "$base"
    timeout 5 "$base"
done

src=tests/prune/graph.c
"$HAYA" -O2 -c "$src" -o "$out/graph.o"
nm -a "$out/graph.o" > "$out/syms"
grep -q '\.marked_used$' "$out/syms"
grep -q ' named_data$' "$out/syms"
if grep -Eq 'discard_|undefined_import' "$out/syms"; then
    echo 'dead symbols in graph.o' >&2
    exit 1
fi
"$HAYA" -static "$out/graph.o" -o "$out/native"
timeout 5 "$out/native"
"$HAYA" -O2 -mcmodel=kernel -DASM_ROOTS -S "$src" -o "$out/graph.s"
grep -Fq '.test.held' "$out/graph.s"
"$CC" -no-pie "$out/graph.s" -o "$out/asm"
timeout 5 "$out/asm"

# The linker provides section bounds so the host can call the live hooks.
# The dead header functions contain undefined references and must disappear.
src=tests/prune/inline.c
for opt in -O0 -O2; do
    "$HAYA" "$opt" -c "$src" -o "$out/hooks.o"
    "$HAYA" "$opt" -S "$src" -o "$out/hooks.s"
    for input in "$out/hooks.o" "$out/hooks.s"; do
        "$CC" -no-pie "$input" -o "$out/hooks"
        timeout 5 "$out/hooks"
    done
    "$HAYA" "$opt" -m32 -ffreestanding -S "$src" -o "$out/hooks32.s"
    as --32 "$out/hooks32.s" -o "$out/hooks32.o"
    ld -m elf_i386 -e main "$out/hooks32.o" -o "$out/hooks32"
    objdump -h "$out/hooks32" | grep -Eq 'haya_hooks[[:space:]]+00000014'
done
echo 'Data reachability, relocation and alignment tests passed'
