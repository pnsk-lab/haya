#!/bin/sh
# Compare plain-char modes and the 16-bit wide ABI with the x86-64 host CC.
# Exercise only narrow output: the system's wide I/O ABI remains 32-bit.
set -eu
ulimit -c 0
CC=${CC:-cc}
HAYA=${HAYA:-./haya}
d=build/driver/charset
mkdir -p "$d"
cat >"$d/probe.c" <<'END'
#include <stddef.h>
#include <stdint.h>
#include <limits.h>
#include <wchar.h>
#include <stdio.h>

#define IS(x, T) _Generic((x), T: 1, default: 0)
_Static_assert(IS('\xff', int), "ordinary character constant type");
_Static_assert(IS(L'A', wchar_t), "wide character constant type");
_Static_assert(IS(L""[0], __WCHAR_TYPE__), "wide string element type");
_Static_assert(IS(u""[0], unsigned short), "UTF-16 element type");
_Static_assert(IS(U""[0], unsigned int), "UTF-32 element type");
_Static_assert(sizeof(wchar_t) == __SIZEOF_WCHAR_T__, "wchar_t size");
_Static_assert(sizeof(wchar_t) * CHAR_BIT == __WCHAR_WIDTH__, "wchar_t width");
_Static_assert(WCHAR_MIN == __WCHAR_MIN__ && WCHAR_MAX == __WCHAR_MAX__, "wide limits");
_Static_assert(sizeof(wint_t) == 4, "wint_t ABI");
_Static_assert(sizeof(u"\U0001f642") == 6 && sizeof(U"\U0001f642") == 8, "UTF widths");

#ifdef __CHAR_UNSIGNED__
_Static_assert(CHAR_MIN == 0 && CHAR_MAX == 255 && '\377' == 255, "unsigned char");
#else
_Static_assert(CHAR_MIN == -128 && CHAR_MAX == 127 && '\377' == -1, "signed char");
#endif
#if __SIZEOF_WCHAR_T__ == 2
_Static_assert(IS(L'A', unsigned short) && WCHAR_MAX == 65535, "short wchar_t");
_Static_assert(sizeof(L"\U0001f642") == 6, "UTF-16 surrogate pair");
#else
_Static_assert(IS(L'A', int) && WCHAR_MAX == INT_MAX, "native wchar_t");
_Static_assert(sizeof(L"\U0001f642") == 8, "UTF-32 scalar");
#endif

static char echo(char c) { return c; }
static volatile char bytes[] = "\x7f\x80\xff";
static volatile wchar_t wide[] = "A" L"あ" "\U0001f642" "\0" "\xffff";
static int constant[] = { '\xff', '\200', L'\ufffe', u'\ufffe', U'\U0001f642' };

int main(void) {
    char local[] = "\x80\xff";
    wchar_t local_wide[] = L"\U0001f642" "B";
    struct { char c; signed char s; unsigned char u; } item = { -1, -1, 255 };
    struct { char c:4; signed char s:4; unsigned char u:4; } bits = { -1, -1, 15 };
    printf("%d %d %d %d\n", CHAR_MIN, CHAR_MAX, WCHAR_MIN, WCHAR_MAX);
#if '\xff' == 255
    puts("byte 255");
#else
    puts("byte -1");
#endif
#if -1 < 'A'
    puts("ordinary signed");
#else
    puts("ordinary unsigned");
#endif
#if -1 < L'A'
    puts("wide signed");
#else
    puts("wide unsigned");
#endif
    printf("%d %d %d %d %d\n", item.c, item.s, item.u, (char)255, echo(local[1]));
    printf("%d %d %d\n", bits.c, bits.s, bits.u);
    printf("%d %d %d %d\n", local[0], "\xff"[0], (signed char)255, (unsigned char)-1);
    for (size_t i = 0; i < sizeof bytes; ++i)
        printf("%d ", bytes[i]);
    for (size_t i = 0; i < sizeof constant / sizeof *constant; ++i)
        printf("%d ", constant[i]);
    for (size_t i = 0; i < sizeof wide / sizeof *wide; ++i)
        printf("%d ", wide[i]);
    for (size_t i = 0; i < sizeof local_wide / sizeof *local_wide; ++i)
        printf("%d ", local_wide[i]);
    puts("");
    return 0;
}
END

check() {
    "$CC" -std=c11 -ffreestanding -O2 "$@" "$d/probe.c" -o "$d/reference"
    timeout 5 "$d/reference" >"$d/expected"
    for level in -O0 -O2; do
        "$HAYA" -std=c11 -ffreestanding "$level" "$@" "$d/probe.c" -o "$d/test"
        timeout 5 "$d/test" >"$d/actual"
        if ! diff -u "$d/expected" "$d/actual"; then
            echo "Character mode mismatch with $level $*" >&2
            exit 1
        fi
    done
}

check
check -fsigned-char
check -funsigned-char
check -fshort-wchar
check -fshort-wchar -funsigned-char
check -funsigned-char -fsigned-char -fshort-wchar
check -fshort-wchar -fno-short-wchar -fsigned-char -funsigned-char
check -funsigned-char -fno-unsigned-char
check -fsigned-char -fno-signed-char
echo 'Character mode checks passed'
