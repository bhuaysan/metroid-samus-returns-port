"""pc-in-symbol.py <elf> <symbol> <pc hex>: exit 0 if pc lies inside <symbol> of the 32-bit ARM
ELF (value with the Thumb bit cleared, up to value + size), else 1 with the reason.

tests/guest/run.sh checks that a c_ program's data abort line names the faulting instruction's
pc (the program's "// expect-pc-in: <function>" line), not lr or another address that also lies
in guest code."""
import struct
import sys


def main():
    path, name, pc = sys.argv[1], sys.argv[2].encode(), int(sys.argv[3], 16)
    data = open(path, "rb").read()
    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        print("pc-in-symbol: not a 32-bit little-endian ELF: %s" % path)
        return 1
    shoff, = struct.unpack_from("<I", data, 0x20)
    shentsize, shnum = struct.unpack_from("<HH", data, 0x2E)
    sections = [struct.unpack_from("<10I", data, shoff + i * shentsize) for i in range(shnum)]
    for sh in sections:
        if sh[1] != 2:  # SHT_SYMTAB
            continue
        strtab = sections[sh[6]]
        for at in range(sh[4], sh[4] + sh[5], 16):
            st_name, value, size, _info, _other, _shndx = struct.unpack_from("<3I2BH", data, at)
            end = data.index(b"\0", strtab[4] + st_name)
            if data[strtab[4] + st_name:end] != name:
                continue
            lo = value & ~1
            if lo <= pc < lo + size:
                return 0
            print("pc-in-symbol: pc 0x%08x is not in %s (0x%08x, %u bytes)" % (pc, name.decode(), lo, size))
            return 1
    print("pc-in-symbol: no symbol %s in %s" % (name.decode(), path))
    return 1


sys.exit(main())
