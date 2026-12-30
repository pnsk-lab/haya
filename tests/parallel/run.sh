#!/bin/sh
# Compare independent builds from the same source paths, including DWARF.
set -eu
ulimit -c 0
HAYA=${HAYA:-./haya}
AR=${AR:-ar}
case "$HAYA" in /*) ;; *) HAYA="$PWD/$HAYA" ;; esac
case ${HAYA_HOME:-} in ''|/*) ;; *) export HAYA_HOME="$PWD/$HAYA_HOME" ;; esac
mkdir -p build/parallel/reference
cd build/parallel
run() { timeout 10 "$HAYA" "$@"; }
reject() {
    status=0
    run "$@" </dev/null >out 2>err || status=$?
    if [ "$status" != 1 ] || ! grep -q 'error:' err; then
        echo "Expected compiler error for $* (exit $status)" >&2
        cat err >&2
        exit 1
    fi
}

# Each worker must get a fresh preprocessor and independent internal symbols.
cat >common.h <<'END'
#pragma once
#include <stdint.h>
_Static_assert(__COUNTER__ == 0, "stale macro state");
extern uint32_t trace;
__attribute__((constructor)) static void init(void) { trace = 10 * trace + N; }
static int next(void) { static int i = N; return i++; }
END
for n in 1 2 3 4 5; do
    cat >"p$n.c" <<END
#define N $n
#include "common.h"
#include "common.h"
_Static_assert(__COUNTER__ == 1, "unexpected include");
int p$n(void) { return next(); }
END
done
cat >main.c <<'END'
#include <stdint.h>
uint32_t trace;
int p1(void), p2(void), p3(void), p4(void), p5(void);
int main(void) {
    if (trace != 12345) return 1;
    for (int i = 0; i < 2; i++)
        if (p1()+p2()+p3()+p4()+p5() != 15 + 5*i) return 2;
    return 0;
}
END
set -- main.c p1.c p2.c p3.c p4.c p5.c
run --stats "$@" -o serial 2>serial.log
run --stats -j3 "$@" -o parallel 2>parallel.log
cmp serial parallel
timeout 5 ./parallel
for log in serial parallel; do
    grep -Eo '6 sources, [1-9][0-9]* tokens' "$log.log" >"$log.count"
done
cmp serial.count parallel.count
grep -Eq '[1-9][0-9]* KiB largest worker arena' parallel.log
run -static -g "$@" -o serial
run -j 2 -static -g "$@" -o parallel
cmp serial parallel
timeout 5 ./parallel

# A large section and repeated runs exercise storage and scheduling boundaries.
echo 'unsigned char data[131072] = {1, [131071]=2};' >large.c
run -r -g -MD -MF serial.d "$@" large.c -o serial.o
for jobs in 1 2 4 8; do
    run -j"$jobs" -r -g -MD -MF parallel.d "$@" large.c -o parallel.o
    cmp serial.o parallel.o
    cmp serial.d parallel.d
done
run -g -c -MMD -MP "$@"
run -g -S "$@"
for f do mv "${f%.c}.o" "${f%.c}.s" "${f%.c}.d" reference/; done
run -j 3 -g -c -MMD -MP "$@"
run -j4 -g -S "$@"
for f do
    for suffix in o s d; do
        name=${f%.c}.$suffix
        cmp "reference/$name" "$name"
    done
done
grep -q 'common.h:' p4.d

# Ordered archive extraction and init_array slots across C, ELF and ar.
"$AR" rcs libthird.a p3.o
run -g main.c p1.c p2.o libthird.a p4.c p5.c -o serial
run -j2 -g main.c p1.c p2.o libthird.a p4.c p5.c -o parallel
cmp serial parallel
timeout 5 ./parallel
reject -j2 libthird.a main.c p1.c p2.o p4.c p5.c -o wrong-order
grep -q 'p3' err

# Streaming modes and stdin keep their usual behavior when -j is supplied.
for flag in -E -MM; do
    run "$flag" "$@" >serial.txt
    run -j3 --stats "$flag" "$@" >parallel.txt 2>fallback.log
    cmp serial.txt parallel.txt
    if grep -q 'worker arena' fallback.log; then exit 1; fi
done
run -j3 --stats main.c - p2.c p3.c p4.c p5.c -o stream <p1.c 2>fallback.log
if grep -q 'worker arena' fallback.log; then exit 1; fi
timeout 5 ./stream
run -j128 -fsyntax-only "$@"
for count in 0 -1 129 1x 2.0 999999999999999999999; do
    reject -j"$count" -fsyntax-only "$@"
done
reject -j

# Finish order must not reorder diagnostics, including their source excerpts.
echo '#warning worker_warning' >warning.c
cat >second.c <<'END'
#warning second_begin
#include "warning.c"
int valid(void) { return 42; }
#warning second_end
END
echo '#warning third_file' >third.c
run -fsyntax-only warning.c second.c third.c 2>serial.err
test "$(grep -c 'warning:' serial.err)" -eq 5
for jobs in 2 3; do
    run -j"$jobs" -fsyntax-only warning.c second.c third.c 2>ordered.err
    cmp serial.err ordered.err
done

run -j3 "$@" warning.c -o warned 2>warning.log
test "$(grep -c 'warning:.*worker_warning' warning.log)" -eq 1
reject -Werror -j2 "$@" warning.c -o "werror-$$"
grep -q 'worker_warning' err
test ! -e "werror-$$"
echo '#error broken_unit' >broken.c
reject -j3 p1.c broken.c p2.c main.c p3.c p4.c p5.c -o "failed-$$"
grep -q 'broken_unit' err
test ! -e "failed-$$"

# The parent must know about headers opened only in the workers.
cp common.h reference/header
ln -f common.h alias
reject -j3 "$@" -o alias
grep -q 'overwrite' err
cmp common.h reference/header
# An earlier output can alias a header read only by the next source file.
echo 'int early;' >early.c
echo '#include "late.h"' >late.c
echo 'int late;' >late.h
cp late.h reference/late
ln -f late.h early.o
for jobs in 1 2; do
    reject -j"$jobs" -c early.c late.c
    grep -q 'overwrite' err
    cmp late.h reference/late
done
echo 'Parallel compilation checks passed'
