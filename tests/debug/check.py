"""Check the source locations of instructions independently of their encoding."""

import re
import sys
from subprocess import check_output

exe = sys.argv[1]


def output(*args):
    return check_output(args, text=True, timeout=5)


# Debug tables should have size but no virtual address or ALLOC flag.
sections = output("readelf", "-WS", exe)
for name in (".debug_info", ".debug_abbrev", ".debug_line"):
    row, = [line for line in sections.splitlines() if name in line.split()]
    fields = row.split("]", 1)[1].split()
    assert fields[1] == "PROGBITS" and int(fields[4], 16) > 0, (exe, row)
    assert int(fields[2], 16) == 0 and "A" not in "".join(fields[6:-3]), (exe, row)

info = output("readelf", "--debug-dump=info", exe)
assert re.search(r"Version:\s+4\b", info), exe
assert info.count("DW_TAG_subprogram") >= 3, exe

# The leaf function may start directly on its return statement. The other
# functions can have prologues of different lengths at each optimization level.
expected = {
    "main": {"main.c:5", "main.c:7"},
    "increment": {"compute.c:2"},
    "combine": {"compute.c:7", "multiply.c:12031", "finish.c:81"},
}
for name, required in expected.items():
    assert re.search(r"DW_AT_name\s*:.*\b" + name + r"$", info, re.M), (exe, name)
    text = output("objdump", "-d", "--no-show-raw-insn", "--disassemble=" + name, exe)
    instructions = re.findall(r"^\s*([0-9a-f]+):\s+(.+)$", text, re.M)
    assert instructions, (exe, name)
    pcs = [pc for pc, _ in instructions]
    lines = output("addr2line", "-f", "-s", "-e", exe, *pcs).splitlines()
    assert lines[::2] == [name] * len(pcs), (exe, name, lines)
    locations = [line.split()[0] for line in lines[1::2]]
    assert required <= set(locations), (exe, name, required, locations)
    if name == "main":
        # The call instructions themselves must belong to the right lines,
        # even when encoding lengths change during assembly.
        for target, line in (("increment", 5), ("combine", 7)):
            sites = [loc for (_, op), loc in zip(instructions, locations)
                     if op.startswith("call") and f"<{target}>" in op]
            assert sites == [f"main.c:{line}"], (exe, target, sites)
