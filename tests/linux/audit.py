#!/usr/bin/env python3
"""Summarize the exec trace of one successful Haya kernel build."""

import argparse
from collections import Counter
from functools import lru_cache
import os
from pathlib import Path
import re

# Count every request including unsuccessful PATH searches. Only the start
# of an execve is counted when strace splits a syscall across two lines.
ENTRY = re.compile(r"^(\d+)\s+execve(?:at\([^,]*,\s*|\()")
NAME = re.compile(r'"([^"\\]+)",')
COMPILER = re.compile(
    r"(?:^|-)(?:gcc|g\+\+|cc|c\+\+|cc1|cc1plus|cpp|clang(?:\+\+|-cl|-cpp)?|"
    r"c89|c99|tcc|zig|chibicc|pcc|icc|icx)(?:-[0-9.]+)?$"
)


@lru_cache(maxsize=1024)
def check_name(path):
    name = os.path.basename(path)
    # Absolute symlinks can be checked while the build environment exists.
    target = os.path.basename(os.path.realpath(path)) if os.path.isabs(path) else name
    if COMPILER.search(name) or COMPILER.search(target):
        raise ValueError(f"unexpected compiler request {path!r}")
    return name


def audit(lines):
    seen = Counter()
    parent = None
    done = False
    for index, line in enumerate(lines, start=1):
        entry = ENTRY.match(line)
        if entry:
            name = NAME.match(line, entry.end())
            if not name:
                raise ValueError(f"unreadable or truncated executable path on line {index}")
            seen[check_name(name[1])] += 1
            parent = parent or entry[1]
        elif parent and line.startswith(parent + " ") and line.rstrip().endswith("+++ exited with 0 +++"):
            done = True
    if not done:
        raise ValueError("expected strace -f output with a successful top-level exit")
    for required in ("haya", "haya-kbuild", "haya-host", "as", "ld"):
        if not seen[required]:
            raise ValueError(f"no {required} requests in trace")
    return seen


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("trace", type=Path, help="strace -f -s 4096 -e trace=execve,execveat -o FILE make ...")
    args = cli.parse_args()
    try:
        with args.trace.open(errors="replace") as stream:
            seen = audit(stream)
    except (ValueError, OSError) as error:
        raise SystemExit(str(error)) from error
    print("No requests for GCC, Clang or other checked C compiler names.")
    print(f"{sum(seen.values())} exec requests, including failed PATH searches.")
    for name, number in sorted(seen.items()):
        print(f"{number:7}  {name}")


if __name__ == "__main__":
    main()
