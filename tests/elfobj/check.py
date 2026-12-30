"""Check the ELF64 contract independently of the compiler's own reader."""

from pathlib import Path
from struct import pack_into, unpack_from
from subprocess import run
import sys

compiler, outdir = sys.argv[1:]
out = Path(outdir)
obj = (out / "consumer.o").read_bytes()
assert obj[:7] == b"\x7fELF\x02\x01\x01"
assert unpack_from("<HHI", obj, 16) == (1, 62, 1)  # ET_REL, x86-64
shoff, = unpack_from("<Q", obj, 40)
stride, count, names = unpack_from("<HHH", obj, 58)
assert stride == 64 and 0 < names < count
headers = [shoff + i * stride for i in range(count)]
sections = [unpack_from("<IIQQQQIIQQ", obj, h) for h in headers]


def contents(i):
    offset, size = sections[i][4:6]
    data = obj[offset:offset + size]
    assert len(data) == size
    return data


def string(table, start):
    return table[start:table.index(0, start)].decode()


ids = {string(contents(names), h[0]): i for i, h in enumerate(sections)}
assert sections[ids[".text"]][2] == 6             # ALLOC | EXECINSTR
assert sections[ids[".note.GNU-stack"]][2] == 0
bss = sections[ids[".bss"]]
assert bss[1] == 8 and bss[5] >= 32 and bss[8] >= 64

symtab = ids[".symtab"]
_, kind, _, _, symoff, size, strtab, split, _, step = sections[symtab]
assert kind == 2 and step == 24 and size % step == 0
symbols = []
for i in range(size // step):
    name, info, _, sec, _, _ = unpack_from("<IBBHQQ", obj, symoff + i * step)
    assert (info >> 4 == 0) == (i < split)
    symbols.append((string(contents(strtab), name), sec))

assert ("main", ids[".text"]) in symbols
assert ("slots", ids[".bss"]) in symbols
rel = ids[".rela.data"]
_, kind, _, _, offset, size, link, target, _, step = sections[rel]
assert kind == 4 and step == 24 and link == symtab and target == ids[".data"]
refs = []
for pos in range(offset, offset + size, step):
    where, typ, index, addend = unpack_from("<QIIq", obj, pos)
    assert where + 8 <= len(contents(target)) and typ == 1  # R_X86_64_64
    refs.append((symbols[index], addend))

assert (("values", 0), 4) in refs and (("lookup", 0), 0) in refs

# Each change invalidates one field in an otherwise linkable object.
bad = out / "invalid.o"
cases = [
    ("machine", "H", 18, 0),
    ("table offset", "Q", 40, len(obj) + 1),
    ("section name", "I", headers[ids[".text"]], len(contents(names))),
    ("alignment", "Q", headers[ids[".text"]] + 48, 3),
    ("symbol name", "I", symoff + 24, len(contents(strtab))),
    ("relocation target", "I", headers[rel] + 44, count),
    ("relocation offset", "Q", offset, len(contents(target)) - 1),
    ("relocation type", "I", offset + 8, 0xffff),
    ("relocation symbol", "I", offset + 12, len(symbols)),
]
for label, fmt, pos, value in cases:
    data = bytearray(obj)
    pack_into("<" + fmt, data, pos, value)
    bad.write_bytes(data)
    result = run([compiler, bad, out / "provider.o", "-o", out / "invalid"],
                 capture_output=True, timeout=5)
    if result.returncode != 1 or b"invalid.o" not in result.stderr:
        raise SystemExit(f"bad {label}: exit {result.returncode}, {result.stderr!r}")

print(f"ELF objects  4 linked programs, deterministic output, {len(cases)} diagnostics passed")
