#!/bin/sh
# Compile to fresh paths and require the expected exit status and no output.
set -eu
ulimit -c 0
HAYA=${HAYA:-./haya}
d=build/execution
mkdir -p "$d"
total=0
failed=0
test_one() {
    file=$1
    shift
    src=${file#tests/}
    name=${src%/*}-${src##*/}
    result=$d/$name.exe
    status=0
    if "$HAYA" "$file" "$@" -o "$result"; then
        timeout 10 "$result" >"$result.stdout" || status=$?
        if [ "$status" != 0 ] || [ -s "$result.stdout" ]; then
            printf 'FAIL %s %s (status %s)\n' "$file" "$*" "$status" >&2
            cat "$result.stdout" >&2
            failed=$((failed + 1))
        fi
    else
        printf 'FAIL compiling %s %s\n' "$file" "$*" >&2
        failed=$((failed + 1))
    fi
    total=$((total + 1))
}
for opt in -O0 -O2; do
    for file in tests/lang/*.c tests/pp/*.c; do
        test_one "$file" "$opt" -std=c11
        test_one "$file" "$opt" -std=c11 -static
    done
    for file in tests/headers/*.c tests/atomic/*.c tests/extensions/*.c; do
        test_one "$file" "$opt" -lm -pthread
    done
    for file in tests/math/*.c; do
        test_one "$file" "$opt" -lm
        test_one "$file" "$opt" -static -lm
    done
    for file in tests/rt/*.c; do
        test_one "$file" "$opt" -static
    done
done
printf 'C execution  %s passed, %s failed\n' "$((total - failed))" "$failed"
[ "$failed" -eq 0 ]
