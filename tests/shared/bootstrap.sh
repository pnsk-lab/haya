#!/bin/sh
# Run from a freshly self-hosted Haya tree after "make CC=false self".
set -eu
export LC_ALL=C
HAYA=$(command -v "${HAYA:-./haya}")
d=build/shared-bootstrap
mkdir -p "$d"
cat > "$d/cli.c" <<'C'
int haya_main(int, char **);
int main(int argc, char **argv) { return haya_main(argc, argv); }
C
(
    export PATH= HAYA_HOME=
    "$HAYA" -shared -fPIC -Wl,-soname,libhaya.so,-z,defs -Dmain=haya_main \
        -DHAYA_BUNDLED src/*.c build/resources.o -o "$d/libhaya.so"
    "$HAYA" -fPIE -pie "$d/cli.c" -L"$d" -lhaya '-Wl,-rpath,$ORIGIN' -o "$d/driver"
    "$d/driver" -static -DHAYA_BUNDLED src/*.c build/resources.o -o "$d/rebuilt"
)
cmp "$HAYA" "$d/rebuilt"
echo 'PIE driver with a shared Haya compiler reproduced the static binary byte for byte.'
