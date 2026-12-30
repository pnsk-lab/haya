#!/usr/bin/env python3
"""Build deterministic source and self-hosting Haya archives, even outside Git."""

import gzip
import hashlib
import io
from pathlib import Path
import shutil
import subprocess
import tarfile


def source_files():
    files = [Path(name) for name in (".gitignore", "Makefile", "README.md")]
    suffixes = {".c", ".h", ".s", ".map", ".sh", ".py", ".md", ".json", ".ld", ".S", ".yml", ".yaml", ".expected"}
    for name in ("src", "include", "rt", "libm", "tools", "examples", "tests", "bench", "docs", ".github"):
        for path in Path(name).rglob("*"):
            if path.is_file() and not path.is_symlink() and (
                path.suffix in suffixes or path.name in {"haya-kbuild", "haya-host", "configure", "check-adapter"}
            ):
                files.append(path)
    return sorted(files)


def archive(destination, folder, files, *, root=Path(".")):
    with destination.open("wb") as stream:
        with gzip.GzipFile(fileobj=stream, filename="", mode="wb", mtime=0) as compressed:
            with tarfile.open(fileobj=compressed, mode="w", format=tarfile.USTAR_FORMAT) as tar:
                for path in files:
                    source = root / path
                    data = source.read_bytes()
                    info = tarfile.TarInfo(f"{folder}/{path.as_posix()}")
                    info.mode = 0o755 if source.stat().st_mode & 0o111 else 0o644
                    info.size = len(data)
                    tar.addfile(info, io.BytesIO(data))
    destination.chmod(0o644)


def main():
    version = subprocess.check_output(["./haya", "-dumpversion"], text=True).strip()
    folder = f"haya-{version}"
    output = Path("build/dist")
    output.mkdir(parents=True, exist_ok=True)
    binary = output / "haya"
    sources = output / f"{folder}-src.tar.gz"
    bundle = output / f"{folder}-linux-x86_64.tar.gz"
    inputs = source_files()
    shutil.copyfile("haya", binary)
    binary.chmod(0o755)
    archive(sources, folder, inputs)
    archive(bundle, folder, inputs + [Path("haya")])
    checks = output / "SHA256SUMS"
    with checks.open("w", encoding="ascii") as manifest:
        for path in (binary, sources, bundle):
            digest = hashlib.sha256(path.read_bytes()).hexdigest()
            print(f"{digest}  {path.name}", file=manifest)
            print(f"{path}  ({path.stat().st_size:,} bytes)")
    checks.chmod(0o644)
    print(checks)


if __name__ == "__main__":
    main()
