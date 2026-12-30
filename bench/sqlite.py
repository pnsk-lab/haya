#!/usr/bin/env python3
"""Build and exercise SQLite's CLI, then time single-file sqlite3.c compilation."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import resource
import shlex
from statistics import median
import subprocess
import tempfile
import time

SQL = """SELECT sqlite_version();
PRAGMA foreign_keys=ON;
CREATE TABLE teams(id INTEGER PRIMARY KEY, name TEXT UNIQUE NOT NULL);
INSERT INTO teams VALUES (1,'和'), (2,'👩🏽‍🔬'), (3,'résumé');
CREATE TABLE items(id INTEGER PRIMARY KEY, team INTEGER REFERENCES teams(id),
                   value INTEGER NOT NULL, label TEXT);
BEGIN;
WITH RECURSIVE seq(x) AS (VALUES(1) UNION ALL SELECT x+1 FROM seq WHERE x<25000)
INSERT INTO items SELECT x,1+x%3,(x*47)%101,printf('テスト-%08d',x) FROM seq;
CREATE INDEX tally ON items(team, value, label);
COMMIT;
SELECT count(*), sum(value), max(value), min(value) FROM items;
SELECT t.name, length(t.name), length(cast(t.name AS BLOB)), count(*), sum(i.value)
FROM items i JOIN teams t ON i.team=t.id GROUP BY t.id ORDER BY t.id;
SELECT label FROM items INDEXED BY tally WHERE team=1 AND value=98 ORDER BY label LIMIT 3;
BEGIN;
DELETE FROM items WHERE team=1;
UPDATE items SET value=0;
SELECT count(*), sum(value) FROM items;
ROLLBACK;
SELECT count(*), sum(value) FROM items;
BEGIN;
INSERT INTO items(team, value, label) VALUES(1,999,'extra');
SAVEPOINT inner;
DELETE FROM items;
ROLLBACK TO inner;
RELEASE inner;
COMMIT;
WITH ranked AS (
  SELECT team, label, value, row_number() OVER (PARTITION BY team ORDER BY value DESC, label) AS n
  FROM items
) SELECT team,label,value FROM ranked WHERE n=1 ORDER BY team;
ANALYZE;
PRAGMA integrity_check;
PRAGMA foreign_key_check;
VACUUM;
PRAGMA quick_check;
"""
EXPECTED = """25000|1250068|100|0
和|1|3|8333|416640
👩🏽‍🔬|4|15|8334|416761
résumé|6|8|8333|416667
テスト-00000174
テスト-00000477
テスト-00000780
16667|0
25000|1250068
1|extra|999
2|テスト-00000058|100
3|テスト-00000260|100
ok
ok
""".encode()


def cpu_ns():
    used = resource.getrusage(resource.RUSAGE_CHILDREN)
    return round((used.ru_utime + used.ru_stime) * 1e9)


def benchmark(args, tmp):
    engine = str(args.source / "sqlite3.c")
    sources = [engine, str(args.source / "shell.c")]
    source = Path(engine).read_bytes()
    result = {"platform": platform.platform(), "reps": args.reps,
              "bytes": len(source), "lines": source.count(b"\n"),
              "sha256": hashlib.sha256(source).hexdigest(), "compilers": {}}
    drivers = {
        "Haya": (os.getenv("HAYA", "./haya"), [], ["-j2"]),
        "cc": (os.getenv("CC", "cc"), ["-O0", "-fno-pie"], ["-no-pie"]),
    }
    commands = {}
    for name, (driver, flags, build) in drivers.items():
        cmd = shlex.split(driver)
        if not cmd:
            raise ValueError(f"empty command for {name}")
        cmd += flags
        exe = str(tmp / name)
        subprocess.run(cmd + build + sources + ["-lm", "-lpthread", "-ldl", "-o", exe], check=True)
        out = subprocess.check_output([exe, "-batch", "-bail", "-init", "/dev/null", ":memory:"],
                                      input=SQL.encode(), timeout=60)
        version, _, rows = out.partition(b"\n")
        release = version.decode()
        if not release or rows != EXPECTED or result.setdefault("sqlite", release) != release:
            raise RuntimeError(f"{name} produced unexpected SQLite output {out!r}")
        commands[name] = cmd + ["-c", engine, "-o", exe + ".o"]
        info = result["compilers"][name] = {
            "command": shlex.join(cmd), "cli_flags": build, "wall_ns": [], "cpu_ns": [],
            "version": subprocess.check_output(cmd + ["--version"], text=True).splitlines()[0],
        }
        print(f"{name} ({info['version']}) SQLite {result['sqlite']} CLI passed", flush=True)
    if args.reps:
        # Warm up the serial command separately from the CLI and alternate order.
        for cmd in commands.values():
            subprocess.run(cmd, check=True)
        for i in range(args.reps):
            for name in (reversed(commands) if i % 2 else commands):
                info = result["compilers"][name]
                cpu = cpu_ns()
                start = time.perf_counter_ns()
                subprocess.run(commands[name], check=True)
                info["wall_ns"].append(time.perf_counter_ns() - start)
                info["cpu_ns"].append(cpu_ns() - cpu)
        print(f"sqlite3.c -c, {result['lines']:,} lines, {result['bytes']:,} bytes, "
              f"median of {args.reps} serial runs per compiler")
        for name, info in result["compilers"].items():
            for metric in ("cpu", "wall"):
                info[metric + "_median_ms"] = median(info[metric + "_ns"]) / 1e6
            print(f"{info['command']}  CPU {info['cpu_median_ms']:.3f} ms  "
                  f"wall {info['wall_median_ms']:.3f} ms")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="directory of the extracted SQLite amalgamation")
    parser.add_argument("--reps", type=int, default=0, help="timed compiles per driver (default 0)")
    parser.add_argument("--json", type=Path, help="write metadata and individual timings")
    args = parser.parse_args()
    if args.reps < 0:
        parser.error("expected a nonnegative number of repetitions")
    for file in ("sqlite3.c", "sqlite3.h", "sqlite3ext.h", "shell.c"):
        if not (args.source / file).is_file():
            parser.error(f"missing {args.source / file}")
    os.environ.update(LC_ALL="C", CCACHE_DISABLE="1")
    try:
        Path("build").mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(dir="build", prefix="sqlite-") as tmp:
            result = benchmark(args, Path(tmp).resolve())
        if args.json:
            args.json.write_text(json.dumps(result, indent=2) + "\n")
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"SQLite check failed: {error}\n")


if __name__ == "__main__":
    main()
