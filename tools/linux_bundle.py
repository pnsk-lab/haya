#!/usr/bin/env python3
"""Pack one verified kernel and its matching initramfs for offline QEMU tests."""

import argparse
import hashlib
from pathlib import Path
import re
import shlex
import shutil
from tempfile import TemporaryDirectory

from package import archive


def digest(path):
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def prepare(out, dest):
    expected = {}
    for line in (out / "SHA256SUMS").read_text().splitlines():
        value, name = line.split("  ", 1)
        expected[name] = value
    for name in ("haya", ".config", "arch/x86/boot/bzImage", "root.cpio", "boot.py", "boot.args"):
        if digest(out / name) != expected.get(name):
            raise SystemExit(f"Missing or incorrect build checksum for {name}")
        shutil.copyfile(out / name, dest / Path(name).name)
    (dest / "haya").chmod(0o755)
    for name in ("boot-bzImage.log", "verify.log", "timing.log"):
        shutil.copyfile(out / name, dest / name)
    for name in ("COPYING", "LICENSES/preferred/GPL-2.0", "LICENSES/exceptions/Linux-syscall-note"):
        (dest / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(out / "source" / name, dest / name)

    release = (out / "include/config/kernel.release").read_text().strip()
    if not re.fullmatch(r"[0-9][A-Za-z0-9._+-]*", release):
        raise SystemExit("Invalid kernel release")
    boot = (dest / "boot.args").read_text().splitlines()
    if "--self" not in boot or not all(re.fullmatch(r"--[a-z0-9-]+|[0-9]+", s) for s in boot):
        raise SystemExit("Unexpected boot arguments")
    script = dest / "boot.sh"
    script.write_text('#!/bin/sh\nset -eu\ncd "$(dirname "$0")"\nsha256sum -c SHA256SUMS\n'
                      f"exec python3 boot.py {shlex.join(boot)} bzImage root.cpio\n")
    script.chmod(0o755)
    (dest / "README.txt").write_text(
        f"Linux {release} x86-64 / Haya C\n\n"
        "Python 3、sha256sum、qemu-system-x86_64 と対応ファームウェアを用意し、\n"
        "このディレクトリで ./boot.sh を実行してください。ディスクやネットワークは使いません。\n"
        "HAYA-SELF-OK はゲスト内での自己ビルドのバイト一致を、HAYA-BOOT-OK は検査成功を表します。\n"
        "起動後は検査を終えると自動停止します。対話用のシェルはありません。\n\n"
        "Linux のライセンスは COPYING と LICENSES を参照してください。\n"
        "カーネルの構成は .config に、実行時の引数は boot.args にあります。\n"
        "再ビルドには対応する Linux ソースと Haya のソースツリーが必要です。\n"
        "Haya の docs/linux.md にビルド手順と検証済みの上流ソースを記載しています。\n",
        encoding="utf-8")
    files = sorted(p for p in dest.rglob("*") if p.is_file())
    (dest / "SHA256SUMS").write_text("".join(
        f"{digest(p)}  {p.relative_to(dest).as_posix()}\n" for p in files))
    return [p.relative_to(dest) for p in files] + [Path("SHA256SUMS")]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, help="directory produced by make linux-smoke")
    parser.add_argument("output", type=Path, help="destination .tar.gz")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._+-]*\.tar\.gz", args.output.name):
        parser.error("use a simple .tar.gz output name")
    with TemporaryDirectory() as tmp:
        dest = Path(tmp)
        files = prepare(args.build.resolve(), dest)
        archive(args.output, args.output.name[:-7], files, root=dest)
    print(f"{digest(args.output)}  {args.output}")


if __name__ == "__main__":
    main()
