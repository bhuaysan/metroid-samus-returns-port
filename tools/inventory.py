#!/usr/bin/env python3
"""Inventory of an imported Samus Returns image.

Usage: python3 tools/inventory.py build/import

Reads DIR/code.elf and DIR/romfs.bin (bookkeeping: no game data is written
back), and the dump for the ExHeader (DIR/exheader.bin, or a dump under
romfiles/). Every number printed here is a read-only measurement of those
files.
"""
import hashlib
import os
import struct
import sys
from collections import Counter
from pathlib import Path

# 3DS kernel call names from Okarina-RGDS runtime/hle/svc_list.inc.
# Only entries observable in this image are listed; a number missing from
# that table is printed as "not sourced" rather than guessed.
SVC_NAMES = {
    0x01: "ControlMemory",
    0x02: "QueryMemory",
    0x03: "ExitProcess",
    0x08: "CreateThread",
    0x09: "ExitThread",
    0x0A: "SleepThread",
    0x13: "CreateMutex",
    0x14: "ReleaseMutex",
    0x17: "CreateEvent",
    0x18: "SignalEvent",
    0x19: "ClearEvent",
    0x1E: "CreateMemoryBlock",
    0x1F: "MapMemoryBlock",
    0x20: "UnmapMemoryBlock",
    0x21: "CreateAddressArbiter",
    0x22: "ArbitrateAddress",
    0x23: "CloseHandle",
    0x24: "WaitSynchronization1",
    0x25: "WaitSynchronizationN",
    0x27: "DuplicateHandle",
    0x28: "GetSystemTick",
    0x2B: "GetProcessInfo",
    0x2D: "ConnectToPort",
    0x32: "SendSyncRequest",
    0x35: "GetProcessId",
    0x37: "GetThreadId",
    0x38: "GetResourceLimit",
    0x3A: "GetResourceLimitCurrentValues",
    0x3C: "Break",
}


def read_elf_text(path):
    """Return (vaddr, bytes) for the .text section of an ELF32 LE ARM file."""
    data = path.read_bytes()
    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        raise SystemExit(f"not an ELF32 little-endian file: {path}")
    shoff = struct.unpack_from("<I", data, 32)[0]
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", data, 46)
    if shnum == 0 or shstrndx >= shnum:
        raise SystemExit(f"ELF has no section table: {path}")

    def section(i):
        return struct.unpack_from("<IIIIIIIIII", data, shoff + i * shentsize)

    strtab = section(shstrndx)
    shstr = data[strtab[4]:strtab[4] + strtab[5]]

    def name_of(sec):
        start = sec[0]
        end = shstr.find(b"\0", start)
        return shstr[start:end].decode("ascii", "replace")

    for i in range(shnum):
        sec = section(i)
        if name_of(sec) == ".text":
            return sec[3], data[sec[4]:sec[4] + sec[5]]
    raise SystemExit(f"no .text section in {path}")


def ror32(value, count):
    count &= 31
    if count == 0:
        return value & 0xFFFFFFFF
    return ((value >> count) | (value << (32 - count))) & 0xFFFFFFFF


def arm_imm32(imm12):
    rot = (imm12 >> 8) & 0xF
    imm8 = imm12 & 0xFF
    return ror32(imm8, rot * 2)


def arm_mov_imm(word, rd):
    """Return the immediate of cond MOV/MVN rd,#imm, or None.

    A7.7 data-processing immediate encoding: bits 27..26 = 00, bit 25 = 1,
    opcode bits 24..21: 1101 MOV, 1111 MVN, Rd bits 15..12.
    """
    if (word >> 28) > 0xE:
        return None
    if (word & 0x0E000000) != 0x02000000:  # immediate data processing
        return None
    if ((word >> 12) & 0xF) != rd:
        return None
    op = (word >> 21) & 0xF
    if op not in (0xD, 0xF):
        return None
    value = arm_imm32(word & 0xFFF)
    if value is None:
        return None
    if op == 0xF:  # MVN
        value = (~value) & 0xFFFFFFFF
    return value


def arm_writes_reg(word, reg):
    """Conservative check whether a 32-bit ARM instruction writes `reg`."""
    if (word >> 28) > 0xE:
        return False
    # Data processing: Rd is bits 15..12.  Test/branch opcodes do not write Rd.
    if (word & 0x0C000000) == 0x00000000:
        op = (word >> 21) & 0xF
        if op not in (0x8, 0x9, 0xA, 0xB):  # TST, TEQ, CMP, CMN
            return ((word >> 12) & 0xF) == reg
    # Loads: L bit 20, Rd bits 15..12; store has L=0.
    if (word & 0x0C000000) == 0x04000000 and (word & 0x00100000):
        return ((word >> 12) & 0xF) == reg
    # LDM/POP (L bit 20 set) and register-list instructions.
    if (word & 0x0E000000) == 0x08000000 and (word & 0x00100000):
        if (word >> 16) & 1:
            return bool(word & (1 << reg)) or bool(word & (1 << 15))
    return False


def arm_is_branch_or_return(word):
    if (word >> 28) == 0xE and (word & 0x0FFFFFF0) == 0x012FFF10:
        return True  # BX
    if (word & 0x0E000000) == 0x0A000000 and ((word >> 28) == 0xE):
        if (word & 0x01000000):  # BL
            return False
        return True  # B
    return False


def value_written_to_reg(text, vaddr, site, reg, max_words=12):
    """Look back from `site` for a constant load into `reg`, else None."""
    offset = site - vaddr
    idx = offset // 4
    if idx < 0 or idx >= len(text) // 4:
        return None
    for step in range(1, max_words + 1):
        j = idx - step
        if j < 0:
            break
        word = struct.unpack_from("<I", text, j * 4)[0]
        if arm_writes_reg(word, reg):
            value = arm_mov_imm(word, reg)
            if value is not None:
                return value
            return None
        if arm_is_branch_or_return(word):
            break
    return None


def scan_svcs(text, vaddr):
    """Return (unconditional sites, conditional sites) in .text.

    Kernel call numbers fit in one byte.  In a mixed ARM/Thumb image, a
    32-bit data or Thumb word can hit the same mask with a large immediate;
    the byte limit keeps those out.  For conditional sites a candidate must
    also sit in ARM code (enough neighbouring A32 AL words); literal pools and
    Thumb code fail that check.
    """
    nwords = len(text) // 4
    words = struct.unpack_from(f"<{nwords}I", text, 0)
    uncond = []
    cond = []
    for i, word in enumerate(words):
        if (word & 0x0F000000) != 0x0F000000:
            continue
        condition = word >> 28
        imm = word & 0xFFFFFF
        if imm > 0xFF or condition == 0xF:
            continue
        if condition == 0xE:
            uncond.append((vaddr + i * 4, imm))
            continue
        if imm == 0:
            # 0x3f000000 / 0xbf000000 are float 0.5 / -0.5 literals, not SVCs.
            continue
        lo = max(0, i - 8)
        hi = min(nwords, i + 9)
        al_neighbours = sum(
            1 for j in range(lo, hi)
            if j != i and (words[j] >> 28) == 0xE
        )
        if al_neighbours >= 8:
            cond.append((vaddr + i * 4, imm, condition))
    return uncond, cond


def scan_vmsr_fpscr(text, vaddr):
    """Return [(address, rt, constant_or_None)] for vmsr fpscr, rX."""
    hits = []
    for i in range(0, len(text) - 3, 4):
        word = struct.unpack_from("<I", text, i)[0]
        # A7.7.233 / A8.8.232: cond 1110 1110 0001 Rt 1010 0001 0000.
        # Rt is bits 15..12; the system register selector is bits 19..16 = 1.
        if (word & 0x0FFF0FFF) == 0x0EE10A10:
            site = vaddr + i
            rt = (word >> 12) & 0xF
            const = value_written_to_reg(text, vaddr, site, rt)
            hits.append((site, rt, const))
    return hits


def parse_romfs(path):
    with open(path, "rb") as f:
        hdr_bytes = f.read(0x28)
        if len(hdr_bytes) < 0x28:
            raise SystemExit("romfs.bin: short level-3 header")
        (hdr_len, dir_hash_off, dir_hash_len, dir_meta_off, dir_meta_len,
         file_hash_off, file_hash_len, file_meta_off, file_meta_len,
         file_data_off) = struct.unpack("<10I", hdr_bytes)
        sequential = (
            dir_hash_off == hdr_len and
            dir_meta_off == dir_hash_off + dir_hash_len and
            file_hash_off == dir_meta_off + dir_meta_len and
            file_meta_off == file_hash_off + file_hash_len and
            ((file_meta_off + file_meta_len + 15) & ~15) == file_data_off
        )
        if not sequential:
            raise SystemExit("romfs.bin: level-3 tables are not sequential")
        f.seek(dir_meta_off)
        dmeta = f.read(dir_meta_len)
        f.seek(file_meta_off)
        fmeta = f.read(file_meta_len)

    no_index = 0xFFFFFFFF
    dirs = {}
    off = 0
    while off + 0x18 <= len(dmeta):
        nlen = struct.unpack_from("<I", dmeta, off + 0x14)[0]
        if nlen > 0x1000 or off + 0x18 + nlen > len(dmeta):
            break
        sibling, child, first_file = struct.unpack_from("<III", dmeta, off + 4)
        raw = dmeta[off + 0x18:off + 0x18 + nlen]
        try:
            name = raw.decode("utf-16-le")
        except UnicodeDecodeError:
            name = ""
        dirs[off] = (sibling, child, first_file, name)
        off += 0x18 + ((nlen + 3) & ~3)

    files = {}
    off = 0
    while off + 0x20 <= len(fmeta):
        nlen = struct.unpack_from("<I", fmeta, off + 0x1C)[0]
        if nlen > 0x1000 or off + 0x20 + nlen > len(fmeta):
            break
        parent = struct.unpack_from("<I", fmeta, off)[0]
        sibling = struct.unpack_from("<I", fmeta, off + 4)[0]
        raw = fmeta[off + 0x20:off + 0x20 + nlen]
        try:
            name = raw.decode("utf-16-le")
        except UnicodeDecodeError:
            name = ""
        files[off] = (parent, sibling, name)
        off += 0x20 + ((nlen + 3) & ~3)

    if 0 not in dirs:
        raise SystemExit("romfs.bin: no root directory")
    counts = Counter()
    seen_dirs = set()
    pending = [0]
    while pending:
        d = pending.pop()
        if d in seen_dirs or d not in dirs:
            continue
        seen_dirs.add(d)
        sibling, child, fo, _ = dirs[d]
        while fo != no_index:
            if fo not in files:
                break
            parent, sibling, name = files[fo]
            ext = name.rsplit(".", 1)[1] if "." in name else "(none)"
            counts[ext] += 1
            fo = sibling
        c = child
        while c != no_index:
            pending.append(c)
            if c not in dirs:
                break
            c = dirs[c][0]
    return counts


def find_dump(repo_root, import_dir):
    for name in ("exheader.bin",):
        p = import_dir / name
        if p.is_file():
            return p.read_bytes(), "exheader.bin"
    drop = repo_root / "romfiles"
    candidates = []
    if drop.is_dir():
        for p in sorted(drop.rglob("*")):
            if p.suffix.lower() in (".cci", ".3ds"):
                candidates.append(p)
    for p in candidates:
        try:
            with open(p, "rb") as f:
                head = f.read(0x200)
                if len(head) < 0x200 or head[0x100:0x104] != b"NCSD":
                    continue
                part_off, part_units = struct.unpack_from("<II", head, 0x120)
                if part_units == 0:
                    continue
                ncch_off = part_off * 0x200
                f.seek(ncch_off)
                ncch = f.read(0x200)
                if len(ncch) < 0x200 or ncch[0x100:0x104] != b"NCCH":
                    continue
                exheader_size = struct.unpack_from("<I", ncch, 0x180)[0] or 0x400
                if exheader_size < 0x400:
                    continue
                f.seek(ncch_off + 0x200)
                exh = f.read(0x400)
                want = ncch[0x160:0x180]
                if hashlib.sha256(exh).digest() != want:
                    continue
                return exh, "dump"
        except OSError:
            continue
    return None, None


def read_exheader(import_dir):
    repo_root = Path(__file__).resolve().parent.parent
    ex, source = find_dump(repo_root, import_dir)
    if ex is None or len(ex) < 0x400:
        raise SystemExit("ExHeader not available: no verified exheader.bin or dump found")
    return ex


def kernel_release(ex):
    """The kernel release version the title asks for, or None.

    3dbrew "NCCH/Extended Header": the ARM11 kernel capabilities are 28 words at 0x170 of the ACI;
    the one whose top bits are 1111110 holds the version in bits 0-15, the major one in 8-15.
    """
    for word in struct.unpack_from("<28I", ex, 0x200 + 0x170):
        if word >> 25 == 0b1111110:
            return word & 0xFFFF
    return None


def main(argv):
    if len(argv) != 2:
        print("usage: python3 tools/inventory.py <import-dir>", file=sys.stderr)
        return 2
    import_dir = Path(argv[1])
    elf_path = import_dir / "code.elf"
    romfs_path = import_dir / "romfs.bin"
    if not elf_path.is_file():
        raise SystemExit(f"missing {elf_path}")
    if not romfs_path.is_file():
        raise SystemExit(f"missing {romfs_path}")

    text_vaddr, text = read_elf_text(elf_path)
    uncond, cond = scan_svcs(text, text_vaddr)

    print("== Kernel calls (unconditional svc, .text) ==")
    print(f"{'number':<8} {'name':<24} {'sites':>5}")
    counts = Counter(imm for _, imm in uncond)
    for num in sorted(counts, key=lambda x: (x, SVC_NAMES.get(x, "not sourced"))):
        print(f"0x{num:02x}     {SVC_NAMES.get(num, 'not sourced'):<24} {counts[num]:>5}")
    print(f"conditional svc sites: {len(cond)}")
    print(f"total unconditional svc sites: {len(uncond)}")
    print()

    print("== Threads (svc 0x08 sites) ==")
    print(f"{'site':<12} {'svc':<5} {'r4 (processor id)':<20}")
    for site, imm in uncond:
        if imm != 0x08:
            continue
        val = value_written_to_reg(text, text_vaddr, site, 4)
        shown = f"0x{val:08x}" if val is not None else "not a constant"
        print(f"0x{site:08x}  0x08  {shown}")
    print()

    print("== FPSCR writes (vmsr fpscr, rX) ==")
    print(f"{'address':<12} {'reg':<5} {'value':<14}")
    for site, rt, const in scan_vmsr_fpscr(text, text_vaddr):
        val = f"0x{const:08x}" if const is not None else "not a constant"
        print(f"0x{site:08x}  r{rt:<4} {val}")
    print()

    ex = read_exheader(import_dir)
    # 3dbrew "NCCH/Extended Header" (docs/reference/SOURCES.md): the ACI starts
    # at 0x200; its ARM11 local system capabilities have Flag1 at +0xC, Flag2
    # at +0xD and Flag0 at +0xE.
    flag0 = ex[0x20E]
    print("== ExHeader ==")
    print(f"Flag1: 0x{ex[0x20C]:02x} (offset 0x20C, bits not sourced)")
    print(f"Flag2: 0x{ex[0x20D]:02x} (offset 0x20D, bits not sourced)")
    print(f"Flag0: 0x{flag0:02x} (offset 0x20E)")
    print(f"ideal processor: {flag0 & 0x03}")
    print(f"affinity mask: {(flag0 >> 2) & 0x03}")
    print(f"Old3DS system mode: {(flag0 >> 4) & 0x0F}")
    print(f".code compressed: {'yes' if (ex[0x0D] & 0x01) else 'no'}")
    release = kernel_release(ex)
    print(f"kernel release version: {'not given' if release is None else f'0x{release:04x}'}")
    print()

    exts = parse_romfs(romfs_path)
    print("== RomFS files per extension ==")
    print(f"{'extension':<12} {'files':>6}")
    for ext, count in sorted(exts.items(), key=lambda kv: (-kv[1], kv[0])):
        print(f"{ext:<12} {count:>6}")
    print(f"total: {sum(exts.values())}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
