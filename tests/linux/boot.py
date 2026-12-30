#!/usr/bin/env python3
"""Boot an x86-64 Linux image under QEMU TCG and check Haya's static /init."""

import argparse
import math
import os
from pathlib import Path
import re
import selectors
import subprocess
import sys
import time

OK = b"HAYA-BOOT-OK uname fork pipe waitpid"
FAULTS = (b"Kernel panic", b"BUG:", b"Oops:", b"general protection fault", b"WARNING:",
          b"bad: scheduling", b"Call Trace:", b"unable to handle kernel", b"stack corruption",
          b"soft lockup", b"hard LOCKUP", b"divide error:", b"invalid opcode:",
          b"APIC timer disabled due to verification failure", b"Marking TSC unstable")
STAMP = re.compile(rb"\[ *[0-9]+\.[0-9]{6}\] ")


def check_serial(proc, timeout, control, compiler, rebuild, ia32=False, *, kaslr=False, smp=1,
                 module=False, sqlite=False):
    """Require the build banner and matching PID 1 release before accepting OK."""
    deadline = time.monotonic() + timeout
    pending = b""
    partial = b""
    release = None
    init_ok = False
    rebuilt = False
    compiled = False
    compat = False
    module_ok = False
    sqlite_ok = False
    randomized = False
    online = None
    fault = None
    with selectors.DefaultSelector() as selector:
        selector.register(proc.stdout, selectors.EVENT_READ)
        while selector.select(max(0, deadline - time.monotonic())):
            block = os.read(proc.stdout.fileno(), 65536)
            if not block:
                raise SystemExit("QEMU stopped before the PID 1 checks completed")
            sys.stdout.buffer.write(block)
            sys.stdout.buffer.flush()
            *lines, pending = (pending + block).split(b"\n")
            for line in lines:
                line = line.rstrip(b"\r")
                if not fault and any(sig in line for sig in FAULTS):
                    fault = line.decode("utf-8", "replace")
                # KASLR may legitimately pick a zero slide. Check the
                # decompressor's randomization decision, not its delta.
                if not release and b"Virtual KASLR using" in line:
                    randomized = True
                if release and not init_ok:
                    cpus = re.search(rb"smp: Brought up \d+ nodes?, (\d+) CPUs?\b", line)
                    if cpus:
                        online = int(cpus.group(1))
                banner = re.search(rb"Linux version (\S+) ", line)
                if banner:
                    if not control and b"(Haya C " not in line:
                        raise SystemExit("The kernel banner did not identify Haya")
                    release = banner.group(1)
                # On SMP, printk can insert a timestamped record in the
                # middle of a tty write (even just before its newline).
                # Check every raw record for faults, then rejoin only the
                # interrupted userspace line for exact marker matching.
                stamp = STAMP.search(line)
                if stamp:
                    partial += line[:stamp.start()]
                    if len(partial) > 65536:
                        raise SystemExit("Invalid interleaved serial output")
                    continue
                if partial:
                    line, partial = (partial + line).rstrip(b"\r"), b""
                if release and line == b"HAYA-INIT Linux " + release + b" x86_64 pid=1":
                    init_ok = True
                if init_ok and line == b"HAYA-SELF-OK identical compiler image":
                    rebuilt = True
                if init_ok and line == b"HAYA-IA32-OK ELF32 vDSO getpid clock_gettime64":
                    compat = True
                if init_ok and line == b"HAYA-MODULE-OK load unload efivarfs":
                    module_ok = True
                if init_ok and (not rebuild or rebuilt) and line == b"pi(100000) = 9592":
                    compiled = True
                if compiled and re.fullmatch(rb"HAYA-SQLITE-OK SQLite [0-9]+(?:\.[0-9]+){2,3} "
                                             rb"rows=1000 sum=500500 integrity=ok", line):
                    sqlite_ok = True
                if line == OK:
                    if fault:
                        raise SystemExit(f"Kernel reported a fault during boot\n{fault}")
                    if kaslr and not randomized:
                        raise SystemExit("Missing virtual KASLR decision from bzImage")
                    if smp > 1 and online != smp:
                        raise SystemExit(f"Kernel did not report bringing up {smp} CPUs")
                    if rebuild and not rebuilt:
                        raise SystemExit("Missing byte-for-byte guest bootstrap result")
                    if ia32 and not compat:
                        raise SystemExit("Missing i386 vDSO result")
                    if module and not module_ok:
                        raise SystemExit("Missing guest module load and unload result")
                    if sqlite and not sqlite_ok:
                        raise SystemExit("Missing SQLite guest compilation and integrity check")
                    if (compiler or rebuild) and not compiled:
                        raise SystemExit("Missing result from the guest compiler test")
                    if not init_ok:
                        raise SystemExit("Missing PID 1 identity or inconsistent Linux release")
                    return
            if len(pending) > 65536 or time.monotonic() >= deadline:
                break
    raise SystemExit("Timed out waiting for PID 1")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel", type=Path, help="PVH-enabled vmlinux or bzImage")
    parser.add_argument("initramfs", type=Path, help="archive from initramfs.py")
    parser.add_argument("--timeout", type=float, help="seconds (default 20, 90 with --self, 300 with --sqlite)")
    parser.add_argument("--control", action="store_true",
                        help="also accept kernels whose banner names another compiler")
    parser.add_argument("--compiler", action="store_true",
                        help="require primes output from an archive built with --compiler")
    parser.add_argument("--self", action="store_true",
                        help="check a byte-identical guest bootstrap and primes output")
    parser.add_argument("--sqlite", action="store_true",
                        help="require the guest SQLite test from --sqlite-dir")
    parser.add_argument("--ia32", action="store_true",
                        help="require successful 32-bit execution and i386 vDSO calls")
    parser.add_argument("--module", action="store_true",
                        help="load then unload the archive's efivarfs.ko in the guest")
    parser.add_argument("--kaslr", action="store_true",
                        help="enable KASLR and check a verbose bzImage decompressor")
    parser.add_argument("--smp", type=int, default=1, metavar="N",
                        help="boot N CPUs and require all to come online (default 1)")
    parser.add_argument("--memory", type=int, metavar="MIB",
                        help="guest memory in MiB (default 256, 768 with --sqlite)")
    args = parser.parse_args()
    if args.timeout is None:
        args.timeout = 300 if args.sqlite else 90 if args.self else 20
    if args.memory is None:
        args.memory = 768 if args.sqlite else 256
    if not args.kernel.is_file() or not args.initramfs.is_file():
        parser.error("expected existing kernel and initramfs files")
    if args.timeout <= 0 or not math.isfinite(args.timeout):
        parser.error("expected a finite positive timeout")
    if args.smp < 1:
        parser.error("expected a positive CPU count")
    if args.memory < 1:
        parser.error("expected a positive memory size in MiB")
    cmdline = "console=ttyS0,115200n8 earlyprintk=serial,ttyS0,115200 loglevel=8"
    if not args.kaslr:
        cmdline += " nokaslr"
    cmdline += " panic=-1 rdinit=/init"
    if args.module:
        cmdline += " -- haya-module-check"
    cmd = [
        os.environ.get("QEMU", "qemu-system-x86_64"),
        "-nodefaults", "-no-user-config", "-accel", "tcg", "-machine", "pc",
        # Keep PIT and APIC calibration independent of host scheduler load.
        "-icount", "shift=3,align=off,sleep=off",
        "-smp", str(args.smp), "-cpu", "max", "-m", f"{args.memory}M", "-no-reboot",
        "-display", "none", "-nic", "none", "-monitor", "none", "-serial", "stdio",
        "-kernel", str(args.kernel), "-initrd", str(args.initramfs), "-append", cmdline,
    ]
    try:
        proc = subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT)
    except OSError as exc:
        parser.error(f"could not launch QEMU\n{exc}")
    with proc:
        try:
            check_serial(proc, args.timeout, args.control, args.compiler, args.self, args.ia32,
                         kaslr=args.kaslr, smp=args.smp, module=args.module, sqlite=args.sqlite)
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=2)
            except subprocess.TimeoutExpired:
                proc.kill()


if __name__ == "__main__":
    main()
