#!/usr/bin/env python3
"""Exercise boot.py with synthetic serial logs and no kernel or emulator."""

import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

BOOT = Path(__file__).with_name("boot.py")
LOG = """Linux version 6.12.0 (test) (Haya C 0.1.0)
smp: Brought up 1 node, 2 CPUs
HAYA-INIT Linux 6.12.0 x86_64 pid=1
HAYA-BOOT-OK uname fork pipe waitpid
"""
RANDOM = "Virtual KASLR using RDRAND RDTSC...\n"


def check(log, *opts, error=None):
    run = subprocess.run([sys.executable, BOOT, *opts, BOOT, BOOT], timeout=5,
                         env=dict(os.environ, QEMU=str(fake), SERIAL=log),
                         capture_output=True, text=True)
    if error:
        if not run.returncode or error not in run.stderr:
            raise SystemExit(f"Expected {error!r} for {opts!r}, got {run.stderr!r}")
    elif run.returncode:
        raise SystemExit(run.stderr)
    return args.read_text().splitlines()


with TemporaryDirectory() as tmp:
    fake = Path(tmp) / "qemu"
    args = Path(tmp) / "qemu.args"
    fake.write_text("""#!/bin/sh
printf '%s\\n' "$@" >"$0.args"
printf '%s' "$SERIAL"
""")
    fake.chmod(0o700)
    for n, mb, log, opts in [(1, 256, LOG, []),
                             (2, 512, RANDOM + LOG, ["--smp", "2", "--memory", "512", "--kaslr"])]:
        cmd = check(log, *opts)
        for key, value in [("-smp", str(n)), ("-m", f"{mb}M")]:
            if cmd[cmd.index(key) + 1] != value:
                raise SystemExit(f"Expected {key} {value}")
        if ("nokaslr" in cmd[cmd.index("-append") + 1].split()) != ("--kaslr" not in opts):
            raise SystemExit("Incorrect KASLR command line")
    check(LOG, "--kaslr", error="Missing virtual KASLR")
    check(LOG, "--smp", "3", error="bringing up 3 CPUs")
    check(LOG, "--memory", "0", error="positive memory size")
    check(LOG, "--smp", "-1", error="positive CPU count")
    check(LOG, "--self", error="Missing byte-for-byte")
    check(LOG, "--ia32", error="Missing i386 vDSO")
    record = "[   32.349737] compat32 (60) used greatest stack depth: 8768 bytes left\n"
    marker = "HAYA-IA32-OK ELF32 vDSO getpid clock_gettime64"
    for split in (0, 11, len(marker)):
        mixed = marker[:split] + record + marker[split:]
        serial = LOG.replace("HAYA-BOOT-OK", mixed + "\nHAYA-BOOT-OK")
        check(serial, "--ia32")
        check(serial.replace("compat32", "BUG:"), "--ia32", error="Kernel reported a fault")
    check(LOG, "--sqlite", error="Missing SQLite")
    sql = "HAYA-SQLITE-OK SQLite 3.55.0 rows=1000 sum=500500 integrity=ok\n"
    log = LOG.replace("HAYA-BOOT-OK", "pi(100000) = 9592\n" + sql + "HAYA-BOOT-OK")
    cmd = check(log, "--sqlite")
    if cmd[cmd.index("-m") + 1] != "768M":
        raise SystemExit("Wrong guest memory for SQLite")
    check(log.replace("500500", "500501"), "--sqlite", error="Missing SQLite")
    check(LOG.replace("HAYA-BOOT-OK", sql + "HAYA-BOOT-OK"), "--sqlite", error="Missing SQLite")
    check(LOG, "--module", error="Missing guest module")
    report = LOG.replace("HAYA-BOOT-OK", "HAYA-MODULE-OK load unload efivarfs\nHAYA-BOOT-OK")
    cmd = check(report, "--module")
    if not cmd[cmd.index("-append") + 1].endswith(" -- haya-module-check"):
        raise SystemExit("Missing module test argument to PID 1")
    check("WARNING: test\n" + LOG, error="Kernel reported a fault")
    print("Linux boot option and serial checks passed.")
