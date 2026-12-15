#!/usr/bin/env python3
"""Grade the `.symtab` that `romtool elf` emits: a seed set, not symbol soup.

The fixture writes its planted prologue addresses to `<cci>.prologues`, so this
compares the symbols against what was *written*, never against a second scan (a
scan would share the tool's assumption and could not catch it).

    elf-symtab.py <code.elf> <cci.prologues> [--expect-empty | --expect-refused]

`--expect-empty` is a clean scan of a .text with no prologue; `--expect-refused`
is the flat image, where the prologues are present and the table is still empty.
"""
import struct
import sys


def main(argv):
    d = open(argv[1], "rb").read()
    assert d[:4] == b"\x7fELF", "not an ELF"
    shoff, = struct.unpack_from("<I", d, 32)
    phoff, phnum = struct.unpack_from("<I", d, 28)[0], struct.unpack_from("<H", d, 44)[0]
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", d, 46)

    def sh(i):  # name, type, flags, addr, offset, size, link, info, align, entsize
        return struct.unpack_from("<IIIIIIIIII", d, shoff + i * shentsize)

    segs = [struct.unpack_from("<IIIIIIII", d, phoff + i * 32) for i in range(phnum)]
    execs = [s for s in segs if s[6] & 1]  # (type, off, vaddr, paddr, filesz, ...)
    assert len(execs) == 1, f"exactly one executable PT_LOAD, got {len(execs)}"
    exec_lo, exec_sz = execs[0][2], execs[0][4]

    types = [sh(i)[1] for i in range(shnum)]
    assert types.count(2) == 1, f"exactly one SHT_SYMTAB, got {types.count(2)}"
    sym_i = types.index(2)
    sym_off, sym_size = sh(sym_i)[4], sh(sym_i)[5]
    link, entsize = sh(sym_i)[6], sh(sym_i)[9]
    assert entsize == 16 and sym_size >= 16 and sym_size % 16 == 0, "Elf32_Sym size"
    assert link < shnum and types[link] == 3, f"sh_link {link} is not a SHT_STRTAB"
    strtab = d[sh(link)[4]:sh(link)[4] + sh(link)[5]]
    assert strtab[:1] == b"\0" and sh(shstrndx)[1] == 3, "strtab[0], shstrndx"

    found = {}
    for i in range(sym_size // 16):
        name, value, size, info, _, ndx = struct.unpack_from("<IIIBBH", d, sym_off + i * 16)
        if i == 0:
            assert not (name or value or size or info or ndx), "null symbol first"
            continue
        assert info & 0xF == 2, f"symbol {i} is not STT_FUNC (st_info 0x{info:02x})"
        assert size == 0, f"symbol {i} has st_size {size}: a prologue has no length"
        saddr, ssize, sflags = sh(ndx)[3], sh(ndx)[5], sh(ndx)[2]
        assert sflags & 4, f"symbol {i} is not in an executable section"
        assert (saddr, ssize) == (exec_lo, exec_sz), f"st_shndx {ndx} is not the exec seg"
        assert exec_lo <= (value & ~1) < exec_lo + exec_sz, f"0x{value:x} outside .text"
        want = f"sub_{value & ~1:08x}"
        assert strtab[name:strtab.index(b"\0", name)].decode() == want, f"{i}: {want}"
        found[value & ~1] = bool(value & 1)

    planted, decoys = [], []
    for line in open(argv[2]):
        if line.startswith("#") or not line.strip():
            continue
        where, kind, addr = line.split()
        (planted if where == "text" else decoys).append((int(addr, 16), kind))
    leaked = [a for a, _ in decoys if a in found]
    assert decoys and not leaked, f"{len(leaked)} rodata decoy(s) became symbols"

    if "--expect-empty" in argv[3:]:
        assert not planted and not found, f"{len(found)} symbol(s) with no prologue planted"
        print(f"empty: 0 functions from a .text with no prologue, {len(decoys)} "
              "rodata decoy(s) still in the image")
        return 0
    if "--expect-refused" in argv[3:]:
        # The opposite of a clean scan: the image is full of prologue-shaped words and
        # the table is empty because the tool cannot say which of them are code. Both
        # halves are asserted, or an image that simply had no prologues would pass.
        assert planted, "refusal is only meaningful on an image that carries prologues"
        assert not found, f"{len(found)} symbol(s) seeded from an unknown code range"
        print(f"refused: 0 symbols from an image with {len(planted)} planted prologue(s) "
              f"and {len(decoys)} rodata decoy(s)")
        return 0
    assert planted, "the fixture planted no prologue"
    diff = sorted(set(found) ^ {a for a, _ in planted})
    assert not diff, f"{len(found)} symbols vs {len(planted)} planted, 0x{diff[0]:x} first"
    bad = [a for a, k in planted if found[a] != (k == "thumb")]
    assert not bad, f"Thumb bit wrong on {len(bad)} seed(s), 0x{bad[0]:x} first"
    print(f"seeds: {len(found)} = the planted {len(planted)}, {len(decoys)} decoys ignored")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
