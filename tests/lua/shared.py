#!/usr/bin/env python3
"""Build a Lua PIE, liblua.so and five test modules with Haya's native linker."""

import argparse
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from run import INPUTS, unpack


def check(args, work):
    unpack(args.archives, work)
    src = work / "lua-5.4.9/src"
    suite = work / "lua-5.4.9-tests"
    tmp = suite / "tmp"
    tmp.mkdir()
    (suite / "libs/P1").mkdir(exist_ok=True)  # Empty directory in the tests tarball.
    # Make only the Readline headers visible. Standard headers come from Haya.
    (work / "readline").symlink_to(args.readline.resolve(), target_is_directory=True)
    env = {"PATH": "", "HOME": str(work), "LC_ALL": "C", "TMPDIR": str(tmp)}

    def build(target, *inputs):
        subprocess.run([args.haya.resolve(), "-Werror", "-O2", "-std=gnu11",
                        f"-j{args.jobs}", *inputs, "-o", target], env=env, check=True)

    sources = sorted(p for p in src.glob("*.c") if p.name not in ("lua.c", "luac.c"))
    flags = ["-DLUA_USE_LINUX", '-DLUA_TMPNAMTEMPLATE="tmp/lua_XXXXXX"']
    if args.internal:
        sources.append(suite / "ltests/ltests.c")
        flags.extend(['-DLUA_USER_H="ltests.h"', "-I", src, "-I", suite / "ltests"])
    build(work / "liblua.so", "-shared", "-fPIC", "-Wl,-soname,liblua.so,-z,defs",
          *flags, *sources, "-lm", "-ldl")
    cli = [src / "lua.c"]
    if args.runtime_system:
        # Some containers return ENOSYS from clone3. glibc then leaves errno
        # set even for successful system() calls. Lua treats it as an error.
        rt = Path(__file__).resolve().parents[2] / "rt"
        cli.append(rt / "system.c")
    exe = work / "lua"
    build(exe, "-fPIE", "-pie", "-rdynamic", *flags, "-DLUA_USE_READLINE",
          "-I", work, *cli, "-L", work, "-llua", "-l:libreadline.so.8",
          "-Wl,-rpath,$ORIGIN")
    for module in ("lib1", "lib11", "lib2", "lib21", "lib22"):
        name = "lib2-v2" if module == "lib22" else module
        build(suite / f"libs/{name}.so", "-shared", "-fPIC",
              "-I", src, suite / f"libs/{module}.c")

    # The full upstream suite invokes a shell and checks that stdin is a pipe.
    env["PATH"] = "/usr/bin:/bin"
    result = subprocess.run([exe, "all.lua"], cwd=suite, env=env, input=b"",
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=240)
    if (result.returncode or b"final OK !!!" not in result.stdout.splitlines()
            or b"cannot load dynamic library" in result.stdout):
        raise SystemExit(result.stdout.decode(errors="replace")[-4000:] or
                         f"Lua status {result.returncode}")
    mode = "internal testC" if args.internal else "public API"
    system = "Haya system()" if args.runtime_system else "host system()"
    print(f"Lua 5.4.9 full suite passed ({mode}, {system}, PIE and six native DSOs).")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archives", type=Path, help="directory containing " + " and ".join(INPUTS))
    parser.add_argument("--readline", type=Path, default=Path("/usr/include/readline"),
                        help="GNU Readline 8 header directory")
    parser.add_argument("--internal", action="store_true", help="enable Lua's testC extension")
    parser.add_argument("--runtime-system", action="store_true",
                        help="link the Haya runtime's system() into the interpreter")
    parser.add_argument("--jobs", type=int, default=1)
    parser.add_argument("--haya", type=Path, default=os.getenv("HAYA", "./haya"))
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("expected positive --jobs")
    if not (args.readline / "readline.h").is_file():
        parser.error("Readline headers missing, pass --readline")
    try:
        with TemporaryDirectory() as tmp:
            check(args, Path(tmp))
    except (OSError, subprocess.SubprocessError) as exc:
        raise SystemExit(str(exc))


if __name__ == "__main__":
    main()
