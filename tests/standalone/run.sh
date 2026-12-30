#!/bin/sh
# Exercise only the distributed executable, away from its resource tree.
set -eu
root=$PWD
d=build/standalone
mkdir -p "$d"
cp "${HAYA:-./haya}" "$d/haya"
cd "$d"
haya() { env -i PATH= ./haya "$@"; }
[ "$(haya --print-resource-dir)" = '@haya' ]
haya -static "$root/examples/hello.c" -o hello
[ "$(./hello)" = 'こんにちは、世界！' ]
[ "$(./hello Haya)" = 'こんにちは、Haya！' ]
haya -static "$root/examples/stats.c" -lm -lm -o stats
[ "$(printf '2 4 4 4 5 5 7 9\n' | ./stats)" = 'n=8 mean=5.000000 stddev=2.000000' ]
if printf '1 abc 3\n' | ./stats >out 2>err; then exit 1; fi
grep -q 'expected' err
haya -c "$root/examples/primes/main.c" "$root/examples/primes/sieve.c"
haya -r main.o sieve.o -o both.o
haya -static both.o -o primes
[ "$(./primes 1)" = 'pi(1) = 0' ]
[ "$(./primes 2)" = 'pi(2) = 1' ]
[ "$(./primes 3)" = 'pi(3) = 2' ]
[ "$(./primes 1000000)" = 'pi(1000000) = 78498' ]
if ./primes -1 >out 2>err; then exit 1; fi
grep -q 'usage:' err
haya -static "$root/examples/primes/main.c" "$root/examples/primes/sieve.c" -s -o stripped
[ "$(./stripped 100)" = 'pi(100) = 25' ]
for image in haya hello stats primes stripped; do
    readelf -Wl "$image" >segments
    if grep -Eq 'INTERP|DYNAMIC|RWE' segments; then
        echo "Unexpected segment in $image" >&2
        exit 1
    fi
    grep -Eq 'GNU_STACK.*RW ' segments
done
printf 'Standalone executable, static linkage and examples passed\n'
