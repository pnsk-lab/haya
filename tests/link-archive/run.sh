#!/bin/sh
# Mix host PIC objects and Haya objects in one archive. The leaf appears
# before its caller, and only a weak reference asks for the optional member.
set -eu
ulimit -c 0
HAYA=${HAYA:-./haya}
CC=${CC:-cc}
AR=${AR:-ar}
out=build/link-archive
mkdir -p "$out"

cat > "$out/main.c" <<'EOF'
extern int bridge(int);
extern int optional(void) __attribute__((weak));
static int bias = 11;
int common;                       /* a real definition in libparts.a wins */
__attribute__((weak)) int scale = -1;
int main(void) {
    if (common != 73 || scale != 5) return 1;
    if (bridge(bias) != 59) return 2;
#ifdef WHOLE
    if (!optional || optional() != 20) return 3;
#else
    if (optional) return 4;
#endif
    return 0;
}
EOF
cat > "$out/bridge.c" <<'EOF'
extern int leaf(int);
static int bias = 4;
int scale = 5;
int bridge(int x) { return leaf(x) + bias; }
EOF
echo 'extern int scale; int leaf(int n) { return n * scale; }' > "$out/leaf.c"
echo 'int common = 73;' > "$out/override.c"
echo 'int optional(void) { return 20; }' > "$out/optional.c"
echo 'int callback(int n) { return n + 3; }' > "$out/callback.c"

"$CC" -fPIC -fcommon -c "$out/main.c" -o "$out/main.o"
"$CC" -fPIC -fcommon -DWHOLE -c "$out/main.c" -o "$out/whole.o"
"$CC" -fPIC -c "$out/leaf.c" -o "$out/leaf.o"
"$HAYA" -c "$out/bridge.c" -o "$out/a_very_long_archive_member_name.o"
"$HAYA" -c "$out/override.c" -o "$out/override.o"
"$HAYA" -c "$out/optional.c" -o "$out/optional.o"
"$HAYA" -c "$out/callback.c" -o "$out/callback.o"

set -- "$out/leaf.o" "$out/optional.o" "$out/a_very_long_archive_member_name.o" \
    "$out/override.o" "$out/callback.o"
"$AR" rcs "$out/libparts.a" "$@"
"$AR" rcS "$out/no-index.a" "$@"
"$CC" -no-pie "$out/main.o" "$out/libparts.a" -o "$out/host"
"$HAYA" "$out/main.o" -L"$out" -lparts -o "$out/native"
"$HAYA" "$out/main.o" "$out/no-index.a" -o "$out/no-index"
"$HAYA" "$out/whole.o" -Wl,--whole-archive "$out/libparts.a" -Wl,--no-whole-archive -o "$out/whole"
# A partial link has to leave common tentative until the final link.
"$HAYA" -r "$out/main.o" "$out/a_very_long_archive_member_name.o" -o "$out/pair.o"
"$HAYA" "$out/pair.o" "$out/libparts.a" -o "$out/partial"
"$CC" -no-pie "$out/pair.o" "$out/libparts.a" -o "$out/partial-host"
# The earlier DSO supplies bridge and requests callback. Its weak optional
# reference must not extract another archive member.
cat > "$out/dso.c" <<'EOF'
extern int callback(int);
extern int optional(void) __attribute__((weak));
int bridge(int n) { return optional ? optional() : callback(n); }
EOF
echo 'int bridge(int); int main(void) { return bridge(8) != 11; }' > "$out/call.c"
"$CC" -shared -fPIC "$out/dso.c" -o "$out/first.so"
"$HAYA" "$out/call.c" "$out/first.so" "$out/libparts.a" -o "$out/mixed"

# A protected declaration must select the archive's bridge despite the
# preceding DSO. A hidden weak fallback does not extract an archive member.
cat > "$out/protected.c" <<'EOF'
int bridge(int) __attribute__((visibility("protected")));
int optional(void) __attribute__((weak, visibility("hidden")));
int main(void) { return optional ? optional() : bridge(8) != 44; }
EOF
"$HAYA" -fPIE -pie "$out/protected.c" "$out/first.so" "$out/libparts.a" -o "$out/protected"
if "$HAYA" -fPIE -pie "$out/protected.c" "$out/first.so" -o "$out/bad" 2>"$out/undefined"; then
    echo 'accepted protected import from a shared object' >&2
    exit 1
fi
grep -q 'undefined reference.*bridge' "$out/undefined"

for name in host native no-index whole partial partial-host mixed protected; do
    timeout 5 "$out/$name"
done

# Check failures are diagnosed instead of silently selecting a definition
# or reading the broken archive as an empty one.
if "$HAYA" "$out/main.o" "$out/override.o" "$out/override.o" "$out/libparts.a" \
    -o "$out/bad" 2>"$out/duplicate.log"; then
    echo 'accepted duplicate strong symbols' >&2
    exit 1
fi
grep -q 'multiple definition.*common' "$out/duplicate.log"
printf '!<arch>\ntruncated' > "$out/truncated.a"
if "$HAYA" "$out/main.o" "$out/libparts.a" "$out/truncated.a" \
    -o "$out/bad" 2>"$out/truncated.log"; then
    echo 'accepted a truncated archive' >&2
    exit 1
fi
grep -q 'malformed archive' "$out/truncated.log"
echo "archive linking passed"
