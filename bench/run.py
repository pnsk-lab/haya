#!/usr/bin/env python3
"""Compare complete Haya and system compiler invocations on a generated C workload."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import shlex
from statistics import median
import subprocess
import tempfile
import time


def workload(count, rounds):
    """Produce one deterministic translation unit. All arithmetic is unsigned."""
    parts = ["""extern int printf(const char *, ...);
struct tally { unsigned total, picked; };
#define SAMPLE(a, i) ((a)[(i) & 7u])
#define SCALE(x, w) (((x) * (w)) & 1023u)
"""]
    for k in range(count):
        rates = ", ".join(f"{1 + (37 * k + 29 * j) % 127}u" for j in range(4))
        op = ("+=", "^=", "-=")[k % 3]
        parts.append(f"""
unsigned stage_{k}(const unsigned *a, unsigned seed) {{
    struct tally t = {{seed + {k}u, 0u}};
    unsigned rates[4] = {{{rates}}};
    for (unsigned i = 0; i < 8u; ++i) {{
        unsigned raw = SAMPLE(a, i + {k % 8}u);
        unsigned v = SCALE(raw, rates[i & 3u]);
        if (v > {128 + (67 * k) % 768}u) {{
            t.total {op} v * {1 + (19 * k) % 251}u;
            ++t.picked;
        }} else {{
            t.total += raw >> {1 + k % 15}u;
        }}
    }}
    return t.total + t.picked;
}}
""")
    parts.append(f"""
int main(void) {{
    unsigned a[8] = {{3u, 7u, 17u, 31u, 47u, 71u, 101u, 131u}};
    unsigned sum = 1234567u;
    for (unsigned r = 0; r < {rounds}u; ++r) {{
        SAMPLE(a, r) = sum + r;
""")
    parts.extend(f"        sum = stage_{k}(a, sum);\n" for k in range(count))
    parts.append('    }\n    printf("%u\\n", sum);\n    return 0;\n}\n')
    return "".join(parts).encode("ascii")


def invoke(cmd, timeout=120):
    start = time.perf_counter_ns()
    run = subprocess.run(cmd, capture_output=True, timeout=timeout)
    elapsed = time.perf_counter_ns() - start
    if run.returncode:
        error = run.stderr.decode(errors="replace").strip()
        raise RuntimeError(f"{shlex.join(cmd)} exited {run.returncode}\n{error}")
    return elapsed, run.stdout


def cpu_name():
    try:
        for line in Path("/proc/cpuinfo").read_text().splitlines():
            if line.startswith("model name"):
                return line.split(":", 1)[1].strip()
    except OSError:
        pass
    return platform.machine()


def benchmark(args, folder):
    source = workload(args.functions, args.rounds)
    (folder / "tiny.c").write_text("int main(void) { return 0; }\n")
    (folder / "series.c").write_bytes(source)
    result = {
        "platform": platform.platform(), "cpu": cpu_name(),
        "python": platform.python_version(), "reps": args.reps,
        "functions": args.functions, "rounds": args.rounds,
        "lines": source.count(b"\n"), "bytes": len(source),
        "sha256": hashlib.sha256(source).hexdigest(), "compilers": {},
    }
    drivers = {
        "Haya": (os.getenv("HAYA", "./haya"), [], []),
        "cc": (os.getenv("CC", "cc"), [f"-O{args.cc_opt}", "-fno-pie"], ["-no-pie"]),
    }
    commands = {}
    checksum = None
    for name, (driver, flags, ldflags) in drivers.items():
        argv = shlex.split(driver)
        if not argv:
            raise ValueError(f"Empty command for {name}")
        try:
            version = invoke(argv + ["--version"])[1].decode(errors="replace").splitlines()[0]
        except (RuntimeError, IndexError):
            version = "unknown"
        info = result["compilers"][name] = {
            "command": shlex.join(argv + flags), "link_flags": ldflags,
            "version": version, "samples_ns": {"tiny": [], "series": [], "run": []},
        }
        commands[name] = {}
        # Warm up and verify the very same objects used by the runtime trials.
        for case in ("tiny", "series"):
            src = str(folder / f"{case}.c")
            exe = str(folder / f"{name}-{case}")
            obj = exe + ".o"
            cmd = argv + flags + ["-c", src, "-o", obj]
            commands[name][case] = cmd
            invoke(cmd)
            invoke(argv + ldflags + [obj, "-o", exe])
            output = invoke([exe])[1]
            if case == "series":
                if not output.endswith(b"\n") or not output[:-1].isdigit():
                    raise RuntimeError(f"{name} produced invalid output: {output[:80]!r}")
                if checksum is not None and output != checksum:
                    raise RuntimeError(f"Different checksums: Haya={checksum!r}, cc={output!r}")
                checksum = output
                info["object_bytes"] = Path(obj).stat().st_size
                commands[name]["run"] = [exe]
    result["checksum"] = int(checksum)

    # Alternate first runner on every trial to reduce bias from background load.
    for case in ("tiny", "series", "run"):
        for i in range(args.reps):
            for name in (reversed(drivers) if i % 2 else drivers):
                # Timed waitpid polling in Python can add 1 ms to short commands.
                elapsed, output = invoke(commands[name][case], timeout=None)
                if case == "run" and output != checksum:
                    raise RuntimeError(f"Unstable checksum from {name} on trial {i + 1}")
                result["compilers"][name]["samples_ns"][case].append(elapsed)
    return result


def report(data):
    print(f"{data['cpu']} | {data['platform']}")
    for name, info in data["compilers"].items():
        print(f"{name}: {info['command']} ({info['version']})")
    print(f"{data['functions']} functions, {data['rounds']} rounds, "
          f"{data['lines']:,} lines, {data['bytes']:,} bytes, checksum {data['checksum']} OK")
    print(f"Warm wall-clock medians over {data['reps']} runs per case")
    print("Compiler   tiny -c ms   series -c ms    MiB/s   object KiB     run ms")
    for name, info in data["compilers"].items():
        ms = {k: median(v) / 1e6 for k, v in info["samples_ns"].items()}
        speed = data["bytes"] / 2**20 * 1000 / ms["series"]
        print(f"{name:8} {ms['tiny']:12.3f} {ms['series']:14.3f} {speed:8.2f} "
              f"{info['object_bytes']/1024:12.1f} {ms['run']:10.3f}")


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.ArgumentDefaultsHelpFormatter)
    parser.add_argument("--functions", type=int, default=256, help="generated processing stages")
    parser.add_argument("--rounds", type=int, default=1024, help="iterations of the C workload")
    parser.add_argument("--reps", type=int, default=5, help="measured runs per case")
    parser.add_argument("--cc-opt", choices=tuple("0123s"), default="0", help="cc optimization level")
    parser.add_argument("--json", type=Path, help="save metadata and raw timings")
    parser.add_argument("--keep", type=Path, help="keep all artifacts in this new directory")
    args = parser.parse_args()
    if not all(0 < n < 2**32 for n in (args.functions, args.rounds, args.reps)):
        parser.error("functions, rounds and reps must be positive 32-bit integers")
    os.environ.update(LC_ALL="C", CCACHE_DISABLE="1")
    try:
        if args.keep:
            args.keep.mkdir(parents=True)
            data = benchmark(args, args.keep.resolve())
        else:
            Path("build").mkdir(exist_ok=True)
            with tempfile.TemporaryDirectory(prefix="bench-", dir="build") as tmp:
                data = benchmark(args, Path(tmp).resolve())
        if args.json:
            args.json.write_text(json.dumps(data, indent=2) + "\n")
        report(data)
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
        parser.exit(1, f"benchmark failed: {error}\n")


if __name__ == "__main__":
    main()
