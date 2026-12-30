#!/usr/bin/env python3
"""Compare generated C11 programs. Replay one case with --seed N --cases 1."""

import argparse
import os
from pathlib import Path
from random import Random
import shlex
from subprocess import PIPE, CalledProcessError, TimeoutExpired, run
from tempfile import TemporaryDirectory

BUILD = Path("build/differential")

HEADER = """#include <stdint.h>
#include <stdio.h>
typedef uint32_t W;
typedef unsigned long long U;
typedef struct { W v[8]; U sum; int bias; } State;
typedef State (*Trial)(State, W, W);
"""

MAIN = """
int main(void) {
    static volatile W input[] = {0, 1, 0x80000000u, 0xffffffffu};
    for (unsigned n = 0; n < sizeof cases / sizeof cases[0]; ++n) {
        for (unsigned j = 0; j < 4; ++j) {
            W x = input[j], y = input[3-j];
            State s = {{x, y, 47, 8191, x-y, x+y, x^y, ~x}, ((U)x << 32) | y, -73};
            s = cases[n](s, x, y);
            printf("%016llx %d", s.sum, s.bias);
            for (unsigned k = 0; k < 8; ++k)
                printf(" %08lx", (unsigned long)s.v[k]);
            putchar('\\n');
        }
    }
    return 0;
}
"""


def trial(seed):
    rng = Random(seed)
    pick = rng.choice

    def expr(depth):
        # Every subtree has unsigned type of at least 32 bits. Mask shifts,
        # force nonzero divisors and keep signed conversions in range.
        if not depth:
            return pick(["x", "y", "i", "*p", "*q", "s.sum", "(W)s.bias",
                         "0xffffffffu", f"0x{rng.getrandbits(64):x}ull"])
        a = expr(depth - 1)
        op = pick("+ - * / % << >> ^ | & + * ^ - cast cast signed test".split())
        if op == "cast":
            ty = pick(["W", "U", "unsigned short", "unsigned char"])
            if ty in ("W", "U"):
                return f"(({ty})({a}))"
            return f"((W)({ty})({a}))"
        if op == "signed":
            ty = pick(["signed char", "short", "int", "long"])
            return f"((U)({ty})((int)({a} & 127u) - 64))"
        b = expr(depth - 1)
        if op in ("/", "%"):
            b = f"({b} | 1u)"
        elif op in ("<<", ">>"):
            b = f"({b} & 31u)"
        elif op == "test":
            cond = pick(["<", "!=", ">=", "&&", "||"])
            return f"(({a} {cond} {b}) ? {expr(0)} : {expr(0)})"
        return f"({a} {op} {b})"

    # Aliasing p and q is intentional. Generated expressions only read state.
    return f"""
static State case_{seed}(State s, W x, W y) {{
    for (W i = 0; i < 31; ++i) {{
        W *p = s.v + ((i + x) & 7u), *q = &s.v[(i ^ y) & 7u];
        U t = {expr(3)};
        if (s.bias {pick(['<', '>='])} (int)(t & 255u) - 128 && {expr(2)})
            *p {pick(['+=', '^=', '-='])} (W){expr(3)};
        else
            *q {pick(['-=', '^=', '+='])} (W){expr(3)};
        s.sum = (s.sum << 7) ^ (s.sum >> 57) ^ t ^ {expr(2)};
        s.bias = (int)({expr(2)} & 32767u) - 16384;
        x += *p ^ (W)t;
        if ((x ^ y) & 1u) continue;
        y ^= *q + (W)s.sum;
    }}
    s.v[0] ^= x;
    s.v[1] += y;
    return s;
}}
"""


def variants():
    cc = shlex.split(os.environ.get("CC", "cc")) + ["-std=c11", "-pedantic-errors"]
    haya = shlex.split(os.environ.get("HAYA", "./haya")) + ["-std=c11"]
    return {
        "cc-o0": cc + ["-O0"],
        "cc-o2": cc + ["-O2"],
        "cc-ubsan": cc + ["-O0", "-fsanitize=undefined", "-fno-sanitize-recover=all"],
        "haya-o0": haya + ["-O0"],
        "haya": haya,
        "haya-static-o0": haya + ["-static", "-O0"],
        "haya-static": haya + ["-static"],
    }


def compare(seed, count, compilers, folder):
    seeds = range(seed, seed + count)
    source = BUILD / f"cases-{seed}-{count}.c"
    names = ", ".join(f"case_{i}" for i in seeds)
    source.write_text(HEADER + "".join(map(trial, seeds))
                      + "static Trial cases[] = {" + names + "};\n" + MAIN)
    expected = None
    for name, command in compilers.items():
        exe = folder / name
        try:
            run([*command, source, "-o", exe], check=True, timeout=60)
            out = run([exe], stdout=PIPE, check=True, timeout=10)
        except (CalledProcessError, TimeoutExpired, OSError) as error:
            raise SystemExit(f"{name} failed on {source}\n{error}") from error
        rows = out.stdout.splitlines()
        if len(rows) != 4 * count:
            raise SystemExit(f"{name} produced {len(rows)} lines for {source}")
        if expected is None:
            expected = rows
            continue
        for n, (a, b) in enumerate(zip(expected, rows)):
            if a != b:
                raise SystemExit(
                    f"{source}, case_{seed + n // 4}, input {n % 4}\n"
                    f"cc-o0  {a!r}\n{name}  {b!r}\n"
                    f"Replay with --seed {seed + n // 4} --cases 1")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seed", type=int, default=9137, help="first seed (default 9137)")
    parser.add_argument("--cases", type=int, default=32, help="number of seeds (default 32)")
    args = parser.parse_args()
    if args.seed < 0 or args.cases <= 0:
        parser.error("--seed must be nonnegative and --cases positive")
    compilers = variants()
    BUILD.mkdir(parents=True, exist_ok=True)
    # Bound the work per compiler invocation even on long randomized runs.
    for offset in range(0, args.cases, 64):
        with TemporaryDirectory(dir=BUILD) as folder:
            compare(args.seed + offset, min(args.cases - offset, 64), compilers, Path(folder))
    print(f"Differential C11  {args.cases} seeds × 4 inputs × {len(compilers)} builds passed")


if __name__ == "__main__":
    main()
