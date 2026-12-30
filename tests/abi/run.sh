#!/bin/sh
# From the project root, run tests/abi/run.sh [integer floating ...].
# CC links every pair. HAYA_LINK=1 also links each pair using Haya.
set -eu
ulimit -c 0
HAYA=${HAYA:-./haya}
CC=${CC:-cc}
HAYA_LINK=${HAYA_LINK:-0}
case $HAYA_LINK in
    0) linkers=cc ;;
    1) linkers="cc haya" ;;
    *) echo 'HAYA_LINK must be 0 or 1' >&2; exit 2 ;;
esac
for tool in "$CC" "$HAYA" timeout; do
    command -v "$tool" >/dev/null || { echo "Cannot find $tool" >&2; exit 2; }
done
mkdir -p build/abi
if [ "$#" -eq 0 ]; then set -- tests/abi/*.c; fi

# Build each translation unit separately so host optimization cannot
# inline calls across the ABI boundary or propagate values between them.
compile_cc() { "$CC" -std=c11 -O2 -c "$@"; }
compile_haya() { "$HAYA" -c "$@"; }

link_and_run() {
    exe="$base.$1"
    if [ "$1" = cc ]; then
        "$CC" -no-pie "$base.caller.o" "$base.callee.o" -o "$exe" || return 1
    else
        "$HAYA" "$base.caller.o" "$base.callee.o" -o "$exe" || return 1
    fi
    if timeout 5 "$exe"; then return 0; else status=$?; fi
    if [ "$status" -lt 120 ]; then
        printf '%s:%d: check failed\n' "$source" "$status" >&2
    else
        echo "$exe exited with status $status" >&2
    fi
    return 1
}

passed=0
failed=0
for spec do
    name=${spec##*/}
    name=${name%.c}
    source="tests/abi/$name.c"
    [ -f "$source" ] || { echo "Unknown ABI case $spec" >&2; exit 2; }
    for role in caller callee; do
        base="build/abi/$name.haya-$role"
        if [ "$role" = caller ]; then
            caller=compile_haya callee=compile_cc
        else
            caller=compile_cc callee=compile_haya
        fi
        if ! "$caller" -DABI_CALLER "$source" -o "$base.caller.o" ||
           ! "$callee" "$source" -o "$base.callee.o"; then
            echo "FAIL $name (Haya $role, compilation)" >&2
            failed=$((failed+1))
            continue
        fi
        for linker in $linkers; do
            if link_and_run "$linker"; then
                passed=$((passed+1))
            else
                echo "FAIL $name (Haya $role, $linker link)" >&2
                failed=$((failed+1))
            fi
        done
    done
done
echo "SysV ABI  $passed passed, $failed failed"
[ "$failed" -eq 0 ]
