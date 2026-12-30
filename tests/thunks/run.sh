#!/bin/sh
set -eu
ulimit -c 0
export LC_ALL=C
HAYA=${HAYA:-./haya}
CC=${CC:-cc}
out=build/thunks
src=tests/thunks
mkdir -p "$out"
as --64 --fatal-warnings "$src/support.s" -o "$out/support.o"
"$CC" -O2 -fasynchronous-unwind-tables -c tests/cfi/probe.c -o "$out/probe.o"
for opt in 0 2; do
    # Check unwind row offsets up to the five-byte return thunk jump.
    "$HAYA" -O"$opt" -S -mfunction-return=thunk-extern -fasynchronous-unwind-tables \
        tests/cfi/frames.c -o "$out/frames.s"
    "$CC" -no-pie "$out/frames.s" "$out/probe.o" "$out/support.o" -o "$out/frames"
    timeout 5 "$out/frames"
    for mode in thunk-extern thunk-inline keep; do
        name="$out/$mode-$opt"
        set -- -O"$opt" -fno-jump-tables -mindirect-branch-register -mindirect-branch="$mode"
        support=
        if [ "$mode" = thunk-extern ]; then
            set -- "$@" -mindirect-branch-cs-prefix -mfunction-return=thunk-extern
            support="$out/support.o"
        fi
        "$HAYA" "$@" -c "$src/probe.c" -o "$name.native.o"
        "$HAYA" "$@" -S -fasynchronous-unwind-tables "$src/probe.c" -o "$name.s"
        as --64 --fatal-warnings "$name.s" -o "$name.gas.o"
        for kind in native gas; do
            obj="$name.$kind.o"
            objdump -dr "$obj" > "$name.dump"
            case $mode in
                thunk-extern)
                    grep -q '2e e8 .*call' "$name.dump"
                    for sym in indirect_thunk_r11 indirect_thunk_rax return_thunk; do
                        grep -q "R_X86_64_PLT32.*__x86_$sym" "$name.dump"
                    done
                    if grep -Eq '\bret[q]?\b|\b(call|jmp)[[:space:]]+\*' "$name.dump"; then
                        echo "unexpected raw indirect transfer or return in $obj" >&2
                        exit 1
                    fi ;;
                thunk-inline)
                    grep -q 'lfence' "$name.dump"
                    grep -q 'pause' "$name.dump"
                    if grep -Eq '__x86_|\b(call|jmp)[[:space:]]+\*' "$name.dump"; then
                        echo "unexpected external thunk or raw indirect transfer in $obj" >&2
                        exit 1
                    fi ;;
                keep)
                    grep -Eq 'call[[:space:]]+\*%r11' "$name.dump"
                    grep -Eq 'jmp[[:space:]]+\*%rax' "$name.dump" ;;
            esac
            "$HAYA" -static "$obj" $support -o "$name.exe"
            timeout 5 "$name.exe"
        done
    done
done

# Linux uses the per-function override on init code. Check propagation from
# a declaration and the reverse override from plain calls to thunks.
cat > "$out/attrs.c" <<'C'
__attribute__((__indirect_branch__("keep"), function_return("keep")))
int early(int (*f)(int));
int early(int (*f)(int)) { return f(1); }
C
"$HAYA" -S -mindirect-branch=thunk-extern -mindirect-branch-register \
    -mfunction-return=thunk-extern "$out/attrs.c" -o "$out/attrs.s"
grep -Fq 'call *%r11' "$out/attrs.s"
grep -wq ret "$out/attrs.s"
sed 's/"keep"/"thunk-extern"/g' "$out/attrs.c" > "$out/reverse.c"
"$HAYA" -S -mindirect-branch=keep -mfunction-return=keep "$out/reverse.c" -o "$out/reverse.s"
grep -Fq 'call __x86_indirect_thunk_r11' "$out/reverse.s"
grep -Fq 'jmp __x86_return_thunk' "$out/reverse.s"
for unsupported in -mfunction-return=unknown -mindirect-branch=unknown; do
    if "$HAYA" "$unsupported" -S "$out/attrs.c" -o "$out/bad.s" 2>"$out/diagnostic"; then
        echo "accepted unsupported mode $unsupported" >&2
        exit 1
    fi
    grep -Fq -- "$unsupported" "$out/diagnostic"
done

# The Linux vDSO uses the inline form in 32-bit mode as well.
cat > "$out/start.s" <<'ASM'
.text
.globl _start
_start:
    call main
    movl %eax, %ebx
    movl $1, %eax
    int $0x80
.section .note.GNU-stack,"",@progbits
ASM
as --32 "$out/start.s" -o "$out/start.o"
for rp in 0 3; do
    "$HAYA" -m32 -mregparm="$rp" -S -mindirect-branch=thunk-inline \
        -mindirect-branch-register "$src/probe.c" -o "$out/i386.s"
    grep -q 'lfence' "$out/i386.s"
    as --32 --fatal-warnings "$out/i386.s" -o "$out/i386.o"
    ld -m elf_i386 "$out/start.o" "$out/i386.o" -o "$out/i386"
    if command -v "${QEMU_I386:-qemu-i386}" >/dev/null; then
        timeout 5 "${QEMU_I386:-qemu-i386}" "$out/i386"
    fi
done
echo 'External and inline x86 thunk ABI checks passed.'
