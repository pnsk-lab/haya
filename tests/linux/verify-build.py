#!/usr/bin/env python3
"""Check Haya's Kbuild commands and Linux x86-64 output files."""

import argparse
from collections import Counter
from pathlib import Path
import re
import shlex
import struct
import subprocess
import zlib


def check(ok, message):
    if not ok:
        raise SystemExit(message)


def require(path):
    check(path.is_file() and path.stat().st_size, f"Missing or empty file {path}")
    return path


def elf(path, bits, kind):
    with require(path).open("rb") as stream:
        header = stream.read(64)
    expected = (1, 3) if bits == 32 else (2, 62)  # ELF class and x86 machine
    check(len(header) == 64 and header[:4] == b"\x7fELF" and header[5] == 1,
          f"Expected a little-endian ELF file at {path}")
    file_type, machine = struct.unpack_from("<HH", header, 16)
    check((header[4], machine) == expected and file_type == kind,
          f"Unexpected ELF type or architecture in {path}")


def commands(root, driver, boot):
    """Inspect the recorded CC command before objtool and other postprocessing."""
    counts = Counter()
    targets = {}
    drivers = set()
    for path in root.rglob("*.cmd"):
        with path.open(errors="replace") as stream:
            first = stream.readline()
        if not first.startswith("savedcmd_") or " -D__KERNEL__ " not in first:
            continue
        cmd = first.partition(" := ")[2].partition(";")[0].strip()
        match = re.search(r" -o (\S+) (\S+\.[cS])$", cmd)
        if not match or not re.search(r" -[cSE] ", cmd):
            continue
        target, source = match.groups()
        require(root / target)
        cc = Path(cmd.split()[0])
        correct = cc.name == driver if "/" not in driver else cc.resolve() == Path(driver).resolve()
        check(correct, f"Unexpected compiler {cc} for {source}")
        drivers.add(str(cc))
        targets[target] = cmd.split()
        counts[Path(source).suffix, Path(target).suffix] += 1

    expected = ["scripts/mod/devicetable-offsets.s", "kernel/bounds.s",
                "arch/x86/kernel/asm-offsets.s", "init/main.o",
                "arch/x86/kernel/head_64.o", "arch/x86/kernel/vmlinux.lds"]
    if boot:
        expected.extend(["arch/x86/boot/header.o", "arch/x86/boot/main.o",
                         "arch/x86/boot/compressed/misc.o"])
    for name in expected:
        check(name in targets, f"No Kbuild compiler record for {name}")
    if boot:
        check("-m16" in targets["arch/x86/boot/main.o"], "Missing -m16 for setup code")
        check("-m64" in targets["arch/x86/boot/compressed/misc.o"],
              "Missing -m64 for decompression code")
    if boot == "padded":
        # Linux 6.18 runs position-independent startup code before paging
        # is finalized. Its references must not depend on the load address.
        for unit in ("gdt_idt", "map_kernel"):
            stem = f"arch/x86/boot/startup/{unit}"
            check("-fPIC" in targets.get(stem + ".o", ()), f"Missing PIC build for {stem}")
            obj = root / (stem + ".pi.o")
            elf(obj, 64, 1)
            relocs = subprocess.check_output(["readelf", "-rW", obj])
            check(not re.search(rb"\bR_X86_64_(?:8|16|32S?|64)\b", relocs),
                  f"Absolute relocation in {obj}")
    print("Kbuild used", ", ".join(sorted(drivers)))
    for (source, target), count in sorted(counts.items()):
        print(f"  {count:4}  {source} -> {target}")
    return targets


def modules(root, targets):
    """Verify in-tree module inputs, generated metadata and loadable objects."""
    order = require(root / "modules.order").read_text().splitlines()
    check(len(order) == len(set(order)), "Duplicate entry in modules.order")
    release = require(root / "include/config/kernel.release").read_text().strip()
    exports = {line.split()[1] for line in require(root / "Module.symvers").read_text().splitlines()}
    inputs = {".module-common.o"}
    imports = set()
    for obj in order:
        check(obj.endswith(".o"), f"Bad entry in modules.order: {obj}")
        base = obj[:-2]
        inputs.update(require(root / (base + ".mod")).read_text().splitlines())
        inputs.add(base + ".mod.o")
        ko = root / (base + ".ko")
        elf(ko, 64, 1)
        metadata = subprocess.check_output(["readelf", "-p", ".modinfo", ko])
        name = ko.stem.replace("-", "_").encode()
        check(b"name=" + name + b"\n" in metadata, f"Wrong module name in {ko}")
        check(b"vermagic=" + release.encode() + b" " in metadata, f"Wrong Linux release in {ko}")
        symbols = subprocess.check_output(["nm", "-u", ko], text=True)
        imports.update(re.findall(r"(?m)^\s*U (\S+)$", symbols))
    check(imports <= exports, f"Non-exported module imports: {sorted(imports - exports)}")
    for name in sorted(inputs):
        check("-DMODULE" in targets.get(name, ()), f"Missing module CC record for {name}")
    print(f"Verified {len(order)} in-tree modules, {len(inputs)} inputs, {len(imports)} imports")


def image_recipe(root):
    """Use Kbuild's recorded recipe to select the x86 boot image format."""
    recipe = require(root / "arch/x86/boot/.bzImage.cmd").read_text()
    cmd = recipe.partition(" := ")[2].strip()
    if cmd.startswith("arch/x86/boot/tools/build "):
        return "crc"
    check(cmd.startswith("(dd if=arch/x86/boot/setup.bin bs=4k conv=sync ")
          and "; cat arch/x86/boot/vmlinux.bin)" in cmd,
          "Unrecognized x86 bzImage recipe")
    return "padded"


def host_commands(root, driver, boot):
    """Match host sources and link records against the HOSTCC adapter log."""
    root = root.resolve()
    outputs = set()
    sources = 0
    for line in require(root / "host-commands.log").read_text().splitlines():
        args = shlex.split(line)
        if "-o" not in args:  # configuration probes
            continue
        target = (root / args[args.index("-o") + 1]).resolve()
        check(root in target.parents, f"Unexpected host output {target}")
        elf(target, 64, 1 if target.suffix == ".o" else 2)
        outputs.add(target)
        sources += sum(name.endswith(".c") for name in args)
    records = set()
    for path in root.rglob("*.cmd"):
        with path.open(errors="replace") as stream:
            args = stream.readline().partition(" := ")[2].partition(";")[0].split()
        if "-o" not in args or "-D__KERNEL__" in args:
            continue
        target = (root / args[args.index("-o") + 1]).resolve()
        # Skip commands for non-C generators, e.g. bison creating a .c file.
        compile_c = any(a.startswith("-Wp,-M") for a in args) and any(
            a.endswith(".c") for a in args)
        if target in outputs or compile_c:
            check(Path(args[0]).resolve() == driver.resolve(),
                  f"Unexpected host compiler {args[0]} for {target}")
            check(target in outputs, f"Missing host driver call for {target}")
            records.add(target)
    # The objtool sub-build leaves no .cmd file for its final host links.
    extra = {root / "tools/objtool" / name for name in ("objtool", "fixdep", "libsubcmd/fixdep")}
    missing = outputs - records - extra
    check(not missing, f"Missing host build records for {sorted(missing)}")
    required = ["scripts/basic/fixdep", "scripts/kconfig/conf", "scripts/mod/modpost",
                "tools/objtool/objtool", "arch/x86/entry/vdso/vdso2c"]
    if boot:
        required.append("arch/x86/boot/mkcpustr")
        if boot == "crc":
            required.append("arch/x86/boot/tools/build")
    for name in required:
        check(root / name in outputs, f"Missing Haya host tool {name}")
    executables = sum(p.suffix != ".o" for p in outputs)
    print(f"Verified {sources} host C inputs and {executables} host executables via {driver}")


def boot_image(root, recipe):
    boot = root / "arch/x86/boot"
    elf(boot / "setup.elf", 32, 2)
    compressed = boot / "compressed/vmlinux"
    elf(compressed, 64, 3)
    check(b"R_X86_64_" not in subprocess.check_output(["readelf", "-rW", compressed]),
          "Unexpected relocations in compressed/vmlinux")
    image = require(boot / "bzImage").read_bytes()
    header = image[:0x238]
    check(len(header) == 0x238 and header[0x1FE:0x200] == b"\x55\xaa"
          and header[0x202:0x206] == b"HdrS", "Invalid x86 Linux boot signature")
    check(header[0x211] & 1 and header[0x236] & 1, "Expected a 64-bit bzImage")
    setup = ((header[0x1F1] or 4) + 1) * 512
    payload = struct.unpack_from("<I", header, 0x1F4)[0] * 16
    check(payload and setup + payload == len(image), "Incorrect bzImage length")
    binary = require(boot / "vmlinux.bin").read_bytes()
    if recipe == "crc":
        # Linux 6.12's tools/build replaces the last four bytes with a CRC.
        check(zlib.crc32(image) == 0xFFFFFFFF, "Incorrect bzImage checksum")
        check(image[setup:-4] == binary[:-4], "bzImage payload differs from vmlinux.bin")
    else:
        # Linux 6.18 concatenates a 4 KiB padded setup and the entire payload.
        prefix = require(boot / "setup.bin").read_bytes()
        check(setup == (len(prefix) + 4095) // 4096 * 4096
              and image[:setup] == prefix.ljust(setup, b"\0"),
              "bzImage setup differs from padded setup.bin")
        check(image[setup:] == binary, "bzImage payload differs from vmlinux.bin")
    print(f"bzImage contains {setup} setup bytes and {payload} payload bytes")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path, help="Linux build directory selected with O=")
    parser.add_argument("--driver", default="haya-kbuild", help="expected CC name or absolute path")
    parser.add_argument("--host-driver", type=Path, help="check HOSTCC path and logged outputs")
    parser.add_argument("--modules", action="store_true", help="also verify in-tree modules")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--objects-only", action="store_true", help="stop at vmlinux.o")
    mode.add_argument("--bzimage", "--bzImage", action="store_true",
                      help="also verify setup.elf, the decompressor and bzImage")
    args = parser.parse_args()
    root = args.output
    config = require(root / ".config").read_text()
    for option in ["X86_64", "CC_IS_GCC", "AS_IS_GNU", "CC_HAS_INT128"]:
        check(f"CONFIG_{option}=y" in config.splitlines(), f"Expected CONFIG_{option}=y")
    check('CONFIG_CC_VERSION_TEXT="Haya C ' in config, "Expected Haya's compiler version")
    for name in ["scripts/mod/devicetable-offsets.h", "include/generated/bounds.h",
                 "include/generated/asm-offsets.h"]:
        require(root / name)
    recipe = image_recipe(root) if args.bzimage else None
    targets = commands(root, args.driver, recipe)
    if args.modules:
        modules(root, targets)
    if args.host_driver:
        host_commands(root, args.host_driver, recipe)
    elf(root / "vmlinux.o", 64, 1)
    elf(root / "arch/x86/realmode/rm/realmode.elf", 32, 2)
    vdso = root / "arch/x86/entry/vdso/vdso64.so"
    elf(vdso, 64, 3)
    check(b"R_X86_64_" not in subprocess.check_output(["readelf", "-rW", vdso]),
          "Unexpected vDSO relocations")
    check(b" .eh_frame " in subprocess.check_output(["readelf", "-SW", vdso]),
          "Missing vDSO unwind tables")
    if "CONFIG_COMPAT_32=y" in config.splitlines():
        compat = vdso.with_name("vdso32.so")
        elf(compat, 32, 3)
        check(b"R_386_" not in subprocess.check_output(["readelf", "-rW", compat]),
              "Unexpected i386 vDSO relocations")
        check(not subprocess.check_output(["nm", "-D", "-u", compat]),
              "Unresolved symbol in i386 vDSO")
        print(f"i386 vDSO contains {compat.stat().st_size} bytes")
    if not args.objects_only:
        kernel = root / "vmlinux"
        elf(kernel, 64, 2)
        check(b"INTERP" not in subprocess.check_output(["readelf", "-lW", kernel]),
              "Unexpected dynamic loader in vmlinux")
        undefined = subprocess.check_output(["nm", "-u", kernel])
        check(not re.search(rb"\bU\s+", undefined), "Unresolved global symbol in vmlinux")
        require(root / "System.map")
        print(f"vmlinux contains {kernel.stat().st_size} bytes")
    if recipe:
        boot_image(root, recipe)
    print("Linux build checks passed.")


if __name__ == "__main__":
    main()
