#!/bin/sh
# These checks only need an i386 assembler and linker. No target libraries,
# emulation, or host kernel support for 32-bit executables is required.
set -eu
export LC_ALL=C
HAYA=${HAYA:-./haya}
CC=${CC:-cc}
base=tests/ilp32
d=build/ilp32
mkdir -p "$d"
for bits in 64 32 16; do
    for flags in '' '-fshort-wchar -funsigned-char'; do
        "$HAYA" -m"$bits" -std=gnu11 -ffreestanding $flags -fsyntax-only \
            "$base"/headers.c "$base"/types.c "$base"/ranks.c "$base"/va.c
    done
done

# A single reference suffices because .code16gcc retains the i386 ABI.
"$CC" -m32 -march=i386 -ffreestanding -fno-pic -fno-pie -c "$base/image.c" -o "$d/ref.o"
extract_image() {
    ld -m elf_i386 -Ttext=0x1000 --defsym=cells=0x12340000 --defsym=callback=0x12345670 \
        -e entry "$1.o" -o "$1.elf"
    objcopy -O binary -j .image "$1.elf" "$1.bin"
    test "$(wc -c <"$1.bin")" -eq 44
}
extract_image "$d/ref"

for bits in 16 32; do
    for opt in 0 2; do
        obj=$d/m$bits.O$opt
        "$HAYA" -m"$bits" -mregparm=3 -march=i386 -ffreestanding -O"$opt" -S \
            "$base/image.c" -o "$obj.s"
        case $bits in
            16) grep -Fq '.code16gcc' "$obj.s" ;;
            32) grep -Fq '.code32' "$obj.s" ;;
        esac
        as --32 --fatal-warnings "$obj.s" -o "$obj.o"
        extract_image "$obj"
        cmp "$d/ref.bin" "$obj.bin"
        "$HAYA" -m"$bits" -mregparm=3 -march=i386 -ffreestanding -O"$opt" -c \
            "$base/image.c" -o "$obj.direct.o"
        extract_image "$obj.direct"
        cmp "$d/ref.bin" "$obj.direct.bin"
        "$HAYA" -m"$bits" -mregparm=3 -march=i386 -ffreestanding -O"$opt" -S \
            "$base/va.c" -o "$obj.va.s"
        as --32 --fatal-warnings "$obj.va.s" -o "$obj.va.o"
        readelf -rW "$obj.o" >"$obj.rel"
        grep -Fq '.rel.init_array' "$obj.rel"
        grep -Fq '.rel.fini_array' "$obj.rel"
        test "$(nm -n "$obj.elf" | awk '$3=="entry"{print $1}')" = \
             "$(nm -n "$obj.elf" | awk '$3=="entry_alias"{print $1}')"
    done
done

# Check code and data references to local, hidden and preemptible symbols.
# A DSO may have GOT and PLT relocations. The self-contained PIE must
# execute without an interpreter or a userspace relocation pass.
runner=${QEMU_I386:-$(command -v qemu-i386 || true)}
as --32 tests/realmode/start.s -o "$d/start.o"
for opt in -O0 -O2; do
    for reg in 0 3; do
        flags="-m32 -ffreestanding $opt -msoft-float -mregparm=$reg -falign-functions=16"
        for src in pic pic-peer; do
            "$HAYA" $flags -fpic -S "$base/$src.c" -o "$d/$src.s"
            as --32 --fatal-warnings "$d/$src.s" -o "$d/$src.o"
        done
        readelf -rW "$d/pic.o" > "$d/pic.rel"
        for reloc in GOTPC GOTOFF GOT32 PLT32; do
            grep -Fq "R_386_$reloc" "$d/pic.rel"
        done
        ld -m elf_i386 -z text -z noexecstack --no-undefined -shared \
            "$d/pic.o" "$d/pic-peer.o" -o "$d/pic.so"
        "$CC" $flags -fPIC -fno-stack-protector -c "$base/pic-peer.c" -o "$d/peer.o"
        for peer in pic-peer peer; do
            ld -m elf_i386 -z text -z noexecstack -pie --no-dynamic-linker \
                "$d/start.o" "$d/pic.o" "$d/$peer.o" -o "$d/pic.elf"
            readelf -rW "$d/pic.elf" > "$d/elf.rel"
            if grep -q R_386_ "$d/elf.rel"; then
                echo 'Unexpected dynamic relocation in static i386 PIE' >&2
                exit 1
            fi
            if [ -n "$runner" ]; then timeout 10 "$runner" "$d/pic.elf"; fi
        done
    done
done

# i686 supplies CMPXCHG and CMPXCHG8B, making every naturally aligned
# 1/2/4/8-byte integer or pointer atomic lock-free.
for opt in -O0 -O2; do
    for reg in 0 3; do
        "$HAYA" -m32 -march=i686 -ffreestanding "$opt" -mregparm="$reg" \
            -S "$base/atomic.c" -o "$d/atomic.s"
        grep -Fq 'lock xaddl' "$d/atomic.s"
        grep -Fq 'lock cmpxchgl' "$d/atomic.s"
        grep -Fq 'lock cmpxchg8b' "$d/atomic.s"
        "$HAYA" -m32 -march=i686 -ffreestanding "$opt" -mregparm="$reg" \
            -c "$base/atomic.c" -o "$d/atomic.o"
        readelf -h "$d/atomic.o" | grep -q 'Machine:.*Intel 80386'
        ld -m elf_i386 -z noexecstack "$d/start.o" "$d/atomic.o" -o "$d/atomic.elf"
        if [ -n "$runner" ]; then timeout 10 "$runner" "$d/atomic.elf"; fi
    done
done
"$HAYA" -m32 -march=i686 -ffreestanding -O2 -fpic -S "$base/atomic.c" -o "$d/atomic-pic.s"
"$HAYA" -m32 -march=i686 -ffreestanding -O2 -fpic -c "$base/atomic.c" -o "$d/atomic-pic.o"
ld -m elf_i386 -z text -z noexecstack -pie --no-dynamic-linker \
    "$d/start.o" "$d/atomic-pic.o" -o "$d/atomic-pic.elf"
if [ -n "$runner" ]; then timeout 10 "$runner" "$d/atomic-pic.elf"; fi

# Widening multiplication, division, remainder and shifts are inline.
# In particular there must be no libgcc helper such as __divdi3 or __divti3.
"$HAYA" -m32 -march=i686 -ffreestanding -O2 -c "$base/arith64.c" -o "$d/arith64.o"
if [ -n "$(nm -u "$d/arith64.o")" ]; then
    nm -u "$d/arith64.o" >&2
    echo 'unexpected undefined runtime helper in i386 object' >&2
    exit 1
fi

# ELF32 objects can be collected with ar and extracted by a 32-bit linker,
# as with a small libgcc-style support archive.
cat >"$d/archive-member.c" <<'EOF'
int archive_answer(void) { return 40; }
EOF
cat >"$d/archive-main.c" <<'EOF'
int archive_answer(void);
int main(void) { return archive_answer() + 2 == 42 ? 0 : 1; }
EOF
"$HAYA" -m32 -march=i686 -ffreestanding -O2 -c "$d/archive-member.c" -o "$d/archive-member.o"
"$HAYA" -m32 -march=i686 -ffreestanding -O2 -c "$d/archive-main.c" -o "$d/archive-main.o"
ar rcs "$d/libi386test.a" "$d/archive-member.o"
ld -m elf_i386 -z noexecstack "$d/start.o" "$d/archive-main.o" "$d/libi386test.a" -o "$d/archive.elf"
if [ -n "$runner" ]; then timeout 10 "$runner" "$d/archive.elf"; fi

reject() {
    src=$1
    err=$2
    shift 2
    printf '%s\n' "$src" >"$d/bad.c"
    if "$HAYA" "$@" "$d/bad.c" -o "$d/invalid" 2>"$d/error"; then
        echo "unexpectedly accepted $src with $*" >&2
        exit 1
    fi
    grep -Fq -- "$err" "$d/error" || { cat "$d/error" >&2; exit 1; }
}
reject 'int x;' 'supports only' -m32
reject 'int x;' 'freestanding only' -m32 -fhosted -S
reject 'int x;' 'require -m16 or -m32' -m64 -march=i386 -S
reject 'int x;' 'requires -m64' -m16 -mcmodel=kernel -S
reject 'int x;' 'does not support' -m16 -fPIC -S
reject 'int x;' 'require -m16 or -m32' -m64 -msoft-float -S
reject 'double f(double x) { return x*2; }' 'unsupported i386' -m32 -msoft-float -S
reject 'int x;' 'does not support' -m16 -g -S
reject 'int x;' 'expects 0 to 3' -m32 -mregparm=4 -S
reject 'int f(void) __attribute__((regparm(-1)));' 'regparm expects' -m32 -fsyntax-only
reject 'int x __attribute__((regparm(2)));' 'regparm requires' -m16 -fsyntax-only
reject 'int f(void) __attribute__((regparm(1))); int f(void);' 'conflicting types' -m32 -fsyntax-only
reject '__int128 x;' '__int128 is unavailable' -m32 -fsyntax-only
reject '__int128_t x;' 'expected a type specifier' -m16 -fsyntax-only
reject 'int f(const __builtin_va_list p) { return __builtin_va_arg(p, int); }' 'cannot modify a const va_list' -m32 -fsyntax-only
reject 'typedef int __attribute__((mode(TI))) wide;' 'unsupported mode' -m16 -fsyntax-only
reject 'char a[0x80000000U];' 'array size exceeds' -m16 -fsyntax-only
reject '_Atomic int x; int f(void) { return ++x; }' 'requires -march=i686' -m32 -march=i386 -S
echo 'i386 headers, literal ranks, ABI, PIC, atomics, relocation and target option checks passed'
