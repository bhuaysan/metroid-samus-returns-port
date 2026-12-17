#!/usr/bin/env python3
"""The identity of a decoded image, computed from the ELF file alone.

Usage: python3 tests/guest/image-hash.py <image.elf>

It must equal what the guest computes from its mapped memory (runtime/hle/state.cpp,
state_image_hash): FNV-1a 64 of the entry, then of each loadable segment's address, its length
in whole pages and its bytes, the rest of the pages zero.
"""
import struct
import sys

elf = open(sys.argv[1], "rb").read()
entry, phoff = struct.unpack_from("<II", elf, 24)
count = struct.unpack_from("<H", elf, 44)[0]
data = struct.pack("<I", entry)
for i in range(count):
    kind, offset, vaddr, _, filesz, memsz = struct.unpack_from("<6I", elf, phoff + 32 * i)
    if kind != 1 or memsz == 0:
        continue
    size = (memsz + 0xFFF) & ~0xFFF
    data += struct.pack("<II", vaddr, size) + elf[offset:offset + filesz].ljust(size, b"\0")
h = 0xCBF29CE484222325
for byte in data:
    h = (h ^ byte) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
print(f"0x{h:016x}")
