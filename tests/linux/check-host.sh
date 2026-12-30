#!/bin/bash
# Exercise the Linux HOSTCC driver without kernel sources.
set -euo pipefail
base=$(cd -- "$(dirname -- "$0")" && pwd)
driver=${HAYA_HOSTCC:-$base/../../tools/haya-host}
out=$(mktemp -d "${TMPDIR:-/tmp}/haya-host-check.XXXXXX")
trap 'rm -rf -- "$out"' EXIT
"$driver" --version | grep -q 'Haya'
mkdir "$out/headers"
cat >"$out/headers/example.h" <<'C'
#include <elf.h>
#define EXPECTED_MACHINE EM_X86_64
C
cat >"$out/local.h" <<'C'
#define ELF_MAGIC_LEN SELFMAG
C
cat >"$out/reader.c" <<'C'
#include <stdio.h>
#include <string.h>
#include <example.h>
#include "local.h"
#if !defined(__HAYA__) || !defined(__GNUC__)
#error Expected Haya with GNU-compatible headers
#endif
#if defined(EXPECT_GNU) && __GNUC__ != EXPECT_GNU
#error Unexpected GNU header dialect
#endif
int main(int argc, char **argv) {
    Elf64_Ehdr eh;
    FILE *f = argc ? fopen(argv[0], "rb") : NULL;
    if (!f || fread(&eh, sizeof eh, 1, f) != 1) return 1;
    fclose(f);
    return memcmp(eh.e_ident, ELFMAG, ELF_MAGIC_LEN) || eh.e_machine != EXPECTED_MACHINE;
}
C
# Use an empty PATH for compilation and linking, including objtool-style
# dependency switches, large-file macros and debug options.
compile() {
    PATH= C_INCLUDE_PATH="$out/missing:$out/headers" "$driver" "$@"
}
compile -Werror -Wstrict-prototypes -Wmissing-prototypes -ggdb3 -std=gnu99 \
    -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 -Wp,-MD,"$out/full.d" -Wp,-MT,probe.o \
    -c "$out/reader.c" -o "$out/reader.o"
grep -Fq 'probe.o:' "$out/full.d"
grep -Fq "$out/headers/example.h" "$out/full.d"
compile "$out/reader.o" -o "$out/reader"
"$out/reader"
KERNELVERSION=6.18.0 HAYA_GNU_DIALECT= compile -DEXPECT_GNU=8 -Wl,--fatal-warnings \
    -Wp,-MMD,"$out/local.d" "$out/reader.c" -o "$out/linked"
grep -Fq "$out/linked:" "$out/local.d"
grep -Fq "$out/local.h" "$out/local.d"
if grep -Fq "$out/headers/example.h" "$out/local.d"; then
    echo "System header in -MMD output" >&2
    exit 1
fi
"$out/linked"
for option in -Whaya-invalid-warning -fhaya-invalid-option -Wl,--haya-invalid-linker-flag; do
    if compile -Werror "$option" -x c -c /dev/null -o /dev/null 2>"$out/error"; then
        echo "Unsupported host option succeeded ($option)" >&2
        exit 1
    fi
    test -s "$out/error"
done
echo "Haya Linux HOSTCC checks passed."
