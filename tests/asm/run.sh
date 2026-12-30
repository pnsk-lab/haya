#!/bin/sh
# Check the optional GNU assembly path with both the system and native linkers.
set -eu
ulimit -c 0
export LC_ALL=C
HAYA=${HAYA:-./haya}
CC=${CC:-cc}
out=build/asm
mkdir -p "$out"

# Even an empty translation unit must carry a source file symbol. Check
# that the path is reduced to its basename and safely quoted for GNU as.
file='empty "example".c'
printf '%s\n' '#if 0' 'int excluded;' '#endif' >"$out/$file"
"$HAYA" -S "$out/$file" -o "$out/empty.s"
as --64 "$out/empty.s" -o "$out/empty.o"
readelf -sW "$out/empty.o" | grep -Eq 'FILE +LOCAL +DEFAULT +ABS empty "example"\.c$'

for unit in lang/addresses lang/strings lang/recursion lang/long_double \
            lang/varargs_float atomic/scalar headers/core asm/listing; do
    name=${unit##*/}
    "$HAYA" -S "tests/$unit.c" -o "$out/$name.s"
    grep -q '^main:$' "$out/$name.s"
    grep -Eq '^[[:space:]]*ret$' "$out/$name.s"
    grep -q '\.note\.GNU-stack' "$out/$name.s"
    "$CC" -c "$out/$name.s" -o "$out/$name.o"
    "$CC" "$out/$name.o" -o "$out/host"
    "$HAYA" "$out/$name.o" -o "$out/native"
    timeout 5 "$out/host"
    timeout 5 "$out/native"
done
"$HAYA" -S tests/lang/addresses.c -o - > "$out/repeat.s"
cmp "$out/addresses.s" "$out/repeat.s"
grep -q '\.quad table+8' "$out/addresses.s"
grep -q 'call vsnprintf' "$out/core.s"
grep -q 'lock ' "$out/scalar.s"
grep -q 'fldt ' "$out/long_double.s"
# An asm entry can deliberately lack ELF function metadata. An extern
# declaration must not change its symbol type during a partial link.
cat > "$out/entry.c" <<'SRC'
extern long raw_entry(long);
__asm__(".pushsection .rodata\nlocal_tag:\n.byte 1\n.popsection");
extern void local_tag(void);
static void (*const tag_ref)(void) __attribute__((used, section(".tag_ref"))) = local_tag;
static volatile int seen;
long invoke(long x) {
    return ({
        static int marker __attribute__((used, section(".entry_mark"))) = 7;
        &raw_entry;
    })(x);
}
int main(void) {
    return invoke(41) != 42 || ({ ++seen; &raw_entry; })(0) != 1 || seen != 1;
}
SRC
cat > "$out/raw.s" <<'SRC'
.text
.globl raw_entry
raw_entry:
    lea 1(%rdi), %rax
    ret
.size raw_entry, .-raw_entry
.section .note.GNU-stack,"",@progbits
SRC
"$HAYA" -O2 -S "$out/entry.c" -o "$out/entry.s"
"$CC" -c "$out/entry.s" -o "$out/entry.o"
"$CC" -c "$out/raw.s" -o "$out/raw.o"
objdump -dr "$out/entry.o" | grep -Eq 'R_X86_64_PLT32.*raw_entry'
readelf -SW "$out/entry.o" | grep -q '\.entry_mark '
readelf -sW "$out/entry.o" | grep -Eq ' NOTYPE +LOCAL .* local_tag$'
readelf -rW "$out/entry.o" | grep -Eq 'R_X86_64_64 .* \.rodata '
ld -r "$out/entry.o" "$out/raw.o" -o "$out/entry-partial.o"
readelf -sW "$out/entry-partial.o" | grep -Eq ' NOTYPE +GLOBAL .* raw_entry$'
"$HAYA" -static "$out/entry-partial.o" -o "$out/entry"
timeout 5 "$out/entry"
echo 'GNU assembly round trips passed'
