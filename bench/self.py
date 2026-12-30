#!/usr/bin/env python3
"""Time Haya rebuilding its own compiler, including process start and static linking."""

import argparse
import hashlib
import json
import os
from pathlib import Path
from statistics import median
import subprocess
import sys
import tempfile
import time


def benchmark(jobs, reps):
    sources = sorted(Path("src").glob("*.c"))
    if not sources or not Path("haya").is_file() or not Path("build/resources.o").is_file():
        raise RuntimeError("need src/*.c, ./haya and build/resources.o in the project root. "
                           "Run 'make self' with an existing Haya or 'make' for the first build.")
    expected = Path("haya").read_bytes()
    env = {"PATH": "", "HAYA_HOME": "", "LC_ALL": "C"}
    version = subprocess.check_output(["./haya", "--version"], env=env, text=True).strip()
    inputs = ["-static", "-DHAYA_BUNDLED", *map(str, sources), "build/resources.o"]
    system = os.uname()
    cpu = system.machine
    try:
        for line in Path("/proc/cpuinfo").read_text().splitlines():
            if line.startswith("model name"):
                cpu = line.partition(":")[2].strip()
                break
    except OSError:
        pass
    data = {
        "cpu": cpu, "affinity_cpus": len(os.sched_getaffinity(0)),
        "platform": f"{system.sysname} {system.release} {system.machine}",
        "python": sys.version.split()[0], "version": version,
        "source_count": len(sources), "source_bytes": sum(p.stat().st_size for p in sources),
        "binary_bytes": len(expected), "sha256": hashlib.sha256(expected).hexdigest(),
        "command": ["./haya", "-jN", *inputs, "-o", "<output>"],
        "reps": reps, "results": [],
    }
    try:
        data["cgroup_cpu_max"] = Path("/sys/fs/cgroup/cpu.max").read_text().strip()
    except OSError:
        pass

    samples = {n: [] for n in jobs}
    with tempfile.TemporaryDirectory(dir="build", prefix="bench-self-") as folder:
        output = Path(folder) / "haya"
        for trial in range(reps + 1):
            # Round zero warms the caches. Alternate the order after that.
            for n in (jobs if trial % 2 else reversed(jobs)):
                command = ["./haya", f"-j{n}", *inputs, "-o", str(output)]
                start = time.perf_counter_ns()
                subprocess.run(command, env=env, check=True)
                elapsed = time.perf_counter_ns() - start
                if output.read_bytes() != expected:
                    phase = f"trial {trial}" if trial else "warm-up"
                    raise RuntimeError(f"-j{n} {phase} differed from ./haya. "
                                       "Run 'make self' to synchronize sources and resources.")
                output.unlink()
                if trial:
                    samples[n].append(elapsed)
    baseline = median(samples[jobs[0]])
    for n, times in samples.items():
        value = median(times)
        data["results"].append({"jobs": n, "samples_ns": times, "median_ns": value,
                                "speedup": baseline / value})
    return data


def report(data):
    print(f"{data['version']} | {data['cpu']} | {data['platform']}")
    print(f"{data['source_count']} C files, {data['source_bytes']:,} bytes, "
          f"{data['binary_bytes']:,}-byte executable verified on every build")
    print(f"SHA-256 {data['sha256']}")
    print(f"Warm self-build including link, {data['reps']} trials per job count")
    print(f"Jobs     median ms      min ms      max ms    vs -j{data['results'][0]['jobs']}")
    for row in data["results"]:
        times = row["samples_ns"]
        print(f"{row['jobs']:4d} {row['median_ns']/1e6:13.3f} {min(times)/1e6:11.3f} "
              f"{max(times)/1e6:11.3f} {row['speedup']:9.2f}x")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--jobs", type=int, nargs="+", default=[1, 4], help="job counts (default 1 4)")
    parser.add_argument("--reps", type=int, default=11, help="trials per job count (default 11)")
    parser.add_argument("--json", type=Path, help="save metadata and individual timings")
    args = parser.parse_args()
    if args.reps < 1 or any(n < 1 or n > 128 for n in args.jobs):
        parser.error("reps must be positive and jobs must be in 1..128")
    try:
        data = benchmark(sorted(set(args.jobs)), args.reps)
        if args.json:
            args.json.write_text(json.dumps(data, indent=2) + "\n")
        report(data)
    except (OSError, RuntimeError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"self benchmark failed: {error}\n")


if __name__ == "__main__":
    main()
