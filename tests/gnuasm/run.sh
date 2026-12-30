#!/bin/sh
# Exercise the native instruction subset and GNU assembly output separately.
set -eu
ulimit -c 0
HAYA=${HAYA:-./haya}
CC=${CC:-cc}
out=build/gnuasm
mkdir -p "$out"

# GNU's reserved spelling works in ISO mode, where asm is an identifier.
cat > "$out/strict.c" <<'EOF'
int main(void) {
    int asm = 42;
    __asm__ __volatile__ ("" : "+r"(asm));
    return asm != 42;
}
EOF
"$HAYA" -std=c11 -Werror "$out/strict.c" -o "$out/strict"
timeout 5 "$out/strict"

# Calls to small wrappers must stay inlined across changes in machine state.
"$HAYA" -O2 -mcmodel=kernel -S tests/gnuasm/hints.c -o "$out/hints.s"
"$CC" -c "$out/hints.s" -o "$out/hints.o"
if nm "$out/hints.o" | grep -Eq ' (in_range|narrow|extend)$'; then
    echo "expected small asm helpers to be inlined" >&2
    exit 1
fi
"$HAYA" "$out/hints.o" -o "$out/hints"
timeout 5 "$out/hints"

# Live asm goto branches can jump directly or through output writebacks.
# Unreachable templates must not keep their branch targets in the listing.
for flags in '-O0 -mcmodel=kernel' '-O2'; do
    "$HAYA" $flags -S tests/gnuasm/edges.c -o "$out/edges.s"
    "$CC" -c "$out/edges.s" -o "$out/edges.o"
    "$HAYA" -static "$out/edges.o" -o "$out/edges"
    timeout 5 "$out/edges"
done

# Compare exact instruction bytes on templates which need not execute.
"$HAYA" -O2 -S tests/gnuasm/encoding.c -o "$out/encoding.s"
"$CC" -c "$out/encoding.s" -o "$out/assembled.o"
"$HAYA" -O2 -c tests/gnuasm/encoding.c -o "$out/encoded.o"
for name in assembled encoded; do
    objcopy -O binary -j .text "$out/$name.o" "$out/$name.text"
done
cmp "$out/assembled.text" "$out/encoded.text"

for name in operands flow guards native direct; do
    src=tests/gnuasm/$name.c
    "$CC" -std=gnu11 -O2 -no-pie "$src" -o "$out/$name.ref"
    timeout 5 "$out/$name.ref" > "$out/$name.expected"
    for opt in 0 2; do
        base=$out/$name.$opt
        if [ "$name" = native ]; then
            "$HAYA" -std=gnu11 -O"$opt" "$src" -o "$base"
        else
            "$HAYA" -std=gnu11 -O"$opt" -S "$src" -o "$base.s"
            "$CC" -c "$base.s" -o "$base.o"
            "$HAYA" "$base.o" -o "$base"
        fi
        timeout 5 "$base" > "$base.actual"
        cmp "$out/$name.expected" "$base.actual"
        if [ "$name" = flow ]; then
            (ulimit -s 512; timeout 5 "$base" stress) > "$base.stress"
            cmp "$out/$name.expected" "$base.stress"
        fi
    done
done

# Assemble and link without external programs. Exercise taken and
# fallthrough asm goto edges, including register output writebacks.
driver=$(command -v "$HAYA")
for name in direct flow guards; do
    for opt in 0 2; do
        base=$out/$name.$opt
        PATH= "$driver" -O"$opt" -g -c "tests/gnuasm/$name.c" -o "$base.native.o"
        PATH= "$driver" -static "$base.native.o" -o "$base.native"
        (ulimit -s 512; timeout 5 "$base.native" stress) > "$base.native.out"
        cmp "$out/$name.expected" "$base.native.out"
    done
done

# Unsupported spellings must fail before producing an object.
for op in 'movw %eax,%edx' 'lock addl %eax,%edx' 'addq $0x100000000,%rax' \
          'movb $300,%al' 'movb %ah,%r8b' 'movq (%rax,%rsp,4),%rdx' \
          'sqrtsd %xmm16,%xmm0' 'bswapw %cx' 'movl (%rbx),(%rcx)' \
          'addl $1,(%rdi,%r10,3)' 'add $1,(%rdi)' 'nop; unknown_asm' \
          'jmp unresolved' 'lock; nop' 'movl 0(%rax),%eax junk'; do
    printf 'void test(void) { asm("%s"); }\n' "$op" > "$out/bad-insn.c"
    if "$HAYA" -c "$out/bad-insn.c" -o "$out/bad-insn.o" 2>"$out/bad-insn.log"; then
        echo "accepted unsupported instruction: $op" >&2
        exit 1
    fi
    grep -q 'requires -S' "$out/bad-insn.log"
done

reject() {
    printf 'void test(int n) { %s }\n' "$1" > "$out/reject.c"
    if "$HAYA" -std=gnu11 -fsyntax-only "$out/reject.c" 2>"$out/reject.log"; then
        echo "accepted invalid asm: $1" >&2
        exit 1
    fi
    grep -Fq "$2" "$out/reject.log" || { cat "$out/reject.log" >&2; exit 1; }
}

reject 'asm volatile volatile ("");' 'duplicate asm qualifier'
reject 'asm ("" : "r"(n));' 'output constraint'
reject 'asm ("" : "=r"(1));' 'modifiable lvalue'
reject 'asm ("" : [x] "=r"(n) : [x] "r"(n));' 'duplicate asm operand name'
reject 'asm ("" : "=r"(n) : "[unknown]"(n));' 'unknown asm output'
reject 'asm ("" :: "0"(n));' 'missing output'
reject 'asm goto ("" :::: missing);' 'undefined label'
reject 'asm goto ("" :::: here); int a[n]; here: ;' 'variably modified'
reject '__label__ x, x; x: ;' 'duplicate local label'
reject 'goto *n;' 'requires a pointer'

# Direct object and executable generation require no external programs.
echo 'int adjust(int x) { return 2 * x; }' > "$out/adjust.c"
for opt in -O0 -O2; do
    PATH= "$HAYA" "$opt" -c tests/gnuasm/operands.c -o "$out/basic.o"
    PATH= "$HAYA" -static "$out/basic.o" -o "$out/basic"
    timeout 5 "$out/basic" > "$out/basic.actual"
    cmp "$out/operands.expected" "$out/basic.actual"
    PATH= "$HAYA" "$opt" -static -j2 tests/gnuasm/file.c "$out/adjust.c" -o "$out/file"
    timeout 5 "$out/file"
done
PATH= "$HAYA" -g -ffunction-sections -fdata-sections -c tests/gnuasm/file.c -o "$out/file.o"
readelf -Ws "$out/file.o" > "$out/file.syms"
grep -Eq 'FUNC +GLOBAL +HIDDEN +[0-9]+ tail$' "$out/file.syms"
grep -Eq '5 OBJECT +WEAK +DEFAULT +[0-9]+ bytes$' "$out/file.syms"
"$CC" -no-pie "$out/file.o" "$out/adjust.c" -o "$out/to-host"
timeout 5 "$out/to-host"
"$HAYA" -S tests/gnuasm/file.c -o "$out/file.s"
"$CC" -c "$out/file.s" -o "$out/external.o"
"$HAYA" -static "$out/external.o" "$out/adjust.c" -o "$out/from-host"
timeout 5 "$out/from-host"

bad_file() {
    printf '%s\n' "$1" > "$out/bad-file.c"
    if "$HAYA" -c "$out/bad-file.c" -o "$out/bad.o" 2>"$out/bad.log"; then
        echo "accepted malformed file-scope asm: $1" >&2
        exit 1
    fi
    grep -Fq "$2" "$out/bad.log" || { cat "$out/bad.log" >&2; exit 1; }
}
bad_file 'asm("f: ret; f: ret");' 'redefinition'
bad_file 'asm(".local f; .globl f");' 'conflicting assembly binding'
bad_file 'asm(".p2align 31");' 'invalid alignment'
bad_file 'asm("a: ret; .size a, 2");' '.size exceeds'
bad_file 'asm(".bss; value: .long 1");' 'initialized data in .bss'
bad_file 'asm(".section .unsupported");' 'requires -S'
bad_file 'int data; asm("data: .long 0");' 'redefinition'
echo 'GNU asm, asm goto, computed goto and native instruction tests passed'
