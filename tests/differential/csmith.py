#!/usr/bin/env python3
"""Compare Haya and a host compiler on Csmith programs, one seed at a time."""

import argparse
import os
from pathlib import Path
import re
import resource
import shlex
import shutil
import subprocess
import tempfile

BUILD = Path("build/csmith")


def execute(command, timeout, skip_timeout=False, cwd=None):
    try:
        proc = subprocess.run(command, check=True, cwd=cwd, stdin=subprocess.DEVNULL,
                              stdout=subprocess.PIPE, timeout=timeout)
    except subprocess.TimeoutExpired:
        if skip_timeout:
            return None
        raise
    return proc.stdout


def trial(seed, args, compilers, folder):
    flags = []
    if args.strict_float:
        flags = ["--float", "--strict-float", "--max-funcs", "6", "--max-block-depth", "3",
                 "--max-block-size", "3", "--no-jumps"]
    # Csmith creates platform.info in its working directory.
    program = execute([args.csmith, "--concise", *flags, "--seed", str(seed)], 15, True, folder)
    if program is None:
        return "generation timeout"
    if args.strict_float:
        # Csmith 2.3.0 passes float * to a helper that expects char *.
        # GCC 14 requires the explicit conversion to inspect object bytes.
        program = re.sub(rb"(transparent_crc_bytes\s*\(\s*)&", rb"\1(char *)&", program)
    src = folder / "program.c"
    src.write_bytes(program)
    expected = None
    for name, cc in compilers.items():
        exe = folder / name
        execute([*cc, "-w", "-std=c11", "-I", args.include, src, "-lm", "-o", exe], 30)
        if name == "ubsan":
            checked = subprocess.run([exe], stdin=subprocess.DEVNULL, timeout=args.timeout,
                                     stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            if checked.returncode and b"runtime error:" in checked.stderr:
                return "UBSan reported undefined behavior in the reference"
            checked.check_returncode()
            out = checked.stdout
        else:
            # Long random loops can time out on the reference. A Haya timeout is a failure.
            out = execute([exe], args.timeout, expected is None)
        if out is None:
            return "reference timeout"
        if expected is None:
            if not re.fullmatch(rb"checksum = [0-9A-F]+\n", out):
                raise ValueError(f"unexpected reference output {out[:100]!r}")
            expected = out
        elif expected != out:
            raise ValueError(f"{name} gave {out[:100]!r}, reference gave {expected!r}")
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--csmith", default=os.environ.get("CSMITH", "csmith"))
    parser.add_argument("--include", type=Path, default=Path("/usr/include/csmith"),
                        help="directory containing csmith.h")
    parser.add_argument("--strict-float", action="store_true",
                        help="generate bounded strict-float programs and check the reference with UBSan")
    parser.add_argument("--ubsan", action="store_true",
                        help="exclude reference programs that trigger UBSan")
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--cases", type=int, default=16)
    parser.add_argument("--timeout", type=int, default=3, help="seconds per executable")
    args = parser.parse_args()
    if args.seed < 0 or args.cases < 1 or args.timeout < 1:
        parser.error("expected a nonnegative seed and positive case count and timeout")
    if not (args.include / "csmith.h").is_file():
        parser.error("specify the directory containing csmith.h with --include")
    generator = shutil.which(args.csmith)
    if not generator:
        parser.error("specify the Csmith program with --csmith")
    args.csmith = Path(generator).resolve()
    haya = shlex.split(os.environ.get("HAYA", "./haya"))
    compilers = {"reference": [*shlex.split(os.environ.get("CC", "cc")), "-O0"]}
    if args.ubsan or args.strict_float:
        compilers["ubsan"] = [*compilers["reference"], "-fsanitize=undefined,float-cast-overflow",
                              "-fno-sanitize-recover=all"]
    compilers.update({
        "haya-o0": [*haya, "-O0"],
        "haya-o2": [*haya, "-O2"],
        "haya-static": [*haya, "-O2", "-static"],
    })
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    BUILD.mkdir(parents=True, exist_ok=True)
    passed = 0
    for seed in range(args.seed, args.seed + args.cases):
        with tempfile.TemporaryDirectory(dir=BUILD) as tmp:
            try:
                skipped = trial(seed, args, compilers, Path(tmp))
            except (subprocess.SubprocessError, OSError, ValueError) as error:
                src = Path(tmp) / "program.c"
                if src.exists():
                    target = BUILD / f"case-{seed}.c"
                    src.replace(target)
                    print(f"Preserved {target}")
                raise SystemExit(f"Csmith seed {seed} failed\n{error}") from error
            if skipped:
                print(f"Skipping Csmith seed {seed} ({skipped})")
            else:
                passed += 1
    if not passed:
        raise SystemExit("No completed reference programs")
    print(f"Csmith {passed}/{args.cases} programs matched in all three Haya modes.")


if __name__ == "__main__":
    main()
