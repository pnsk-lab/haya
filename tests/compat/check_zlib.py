#!/usr/bin/env python3
"""Build a pristine upstream zlib with Haya only and compare gzip and zlib streams."""

import argparse
import gzip
import os
from pathlib import Path
import random
import shutil
import subprocess
from tempfile import TemporaryDirectory
import zlib


def run(cwd, *args, data=b""):
    # No toolchain or system-header variables enter the build or test processes.
    proc = subprocess.run(args, cwd=cwd, env={"PATH": ""}, input=data,
                          capture_output=True, timeout=60)
    if proc.returncode:
        details = proc.stderr.decode(errors="replace").strip()
        raise SystemExit(f"{args[0]} exited with status {proc.returncode}\n{details}")
    return proc.stdout


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="path to an unpacked zlib 1.4 release")
    args = parser.parse_args()
    src = args.source.resolve()
    if not (src / "test/example.c").is_file() or not (src / "zconf.h").is_file():
        parser.error("expected the unmodified zlib source tree, including zconf.h")
    here = Path(__file__).resolve().parents[2]
    haya = shutil.which(os.environ.get("HAYA", str(here / "haya")))
    if not haya:
        parser.error("build Haya first or set HAYA to the compiler")
    cc = [Path(haya).resolve(), "-O2", "-Werror", "-DHAVE_UNISTD_H=1", "-DHAVE_STDARG_H=1", "-I."]
    with TemporaryDirectory() as tmp:
        out = Path(tmp).resolve()
        sources = sorted(src.glob("*.c"))
        obj = out / "libz.o"
        run(src, *cc, "-r", *sources, "-o", obj)
        for name in ["test/example.c", "test/infcover.c", "test/minigzip.c", "examples/zpipe.c"]:
            run(src, *cc, "-static", name, obj, "-o", out / Path(name).stem)
        print(run(out, "./example", "test.gz").decode().strip())
        run(out, "./infcover")

        rng = random.Random(1234)
        payloads = [b"", b"a", bytes(131072), bytes(range(256)) * 512,
                    "こんにちは、世界！\n".encode() * 5000]
        for n in [8191, 8192, 8193, 32767, 32768, 32769, 65537]:
            payloads.append(rng.getrandbits(8 * n).to_bytes(n, "little"))
        checks = 0
        for codec, tool in [(gzip, "./minigzip"), (zlib, "./zpipe")]:
            for index, data in enumerate(payloads):
                compressed = run(out, tool, data=data)
                results = [codec.decompress(compressed), run(out, tool, "-d", data=compressed)]
                for level in (0, 1, 6, 9):
                    results.append(run(out, tool, "-d", data=codec.compress(data, level)))
                if any(result != data for result in results):
                    raise SystemExit(f"{tool} disagrees with Python on payload {index}")
                checks += len(results)
        print(f"Built {len(sources)} zlib sources. Passed example, infcover and {checks} stream checks.")


if __name__ == "__main__":
    main()
