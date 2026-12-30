#!/usr/bin/env python3
"""Build a reproducible, uncompressed Linux initramfs with a Haya-built PID 1."""

import argparse
import json
import os
from pathlib import Path
from shutil import which
from stat import S_IFCHR, S_IFDIR, S_IFREG, S_ISDIR
import subprocess
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def newc(ino, name, mode=0, data=b"", major=0, minor=0):
    """Encode one newc member with uid, gid and timestamp set to zero."""
    path = name.encode() + b"\0"
    nlink = 2 if S_ISDIR(mode) else 1
    fields = (ino, mode, 0, 0, nlink, 0, len(data), 0, 0, major, minor, len(path), 0)
    header = b"070701" + b"".join(b"%08x" % field for field in fields) + path
    return header + bytes(-len(header) % 4) + data + bytes(-len(data) % 4)


def files(*patterns):
    return sorted(str(p.relative_to(ROOT)) for pattern in patterns for p in ROOT.glob(pattern))


def bootstrap(header, first):
    """Mirror Makefile's bootstrap with every object rebuilt inside Linux."""
    runtime = files("rt/*.c")
    math = files("libm/*.c")
    compiler = files("src/*.c")
    includes = files("include/*.h", "include/*/*.h")
    helpers = ["tools/pack.c", "src/base.c", "src/object.c", "src/elfobj.c"]
    stages = {
        "runtime": ["/haya", "-r", *runtime, "-o", "lib/haya.o"],
        "math": ["/haya", "-r", *math, "-o", "lib/hayam.o"],
        "packer": ["/haya", "-static", "-Isrc", *helpers, "-o", "build/pack"],
        "resources": ["/build/pack", "build/resources.o", *includes, "lib/haya.o", "lib/hayam.o"],
        "compiler": ["/haya", "-static", "-DHAYA_BUNDLED", *compiler,
                     "build/resources.o", "-o", "/rebuilt"],
    }
    # The guest needs no shell, make, or utilities to invoke these commands.
    with header.open("w", encoding="ascii") as out:
        for name, argv in stages.items():
            args = ", ".join(json.dumps(arg) for arg in argv)
            print(f"static char *const build_{name}[] = {{{args}, NULL}};", file=out)
    inputs = [*runtime, *math, *compiler, *includes, "tools/pack.c",
              *files("rt/*.h", "libm/*.h", "src/*.h")]
    dirs = {"build", "lib"}
    for name in inputs:
        dirs.update(str(p) for p in Path(name).parents if p != Path("."))
    members = bytearray()
    for ino, name in enumerate(sorted(dirs), start=first):
        members += newc(ino, name, S_IFDIR | 0o755)
    for ino, name in enumerate(sorted(inputs), start=first + len(dirs)):
        members += newc(ino, name, S_IFREG | 0o644, (ROOT / name).read_bytes())
    return members


def compat32(haya, tmp):
    """Link a static i386 PIE with no interpreter or ELF relocation loader."""
    asm, obj, exe = [Path(tmp) / name for name in ("probe.s", "probe.o", "probe")]
    subprocess.run([haya, "-m32", "-msoft-float", "-ffreestanding", "-fpic", "-O2",
                    "-S", HERE / "compat32.c", "-o", asm], check=True)
    subprocess.run([os.environ.get("HAYA_AS", "as"), "--32", asm, "-o", obj], check=True)
    subprocess.run(["ld", "-m", "elf_i386", "-pie", "-z", "text", "-z", "noexecstack",
                    "--no-dynamic-linker", obj, "-o", exe], check=True)
    if b"R_386_" in subprocess.check_output(["readelf", "-rW", exe]):
        raise SystemExit("Unexpected dynamic relocation in /compat32")
    return exe.read_bytes()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="destination .cpio file")
    parser.add_argument("--compiler", action="store_true",
                        help="include the standalone compiler and the primes example")
    parser.add_argument("--self", action="store_true",
                        help="rebuild a matching Haya from source, then use it for --compiler")
    parser.add_argument("--sqlite-dir", type=Path, metavar="DIR",
                        help="include the compiler and build SQLite from an extracted amalgamation in the guest")
    parser.add_argument("--ia32", action="store_true",
                        help="also test a 32-bit ELF process with the kernel's i386 vDSO")
    parser.add_argument("--efivarfs", type=Path, metavar="MODULE",
                        help="include the kernel build's fs/efivarfs/efivarfs.ko for a guest test")
    args = parser.parse_args()
    haya = which(os.environ.get("HAYA", str(ROOT / "haya")))
    if not haya:
        parser.error("set HAYA to the compiler executable")
    archive = bytearray()
    archive += newc(1, "dev", S_IFDIR | 0o755)
    archive += newc(2, "dev/console", S_IFCHR | 0o600, major=5, minor=1)
    with TemporaryDirectory() as tmp:
        flags = []
        if args.compiler or args.self or args.sqlite_dir:
            flags += ["-DTEST_COMPILER"]
            archive += newc(4, "haya", S_IFREG | 0o755, Path(haya).read_bytes())
            for ino, name in enumerate(("main.c", "sieve.c", "sieve.h"), start=5):
                source = ROOT / "examples" / "primes" / name
                archive += newc(ino, name, S_IFREG | 0o644, source.read_bytes())
        if args.ia32:
            flags += ["-DTEST_IA32"]
            try:
                archive += newc(8, "compat32", S_IFREG | 0o755, compat32(haya, tmp))
            except (OSError, subprocess.CalledProcessError) as exc:
                parser.error(f"could not compile /compat32\n{exc}")
        if args.efivarfs:
            if args.efivarfs.name != "efivarfs.ko" or not args.efivarfs.is_file():
                parser.error("expected fs/efivarfs/efivarfs.ko from the same kernel build")
            flags += ["-DTEST_MODULE"]
            archive += newc(9, "efivarfs.ko", S_IFREG | 0o644, args.efivarfs.read_bytes())
        first = 10
        if args.sqlite_dir:
            flags += ["-DTEST_SQLITE"]
            for name in ("sqlite3.c", "sqlite3.h"):
                source = args.sqlite_dir / name
                if not source.is_file():
                    parser.error(f"missing SQLite amalgamation file {source}")
                archive += newc(first, name, S_IFREG | 0o644, source.read_bytes())
                first += 1
            example = ROOT / "examples" / "sqlite" / "main.c"
            archive += newc(first, "check-sqlite.c", S_IFREG | 0o644, example.read_bytes())
            first += 1
        if args.self:
            flags += ["-DTEST_SELF", "-I", tmp]
            archive += bootstrap(Path(tmp) / "bootstrap.h", first)
        init = Path(tmp) / "init"
        try:
            subprocess.run([haya, "-static", "-O2", *flags, str(HERE / "init.c"), "-o", str(init)],
                           check=True)
        except (OSError, subprocess.CalledProcessError) as exc:
            parser.error(f"could not compile /init\n{exc}")
        archive += newc(3, "init", S_IFREG | 0o755, init.read_bytes())
    archive += newc(0, "TRAILER!!!")
    archive += bytes(-len(archive) % 512)
    args.output.write_bytes(archive)


if __name__ == "__main__":
    main()
