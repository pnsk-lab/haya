#!/bin/sh
# Standalone i386 ABI tests. Assembly and link checks always run. QEMU is
# optional, with separate runners for the Linux ABI and real mode.
set -eu
ulimit -c 0
HAYA=${HAYA:-./haya}
CC=${CC:-cc}
d=build/realmode
src=tests/realmode
mkdir -p "$d"
user=${QEMU_I386:-$(command -v qemu-i386 || true)}
system=${QEMU_SYSTEM_I386:-$(command -v qemu-system-i386 || true)}
as --32 "$src/boot.s" -o "$d/boot.o"
as --32 "$src/start.s" -o "$d/start.o"
images=0
runs=0

link_test() {
    title=$1
    shift
    images=$((images + 1))
    if [ "$bits" = 32 ]; then
        ld -m elf_i386 -z noexecstack -o "$d/$title.elf" "$d/start.o" "$@"
        if [ -n "$user" ]; then
            timeout 10 "$user" "$d/$title.elf" || {
                echo "Failed $title with $flags in qemu-i386 (status $?)" >&2
                exit 1
            }
            runs=$((runs + 1))
        fi
    else
        ld -m elf_i386 -z noexecstack -T "$src/rom.ld" -o "$d/$title.rom" "$d/boot.o" "$@"
        [ "$(wc -c <"$d/$title.rom")" -eq 65536 ]
        if [ -n "$system" ]; then
            status=0
            timeout 10 "$system" -accel tcg -cpu 486 -machine pc -m 16M \
                -nodefaults -no-user-config -no-reboot -display none -nic none \
                -monitor none -serial none -device isa-debug-exit,iobase=0xf4,iosize=4 \
                -bios "$d/$title.rom" || status=$?
            if [ "$status" -ne 241 ]; then
                echo "Failed $title with $flags in 16-bit mode (status $status)" >&2
                exit 1
            fi
            runs=$((runs + 1))
        fi
    fi
}

for bits in 32 16; do
    for opt in -O0 -Os; do
        for reg in 0 3; do
            flags="-m$bits $opt -ffreestanding -march=i386 -mregparm=$reg -fno-pic"
            if [ "$bits" = 16 ]; then flags="$flags -mpreferred-stack-boundary=2"; fi
            for name in integer asm abi peer va; do
                unit="$src/$name.c"
                if [ "$name" = va ]; then unit=tests/ilp32/va.c; fi
                "$HAYA" $flags -S "$unit" -o "$d/$name.s"
                as --32 "$d/$name.s" -o "$d/$name.o"
            done
            link_test integer "$d/integer.o"
            link_test asm "$d/asm.o"
            link_test va "$d/va.o"
            link_test both "$d/abi.o" "$d/peer.o"
            for name in abi peer; do
                "$CC" $flags -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables \
                    -c "$src/$name.c" -o "$d/host-$name.o"
            done
            link_test caller "$d/abi.o" "$d/host-peer.o"
            link_test callee "$d/host-abi.o" "$d/peer.o"
        done
    done
done
if [ -z "$user" ]; then echo 'qemu-i386 unavailable. Skipping 32-bit execution.'; fi
if [ -z "$system" ]; then echo 'qemu-system-i386 unavailable. Skipping 16-bit execution.'; fi
echo "i386 freestanding tests passed ($images linked, $runs executed)"
