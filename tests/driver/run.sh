#!/bin/sh
# Driver behavior, Make dependencies and direct in-process compilation.
set -eu
ulimit -c 0
HAYA=${HAYA:-./haya}
case "$HAYA" in /*) ;; *) HAYA="$PWD/$HAYA" ;; esac
d=build/driver
mkdir -p "$d/user dir" "$d/system"

reject() {
    pattern=$1
    shift
    result=0
    "$HAYA" "$@" </dev/null >"$d/out" 2>"$d/err" || result=$?
    if [ "$result" != 1 ] || ! grep -Fq -- "$pattern" "$d/err"; then
        echo "Expected rejection containing '$pattern' for $* (status $result)" >&2
        cat "$d/err" >&2
        exit 1
    fi
}

"$HAYA" --version | grep -q 'Haya C'
"$HAYA" --help | grep -q 'Usage'
"$HAYA" -E -dM -std=c11 -fPIC -ffreestanding -pthread - </dev/null >"$d/macros"
for def in 'STDC_VERSION__ 201112L' 'STDC_HOSTED__ 0' 'PIC__ 2' 'REENTRANT 1'; do
    grep -Fq "$def" "$d/macros"
done
for mode in c9x gnu9x iso9899:1999 iso9899:199x; do
    "$HAYA" -E -dM -std="$mode" - </dev/null >"$d/c99-macros"
    grep -Fq 'STDC_VERSION__ 199901L' "$d/c99-macros"
done
grep -Fq 'STRICT_ANSI__ 1' "$d/c99-macros"
"$HAYA" -E -dM -std=gnu9x - </dev/null >"$d/gnu9x-macros"
if grep -Fq 'STRICT_ANSI__' "$d/gnu9x-macros"; then exit 1; fi
for mode in c1x gnu1x; do
    "$HAYA" -E -dM -std="$mode" - </dev/null | grep -Fq 'STDC_VERSION__ 201112L'
done
printf 'VALUE\n' | "$HAYA" -E -P -x c -D VALUE=3 -UVALUE -DVALUE=55 - | grep -xq '55'

# GAS immediate prefixes and hash comments are specific to assembler input.
"$HAYA" -x assembler-with-cpp -E tests/pp/assembler.S -o "$d/assembly.i"
cmp tests/pp/fixtures/assembler.expected "$d/assembly.i"
printf '$VALUE\n' | "$HAYA" -E -x c -DVALUE=42 - | grep -Fxq '$VALUE'
HAYA="$HAYA" sh tests/driver/charset.sh

# Pointer signedness applies to immediate pointees in assignment conversions
# (including calls and returns), independently of other diagnostics.
cat >"$d/sign.c" <<'END'
void consume(const unsigned char *);
char *f(signed char *p, unsigned short *s, long *l, unsigned long long *n) {
    consume("abc");
    short *a = s;
    unsigned long *b = l;
    long long *c = n;
    unsigned __int128 *d = (__int128 *)0;
    return p;
}
END
"$HAYA" -fsyntax-only "$d/sign.c" 2>"$d/err"
test "$(grep -Fc '[-Wpointer-sign]' "$d/err")" = 6
"$HAYA" -Werror -Wpointer-sign -Wno-pointer-sign -Wall -funsigned-char -fsyntax-only "$d/sign.c"
reject '[-Wpointer-sign]' -Werror -Wno-pointer-sign -Wpointer-sign -fsyntax-only "$d/sign.c"
cat >"$d/other.c" <<'END'
void f(unsigned **p, unsigned long long *l, const unsigned *q, int *a, unsigned *b) {
    int **nested = p;
    long *rank = l;
    int *unqualified = q;
    _Atomic int *atomic = b;
    int result = a == b;
    void *choice = result ? a : b;
}
END
"$HAYA" -Wno-pointer-sign -fsyntax-only "$d/other.c" 2>"$d/err"
test "$(grep -Fc 'incompatible pointer types' "$d/err")" = 3
grep -q 'discards qualifiers' "$d/err"
grep -q 'comparison of distinct pointer types' "$d/err"
grep -q 'pointer type mismatch in conditional' "$d/err"
reject 'incompatible pointer' -Werror -Wno-pointer-sign -fsyntax-only "$d/other.c"

# All callers are visible under the kernel code model. The test contains
# an intentionally undefined function reachable only through a disabled arm.
"$HAYA" -O2 -mcmodel=kernel -DSPECIALIZE_LINK -static tests/extensions/specialize.c -o "$d/specialize"
timeout 5 "$d/specialize"
for bad in BAD_WIDTH BAD_CALLBACK; do
    reject 'undefined reference' -O2 -mcmodel=kernel -DSPECIALIZE_LINK "-D$bad" \
        -static tests/extensions/specialize.c -o "$d/bad-specialize"
done

# In early kernel code, a global scalar can be accessed through the
# temporary mapping while its linked address is used to compute a slide.
cat >"$d/mapping.c" <<'END'
volatile unsigned state;
volatile unsigned *linked(void) { return &state; }
int main(void) {
    state = 17;
    unsigned old = state++;
    state += old;
    return old != 17 || *linked() != 35;
}
END
"$HAYA" -O2 -mcmodel=kernel -c "$d/mapping.c" -o "$d/mapping.o"
"$HAYA" -O2 -mcmodel=kernel -S "$d/mapping.c" -o "$d/mapping.s"
as --64 "$d/mapping.s" -o "$d/listing.o"
for obj in "$d/mapping.o" "$d/listing.o"; do
    readelf -Wr "$obj" >"$d/relocs"
    test "$(grep -Ec 'R_X86_64_PC32 .* state - 4$' "$d/relocs")" -ge 5
    grep -Eq 'R_X86_64_32S .* state \+ 0$' "$d/relocs"
    "$HAYA" -static "$obj" -o "$d/mapping"
    timeout 5 "$d/mapping"
done

echo '#define USER 5' >"$d/user dir/value.h"
echo '#define SYSTEM 8' >"$d/system/number.h"
echo '#define FORCED 13' >"$d/force.h"
cat >"$d/source.c" <<'END'
#include <value.h>
#include <number.h>
#include <stddef.h>
int value(void) { return USER + SYSTEM + FORCED + EXTRA; }
END
cat >"$d/main.c" <<'END'
int value(void);
int main(void) { return value() != 42; }
END
set -- -I "$d/user dir" -isystem "$d/system" -include "$d/force.h" -DEXTRA=16
"$HAYA" "$@" -MMD -MP -c "$d/source.c" -o "$d/part.o"
grep -Fq "$d/part.o: $d/source.c" "$d/part.d"
grep -Fq "$d/user\ dir/value.h:" "$d/part.d"
grep -Fq "$d/force.h:" "$d/part.d"
if grep -Eq 'number.h|stddef.h' "$d/part.d"; then exit 1; fi
"$HAYA" "$@" -M -MF "$d/all.d" -MT extra.o -MQ 'a b' "$d/source.c"
grep -Fq 'extra.o a\ b:' "$d/all.d"
grep -Fq "$d/system/number.h" "$d/all.d"
# Embedded headers have no corresponding on-disk Make prerequisite.
if [ "$("$HAYA" --print-resource-dir)" = '@haya' ]; then
    if grep -Fq '@haya/' "$d/all.d"; then exit 1; fi
else
    grep -Fq '/include/stddef.h' "$d/all.d"
fi

# Even with an empty executable search path, the compiler emits ELF directly.
PATH=/nonexistent "$HAYA" "$@" "$d/main.c" "$d/source.c" --stats -o "$d/both" 2>"$d/stats"
grep -Fq 'tokens' "$d/stats"
timeout 5 "$d/both"
"$HAYA" -r "$d/main.c" "$d/part.o" -o "$d/extensionless"
"$HAYA" "$d/extensionless" -o "$d/relinked"
timeout 5 "$d/relinked"
(
    cd "$d"
    "$HAYA" -c -fsyntax-only main.c
    "$HAYA" -c main.c
    "$HAYA" main.o part.o
    timeout 5 ./a.out
)

cp "$d/main.c" "$d/expected"
ln -sf main.c "$d/alias"
ln -f "$d/main.c" "$d/hardlink"
reject "overwrite" -c "$d/main.c" -o "$d/main.c"
reject "overwrite" -c "$d/main.c" -o "$d/alias"
reject "overwrite" -c "$d/main.c" -o "$d/hardlink"
reject "overwrite" "$d/main.c" "$d/part.o" -o "$d/part.o"
cmp "$d/expected" "$d/main.c"
reject "overwrite" -c "$d/main.c" -MMD -o "$d/path.o" -MF "./$d/path.o"
reject "dependency output conflicts" -c "$d/main.c" -MMD -o "$d/path.d"
reject "multiple sources" -c "$d/main.c" "$d/source.c" -o "$d/one.o"
reject "missing argument" -o
reject "no input files"
reject "unrecognized option" --unknown-option
reject "stdin" - -
reject "unsupported C standard" -std=bogus -
cat > "$d/frame.c" <<'EOF'
int large_frame(int i) { volatile int values[75]; values[2] = i; return values[2]; }
EOF
for bits in 64 32 16; do
    reject "frame size of 'large_frame'" -Werror -Wframe-larger-than=128 -m$bits \
        -ffreestanding -S "$d/frame.c" -o "$d/frame.s"
    "$HAYA" -Werror -Wframe-larger-than=128 -Wno-frame-larger-than -m$bits \
        -ffreestanding -S "$d/frame.c" -o "$d/frame.s"
done
reject "invalid frame size limit" -Wframe-larger-than=-1 -
reject "invalid frame size limit" -Wframe-larger-than=999999999999 -
reject "missing frame size limit" -Wframe-larger-than= -
"$HAYA" -Wframe-larger-than=2147483647 -Werror -fno-builtin -fno-gcse \
    -c "$d/frame.c" -o "$d/frame.o"
reject "undefined reference" "$d/main.c" -o "$d/missing"
reject "stddef.h" "$@" -nostdinc -E "$d/source.c"
# A public integer stub can be summarized only in the kernel code model.
echo 'int fallback(void) { return 42; }' >"$d/override.c"
stub=tests/driver/stubs.c
"$HAYA" -O2 -mcmodel=kernel -static "$stub" "$d/override.c" -o "$d/stubs"
timeout 5 "$d/stubs"
"$HAYA" -O2 -mcmodel=kernel -S "$stub" -o "$d/stubs.s"
grep -Eq 'call[[:space:]]+preserved' "$d/stubs.s"
reject 'undefined reference' -O2 -static "$stub" "$d/override.c" -o "$d/stubs-hosted"
echo 'Driver checks passed'
