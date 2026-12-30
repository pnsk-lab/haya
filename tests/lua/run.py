#!/usr/bin/env python3
"""Build a static Lua 5.4.9 and run the matching official portable tests."""

import argparse
import hashlib
import io
import os
from pathlib import Path
import subprocess
import tarfile
from tempfile import TemporaryDirectory

# Published at www.lua.org/ftp/ and www.lua.org/tests/. No network access.
INPUTS = {
    "lua-5.4.9.tar.gz": "2335b6c582a52654f94612bf10d2f4672805d05329aa6568b1d8cd9e5c6fb8e6",
    "lua-5.4.9-tests.tar.gz": "7d971845f545ffc09fbb3128a86b2c6524161c70d0fdf0154a16e8c00c343fca",
}


def unpack(source, dest):
    for name, expected in INPUTS.items():
        data = (source / name).read_bytes()
        if hashlib.sha256(data).hexdigest() != expected:
            raise SystemExit(f"Incorrect SHA-256 for {name}")
        with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as tar:
            for entry in tar:
                path = Path(entry.name)
                if path.is_absolute() or ".." in path.parts:
                    raise SystemExit(f"Invalid path in {name}")
                if entry.isfile():
                    (dest / path).parent.mkdir(parents=True, exist_ok=True)
                    (dest / path).write_bytes(tar.extractfile(entry).read())


def check(args, work):
    unpack(args.archives, work)
    src = work / "lua-5.4.9/src"
    suite = work / "lua-5.4.9-tests"
    (suite / "tmp").mkdir()
    exe = work / "lua"
    sources = sorted(p for p in src.glob("*.c") if p.name != "luac.c")
    # No shell, external compiler or system libraries on the build path.
    env = {"PATH": "", "HOME": str(work), "LC_ALL": "C", "TMPDIR": str(suite / "tmp")}
    flags = ["-static", "-lm", f"-j{args.jobs}", "-DLUA_USE_POSIX",
             '-DLUA_TMPNAMTEMPLATE="tmp/lua_XXXXXX"']
    tests = "_U=true"
    if args.internal:
        tests = "_port=true"
        sources.append(suite / "ltests/ltests.c")
        flags.extend(['-DLUA_USER_H="ltests.h"', "-I", src, "-I", suite / "ltests"])
    subprocess.run([args.haya.resolve(), *flags, *sources, "-o", exe], env=env, check=True)
    # A static program has neither a dynamic loader nor a dynamic section.
    image = exe.read_bytes()
    if image[:6] != b"\x7fELF\x02\x01":
        raise SystemExit("Expected a little-endian ELF64 executable")
    offset = int.from_bytes(image[32:40], "little")
    size = int.from_bytes(image[54:56], "little")
    count = int.from_bytes(image[56:58], "little")
    if not count or size < 56 or offset + size * count > len(image):
        raise SystemExit("Invalid ELF program header table")
    for pos in range(offset, offset + size * count, size):
        if int.from_bytes(image[pos:pos+4], "little") in (2, 3):
            raise SystemExit("Unexpected PT_DYNAMIC or PT_INTERP")
    probe = "assert(T and T.checkmemory)" if args.internal else "assert(not T)"
    run = subprocess.run([exe, "-e", tests + ";" + probe, "all.lua"], cwd=suite, env=env,
                         input=b"", stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=240)
    if run.returncode or b"final OK !!!" not in run.stdout.splitlines():
        raise SystemExit(run.stdout.decode(errors="replace")[-4000:] or f"Lua status {run.returncode}")
    mode = "portable testC" if args.internal else "basic"
    print(f"Lua 5.4.9 static ELF64, {len(sources)} sources, {mode} suite passed.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archives", type=Path, help="directory containing " + " and ".join(INPUTS))
    parser.add_argument("--internal", action="store_true", help="enable testC, skip nonportable tests")
    parser.add_argument("--jobs", type=int, default=1, help="number of Haya workers")
    parser.add_argument("--haya", type=Path, default=os.getenv("HAYA", "./haya"))
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("expected positive --jobs")
    try:
        with TemporaryDirectory() as tmp:
            check(args, Path(tmp))
    except (OSError, subprocess.SubprocessError) as exc:
        raise SystemExit(str(exc))


if __name__ == "__main__":
    main()
