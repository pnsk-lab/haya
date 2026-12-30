#!/bin/sh
set -eu
ulimit -c 0
export LC_ALL=C
CC=${CC:-cc}
HAYA=${HAYA:-./haya}
src=tests/sections/layout.c
out=build/sections
mkdir -p "$out"

check() {
    "$CC" -no-pie "$1" -o "$out/host"
    "$HAYA" "$1" -o "$out/native"
    "$HAYA" -static "$1" -o "$out/static"
    for bin in host native static; do
        timeout 5 "$out/$bin"
    done
}

check_debug() {
    # Addresses in DWARF must follow functions split across text sections.
    for name in first slow dispatch setup main; do
        pc=$(nm "$out/native" | awk -v n="$name" '$3 == n {print $1}')
        addr2line -f -e "$out/native" "$pc" > "$out/location"
        grep -qx "$name" "$out/location"
        grep -Eq 'layout\.c:[1-9][0-9]*$' "$out/location"
    done
}

for opt in -O0 -O2; do
    "$HAYA" "$opt" -g -c "$src" -o "$out/layout.o"
    "$HAYA" "$opt" -g -c "$src" -o "$out/repeat.o"
    cmp "$out/layout.o" "$out/repeat.o"
    readelf -SW "$out/layout.o" > "$out/sections"
    grep -Eq '[ ]\.fast +PROGBITS .* AX +[0-9]+ +[0-9]+ +64$' "$out/sections"
    grep -Eq '[ ]\.slots +PROGBITS .* WA +[0-9]+ +[0-9]+ +128$' "$out/sections"
    grep -Eq '[ ]\.bss\.zero +NOBITS .* WA ' "$out/sections"
    grep -Eq '[ ]\.options +PROGBITS .* A ' "$out/sections"
    grep -Eq '[ ]\.tdata\.counter +PROGBITS .* WAT ' "$out/sections"
    grep -Eq '[ ]\.tbss\.cached +NOBITS .* WAT ' "$out/sections"
    grep -Eq '[ ]\.init_array\.01010 +INIT_ARRAY .* WA ' "$out/sections"
    grep -Eq '[ ]\.rela\.cases +RELA ' "$out/sections"
    grep -Eq '[ ]\.rela\.ops +RELA ' "$out/sections"
    grep -Eq '[ ]\.rela\.fast +RELA ' "$out/sections"
    check "$out/layout.o"
    check_debug
    "$HAYA" -r "$out/layout.o" -o "$out/partial.o"
    check "$out/partial.o"
    "$HAYA" "$opt" -g -ffunction-sections -fdata-sections -S "$src" -o "$out/layout.s"
    "$CC" -c "$out/layout.s" -o "$out/asm.o"
    check "$out/asm.o"
    check_debug
done

# More independent sections than the fixed canonical ELF layout.
awk 'BEGIN {
  for (i = 0; i < 40; ++i)
    printf "int slot%d __attribute__((section(\".s%d\"))) = %d;\n", i, i, i;
  print "int main(void) { return slot17 + slot20 != 37; }"
}' > "$out/many.c"
"$HAYA" -c "$out/many.c" -o "$out/many.o"
check "$out/many.o"
test "$(readelf -SW "$out/many.o" | grep -Ec '[ ]\.s[0-9]+ +PROGBITS ')" = 40

# Explicit names override automatic ones. An alias shares its target's
# storage, and the host linker can discard one function independently.
auto=tests/sections/auto.c
"$HAYA" -g -ffunction-sections -fdata-sections -c "$auto" -o "$out/auto.o"
readelf -SW "$out/auto.o" > "$out/sections"
for name in .text.f .text.main .text.throwaway .data.ordinary .bss.empty \
            .rodata.frozen .rodata.zero .rodata.matrix .data.row \
            .tdata.current .tbss.spare .explicit; do
    grep -Fq " $name " "$out/sections"
done
if grep -Eq '[ ]\.text\.(alias|add) ' "$out/sections"; then
    echo 'duplicate or overridden code section' >&2
    exit 1
fi
check "$out/auto.o"
"$HAYA" -ffunction-sections -fdata-sections -S "$auto" -o "$out/auto.s"
"$CC" -c "$out/auto.s" -o "$out/auto-asm.o"
for obj in auto auto-asm; do
    "$CC" -Wl,--gc-sections -no-pie "$out/$obj.o" -o "$out/gc"
    timeout 5 "$out/gc"
    if nm "$out/gc" | grep -q ' throwaway$'; then
        echo 'unused function survived --gc-sections' >&2
        exit 1
    fi
done
"$HAYA" -ffunction-sections -fdata-sections -fno-function-sections -fno-data-sections \
    -c "$auto" -o "$out/reset.o"
"$HAYA" -c "$auto" -o "$out/default.o"
cmp "$out/reset.o" "$out/default.o"

# The kernel model can protect immutable callback tables after relocation.
# A private wrapper called only from a placed function should disappear,
# while noinline and explicitly placed functions keep their own bodies.
src=tests/sections/kernel.c
"$HAYA" -O0 -mcmodel=kernel -c "$src" -o "$out/unoptimized.o"
nm "$out/unoptimized.o" | grep -q ' relay$'
"$HAYA" -O2 -g -mcmodel=kernel -c "$src" -o "$out/kernel.o"
"$HAYA" -O2 -g -mcmodel=kernel -S "$src" -o "$out/kernel.s"
"$CC" -c "$out/kernel.s" -o "$out/kernel-asm.o"
for obj in "$out/kernel.o" "$out/kernel-asm.o"; do
    objdump -t "$obj" | awk '$3 == "O" || $3 == "F" {print $4, $6}' > "$out/placement"
    for entry in '.rodata steps' '.rodata zero' '.rodata result' '.data cursor' \
                 '.data.fixed fixed' '.text kept' '.other.text placed' \
                 '.boot.text read_inputs' '.text shared' '.text exposed' \
                 '.noinstr.text restricted' '.text ordinary' \
                 '.text repeated' '.text retained' '.text barrier'; do
        grep -Fxq "$entry" "$out/placement"
    done
    if grep -q ' relay$' "$out/placement"; then
        echo "unexpected out-of-line wrapper in $obj" >&2
        exit 1
    fi
    objdump -r -j .boot.text "$obj" | grep -q ' configure'
    objdump -r -j .boot.text "$obj" | grep -q ' inputs'
    check "$obj"
done

reject() {
    echo "$1" > "$out/bad.c"
    if "$HAYA" -c "$out/bad.c" -o "$out/bad.o" 2> "$out/bad.log"; then
        echo "unexpected successful compile of $1" >&2
        exit 1
    fi
    grep -Fq "$2" "$out/bad.log"
}
reject 'int v __attribute__((section(".bss.bad"))) = 1;' 'NOBITS'
reject 'int i; int *p __attribute__((section(".bss.bad"))) = &i;' 'NOBITS'
reject 'int v __attribute__((section(".strtab")));' 'reserved ELF section'
reject 'int v __attribute__((section(".tdata.exc")));' 'invalid section'
reject 'int v __attribute__((section(".a"))); const int c __attribute__((section(".a"))) = 1;' 'section type conflict'
echo 'ELF named sections, relocations, TLS, aliases and debug addresses passed'
