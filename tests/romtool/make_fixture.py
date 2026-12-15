#!/usr/bin/env python3
"""Generate a synthetic NCSD/NCCH/ExeFS/RomFS fixture for romtool tests.

No game data is involved: every byte here is invented. It exists so `romtool`
can be tested in CI without the user's ROM, and so the parser contract stays
pinned by a fixture rather than by whatever one cart dump happens to contain.
"""
import argparse
import hashlib
import struct
import sys

UNIT = 0x200


def pad(b):
    return b + b"\0" * (-len(b) % UNIT)


def arm_like_code(blocks=128):
    """Synthetic ARM-looking .code: our own hand-written words, not game data.

    Exists as the *positive control* for `romtool payload`: if the ARM-sanity
    metric were always-fail it would prove nothing on a real image, so a fixture
    has to make it say PASS too.
    """
    words = [
        0xE92D4FF0,  # push {r4-r11, lr}
        0xE1A00000,  # mov  r0, r0
        0xE24DD010,  # sub  sp, sp, #0x10
        0xE59D0004,  # ldr  r0, [sp, #4]
        0xE2800001,  # add  r0, r0, #1
        0xE58D0004,  # str  r0, [sp, #4]
        0xEB000000,  # bl   .+8
        0xEAFFFFFE,  # b    .
        0xE8BD8FF0,  # pop  {r4-r11, pc}
    ]
    return b"".join(struct.pack("<I", w) for _ in range(blocks) for w in words)


TEXT_BASE = 0x00100000
TEXT_PAGE = 0x2000
STACK_SIZE = 0x4000  # exheader +0x1C; `romtool elf` must carry it as PT_GNU_STACK
RODATA_PAGE = 0x1000

# The block head is the planted ARM prologue (STMDB sp!, {r4-r11, lr}: 0xE92D4xxx,
# LR bit in the list); every other word is neither an ARM nor a Thumb prologue.
TEXT_BLOCK = [
    0xE92D4FF0,  # ARM   push {r4-r11, lr}   <- planted prologue
    0xE1A00000,  # mov   r0, r0
    0xE24DD010,  # sub   sp, sp, #0x10
    0xE59D0004,  # ldr   r0, [sp, #4]
    0xE2800001,  # add   r0, r0, #1
    0xE58D0004,  # str   r0, [sp, #4]
    0xEB000000,  # bl    .+8
    0xEAFFFFFE,  # b     .
    0xE8BD8FF0,  # pop   {r4-r11, pc}
]
# Thumb-1 prologues are 16-bit: 1011 010M register_list, so 0xB5xx when M puts LR
# in the list. Two are planted here, at halfword indices 0 and 4.
THUMB_TAIL = [0xB5F0, 0x2200, 0x2301, 0x4770, 0xB510, 0x2000, 0xBD10, 0xBF00]
THUMB_PUSH_AT = (0, 4)
NO_PUSH = 0x4608     # mov r0, r1: a 16-bit word that is not a push
FILLER = 0xE1A00000  # mov r0, r0: AL (so the payload gate still passes), no prologue


def planted_text(blocks=128, prologues=True):
    """Synthetic .text whose prologue offsets are a fact of construction.

    Returns (bytes, planted) with planted = [(offset, 'arm' | 'thumb')]: the
    fixture's ground truth, so the test grades against what was written, not
    against a second scan that would share the tool's assumption.
    """
    head = TEXT_BLOCK[0] if prologues else FILLER
    out = bytearray()
    for _ in range(blocks):
        out += struct.pack("<I", head)
        for w in TEXT_BLOCK[1:]:
            out += struct.pack("<I", w)
    thumb_at = len(out)
    for i, h in enumerate(THUMB_TAIL):
        out += struct.pack("<H", h if (prologues or i not in THUMB_PUSH_AT) else NO_PUSH)
    while len(out) < TEXT_PAGE:
        out += struct.pack("<I", FILLER)
    assert len(out) == TEXT_PAGE, "text must be a whole number of pages"
    planted = []
    if prologues:
        stride = len(TEXT_BLOCK) * 4
        planted += [(i * stride, "arm") for i in range(blocks)]
        planted += [(thumb_at + i * 2, "thumb") for i in THUMB_PUSH_AT]
    return bytes(out), planted


# --- the CFG fixture: one list of layout constants -------------------------
# Offsets are into .text (vaddr = TEXT_BASE + offset); addresses are *names*, so a wrong
# offset cannot survive into the bytes and the expected graph is declared against them.
# The tail is a chain of blocks reached only by a call, one per block-ending form: the
# graph must contain each of them and no others, so a form the decoder forgets (no
# unresolved entry) fails as loudly as one it invents (an entry where there is none).
CFG_ELSE, CFG_THEN, CFG_JOIN, CFG_AFTER = 0x20, 0x14, 0x30, 0x3C
CFG_BL_PLD, CFG_BL_LDR, CFG_BL_BLX, CFG_BL_THUMB = 0x48, 0x4C, 0x50, 0x54  # dispatch
CFG_PLD, CFG_LDR_EVEN = 0x58, 0x5C       # the hint, then the even-base LDR pc
CFG_LDR_ODD = 0x64                       # ldr pc, [r1, #4]: the odd base
CFG_BLX, CFG_AFTER_BLX = 0x68, 0x6C      # blx <ARM callee>; the caller's next block
CFG_BLX_THUMB, CFG_BLX_TARGET = 0x70, 0x78
# The fall-through chain: block ends with no decoded target that control still passes -
# a call comes back, and a conditional instruction is skipped when its condition fails
# (A8.3). Each is one block, entered from the one before it by exactly that edge.
CFG_BL_FALL = 0x74                       # bl <the chain>, the word after the Thumb call
CFG_BXEQ, CFG_BLX_RM, CFG_LDRLS, CFG_ADDLS = 0x80, 0x88, 0x8C, 0x90
CFG_POPNE, CFG_MOVNE, CFG_BLXNE, CFG_BXNE, CFG_POP = 0x94, 0x98, 0x9C, 0xA0, 0xA4
# The encodings themselves, so the bytes and the expectation cannot drift apart.
LDR_PC_R0 = 0xE590F004   # ldr pc, [r0, #4]: A8.8.66, L = bit 20, Rn = bits 19-16
LDR_PC_R1 = 0xE591F004   # ldr pc, [r1, #4]: the odd base the old bit-16 test caught
PLD_R1 = 0xF5D1F000      # pld [r1]:          A8.8.89, cond 1111, bits 27-26 == 01
BLX_THUMB = 0xFB000000   # blx <Thumb>:       A8.8.27, H (bit 24) == 1
BX_LR = 0xE12FFF1E       # bx lr:             A8.8.26
MOV_PC_LR = 0xE1A0F00E   # mov pc, lr:        A8.8.105, the other return form
BXEQ_LR = 0x012FFF1E     # bxeq lr:           a return that is skipped when Z is clear
BLX_R3 = 0xE12FFF33      # blx r3:            A8.8.28, an indirect call
LDRLS_PC = 0x979FF100    # ldrls pc, [pc, r0, lsl #2]: the compiler's switch dispatch
ADDLS_PC = 0x908FF100    # addls pc, pc, r0, lsl #2:   the other switch dispatch
POPNE_PC = 0x18BD8010    # popne {r4, pc}:    LDM sp!, a conditional return
MOVNE_PC_LR = 0x11A0F00E # movne pc, lr
BLXNE_R3 = 0x112FFF33    # blxne r3:          a call either way
BXNE_R2 = 0x112FFF12     # bxne r2:           an indirect jump that can be skipped
POP_PC = 0xE8BD8010      # pop {r4, pc}:      unconditional, so the path ends here


def branch_word(pc, target, cond=0xE, link=False):
    """Encode B/BL between two text offsets: ARM ARM A5.6, offset = target-pc-8."""
    off = (target - (pc + 8)) >> 2
    assert -0x800000 <= off < 0x800000, (pc, target)
    return (cond << 28) | (0b101 << 25) | (int(link) << 24) | (off & 0xFFFFFF)


def blx_word(pc, target):
    """Encode BLX <immediate>: A8.8.27, `1111 101H imm24`, offset = target-pc-8.

    Bit 24 is H, which is bit 1 of the target address and therefore the interworking
    state, not an address bit: an ARM callee is word-aligned, so H is 0 here.
    """
    off = target - (pc + 8)
    assert target % 4 == 0 and off % 4 == 0, (pc, target)
    assert -0x800000 <= off < 0x800000, (pc, target)
    return 0xFA000000 | ((off >> 2) & 0xFFFFFF)


CFG_WORDS = [  # (offset, word): every word that is not padding
    (0x00, 0xE92D4FF0),                              # push {r4-r11, lr}: the seed
    (0x04, branch_word(0x04, CFG_BL_PLD, link=True)),  # bl <the dispatch chain>
    (0x08, 0xE1A00000),                              # mov r0, r0
    (0x0C, 0xE3500000),                              # cmp r0, #0
    (0x10, branch_word(0x10, CFG_ELSE, cond=0x1)),   # bne else
    (CFG_THEN, 0xE3A01001),                          # mov r1, #1
    (0x18, branch_word(0x18, CFG_JOIN)),             # b join
    (CFG_ELSE, 0xE3A01002),                          # mov r1, #2
    (0x24, branch_word(0x24, CFG_JOIN)),             # b join
    (CFG_JOIN, 0xE2822001),                          # add r2, r1, #1
    (0x34, 0xE3520008),                              # cmp r2, #8
    (0x38, branch_word(0x38, CFG_JOIN, cond=0xB)),   # blt join: backward, self-loop
    (CFG_AFTER, 0xE12FFF13),                         # bx r3: the indirect branch
    (CFG_BL_PLD, branch_word(CFG_BL_PLD, CFG_PLD, link=True)),    # bl <pld block>
    (CFG_BL_LDR, branch_word(CFG_BL_LDR, CFG_LDR_ODD, link=True)),  # bl <odd base>
    (CFG_BL_BLX, branch_word(CFG_BL_BLX, CFG_BLX, link=True)),    # bl <blx block>
    (CFG_BL_THUMB, branch_word(CFG_BL_THUMB, CFG_BLX_THUMB, link=True)),
    (CFG_PLD, PLD_R1),                               # pld [r1]: a hint, not a jump
    (CFG_LDR_EVEN, LDR_PC_R0),                       # ldr pc, [r0, #4]
    (CFG_LDR_ODD, LDR_PC_R1),                        # ldr pc, [r1, #4]
    (CFG_BLX, blx_word(CFG_BLX, CFG_BLX_TARGET)),    # blx <callee>: an unconditional call
    (CFG_AFTER_BLX, MOV_PC_LR),                      # mov pc, lr: return
    (CFG_BLX_THUMB, BLX_THUMB),                      # blx <Thumb callee>: not an ARM block
    (CFG_BL_FALL, branch_word(CFG_BL_FALL, CFG_BXEQ, link=True)),  # reached by falling through
    (CFG_BLX_TARGET, BX_LR),                         # bx lr: return
    (CFG_BXEQ, 0xE3500000),                          # cmp r0, #0
    (CFG_BXEQ + 4, BXEQ_LR),
    (CFG_BLX_RM, BLX_R3),
    (CFG_LDRLS, LDRLS_PC),
    (CFG_ADDLS, ADDLS_PC),
    (CFG_POPNE, POPNE_PC),
    (CFG_MOVNE, MOVNE_PC_LR),
    (CFG_BLXNE, BLXNE_R3),
    (CFG_BXNE, BXNE_R2),
    (CFG_POP, POP_PC),
]
# (start, instruction offsets, terminator, [(target offset, edge kind)])
CFG_BLOCKS = [
    (0x00, [0x00, 0x04], "branch", [(CFG_BL_PLD, "call"), (0x08, "fallthrough")]),
    (0x08, [0x08, 0x0C, 0x10], "cond-branch",
     [(CFG_ELSE, "branch"), (CFG_THEN, "fallthrough")]),
    (CFG_THEN, [CFG_THEN, 0x18], "branch", [(CFG_JOIN, "branch")]),
    (CFG_ELSE, [CFG_ELSE, 0x24], "branch", [(CFG_JOIN, "branch")]),
    (CFG_JOIN, [CFG_JOIN, 0x34, 0x38], "cond-branch",
     [(CFG_JOIN, "branch"), (CFG_AFTER, "fallthrough")]),
    (CFG_AFTER, [CFG_AFTER], "unresolved", []),
    (CFG_BL_PLD, [CFG_BL_PLD], "branch",
     [(CFG_PLD, "call"), (CFG_BL_LDR, "fallthrough")]),
    (CFG_BL_LDR, [CFG_BL_LDR], "branch",
     [(CFG_LDR_ODD, "call"), (CFG_BL_BLX, "fallthrough")]),
    (CFG_BL_BLX, [CFG_BL_BLX], "branch",
     [(CFG_BLX, "call"), (CFG_BL_THUMB, "fallthrough")]),
    (CFG_BL_THUMB, [CFG_BL_THUMB], "branch",
     [(CFG_BLX_THUMB, "call"), (CFG_PLD, "fallthrough")]),
    (CFG_PLD, [CFG_PLD, CFG_LDR_EVEN], "unresolved", []),   # the hint runs into the load
    (CFG_LDR_ODD, [CFG_LDR_ODD], "unresolved", []),
    (CFG_BLX, [CFG_BLX], "branch",
     [(CFG_BLX_TARGET, "call"), (CFG_AFTER_BLX, "fallthrough")]),
    (CFG_AFTER_BLX, [CFG_AFTER_BLX], "return", []),
    (CFG_BLX_THUMB, [CFG_BLX_THUMB], "unresolved", [(CFG_BL_FALL, "fallthrough")]),
    (CFG_BL_FALL, [CFG_BL_FALL], "branch",
     [(CFG_BXEQ, "call"), (CFG_BLX_TARGET, "fallthrough")]),
    (CFG_BLX_TARGET, [CFG_BLX_TARGET], "return", []),
    (CFG_BXEQ, [CFG_BXEQ, CFG_BXEQ + 4], "return", [(CFG_BLX_RM, "fallthrough")]),
    (CFG_BLX_RM, [CFG_BLX_RM], "unresolved", [(CFG_LDRLS, "fallthrough")]),
    (CFG_LDRLS, [CFG_LDRLS], "unresolved", [(CFG_ADDLS, "fallthrough")]),
    (CFG_ADDLS, [CFG_ADDLS], "unresolved", [(CFG_POPNE, "fallthrough")]),
    (CFG_POPNE, [CFG_POPNE], "return", [(CFG_MOVNE, "fallthrough")]),
    (CFG_MOVNE, [CFG_MOVNE], "return", [(CFG_BLXNE, "fallthrough")]),
    (CFG_BLXNE, [CFG_BLXNE], "unresolved", [(CFG_BXNE, "fallthrough")]),
    (CFG_BXNE, [CFG_BXNE], "unresolved", [(CFG_POP, "fallthrough")]),
    (CFG_POP, [CFG_POP], "return", []),
]
# Two unresolved entries with one reason: an even and an odd LDR-pc base, which is the
# pair the old bit-16 test told apart. The hint at CFG_PLD has no entry of its own.
UNRESOLVED = [(CFG_AFTER, "bx-rm"), (CFG_LDR_EVEN, "ldr-pc"), (CFG_LDR_ODD, "ldr-pc"),
              (CFG_BLX_THUMB, "blx-thumb"), (CFG_BLX_RM, "blx-rm"), (CFG_LDRLS, "ldr-pc"),
              (CFG_ADDLS, "dp-pc"), (CFG_BLXNE, "blx-rm"), (CFG_BXNE, "bx-rm")]
# Properties the expected graph must show, as names rather than counts: the check reads
# these, so a decoder that stops seeing one of the classes fails on that line, not on a
# total that three different bugs could keep equal.
CFG_PROBES = [
    ("ldr-pc", CFG_LDR_EVEN),
    ("ldr-pc", CFG_LDR_ODD),
    ("hint", CFG_PLD),                    # a block start that must not be unresolved
    ("call", CFG_BLX, CFG_BLX_TARGET),    # exactly one call edge, and it is this one
    ("reason", CFG_BLX_THUMB, "blx-thumb"),   # a Thumb callee is named, not guessed at
    ("ldr-pc", CFG_LDRLS),
    # `falls`: the block ending at the first address continues at the second - a call, or a
    # conditional end. `stops`: an unconditional jump or return has no way on.
    ("falls", CFG_BLX_THUMB, CFG_BL_FALL),    # blx <Thumb>: a call comes back
    ("falls", CFG_BXEQ + 4, CFG_BLX_RM),      # bxeq lr
    ("falls", CFG_BLX_RM, CFG_LDRLS),         # blx r3
    ("falls", CFG_LDRLS, CFG_ADDLS),          # ldrls pc, [...]
    ("falls", CFG_ADDLS, CFG_POPNE),          # addls pc, ...
    ("falls", CFG_POPNE, CFG_MOVNE),          # popne {..., pc}
    ("falls", CFG_MOVNE, CFG_BLXNE),          # movne pc, lr
    ("falls", CFG_BLXNE, CFG_BXNE),           # blxne r3
    ("falls", CFG_BXNE, CFG_POP),             # bxne r2
    ("stops", CFG_AFTER),                     # bx r3
    ("stops", CFG_LDR_EVEN),                  # ldr pc, [r0, #4]
    ("stops", CFG_AFTER_BLX),                 # mov pc, lr
    ("stops", CFG_BLX_TARGET),                # bx lr
    ("stops", CFG_POP),                       # pop {r4, pc}
]


def cfg_text(variant):
    """Synthetic .text whose blocks are a fact of construction, plus the sidecar lines
    the test grades against. `planted`: straight-line entry, conditional branch, two
    arms, a join, one backward branch (a loop), one indirect branch, and the tail of
    block-ending forms below. `selfloop`: one branch to itself and nothing else - it
    terminates only if the pass keeps a visited set, and being prologue-free it is also
    the base-only seed case; it plants none of the tail, so it is also the negative
    direction for every one of those forms.
    """
    if variant == "selfloop":
        words, blocks = [(0x00, 0xEAFFFFFE)], [(0x00, [0x00], "branch", [(0x00, "branch")])]
        unresolved, probes, seeds, arm = [], [], "image-base", 0
    else:
        words, blocks, unresolved = CFG_WORDS, CFG_BLOCKS, UNRESOLVED
        probes, seeds, arm = CFG_PROBES, "prologues+image-base", 1
    out = bytearray(struct.pack("<I", FILLER) * (TEXT_PAGE // 4))
    for off, w in words:
        struct.pack_into("<I", out, off, w)
    # The seed set is a fact of construction: count it in the bytes (a filler that
    # accidentally is a prologue would silently change the seed set).
    halves = [struct.unpack_from("<H", out, o)[0] for o in range(0, TEXT_PAGE, 2)]
    words32 = [struct.unpack_from("<I", out, o)[0] for o in range(0, TEXT_PAGE, 4)]
    assert sum((w & 0xFFFFC000) == 0xE92D4000 for w in words32) == arm, "ARM prologues"
    assert not [h for h in halves if (h & 0xFF00) == 0xB500], "a Thumb prologue"
    sidecar = [f"seeds {seeds}"]
    for start, offs, term, succ in blocks:
        sidecar.append(f"node {TEXT_BASE + start:08x} {len(offs) * 4} {len(offs)} {term}")
        sidecar += [f"edge {TEXT_BASE + start:08x} {TEXT_BASE + to:08x} {kind}"
                    for to, kind in succ]
    sidecar += [f"unresolved {TEXT_BASE + at:08x} {why}" for at, why in unresolved]
    sidecar += ["probe " + " ".join(
        [what] + [f"{TEXT_BASE + a:08x}" if isinstance(a, int) else a for a in addrs])
        for what, *addrs in probes]
    return bytes(out), sidecar


def rodata_blob():
    """Prologue-shaped words where no code lives: the decoy set.

    The ELF maps this as a non-executable PT_LOAD, so a scan that honours the
    segment flags cannot find them; one that greps the whole image turns every one
    into a "function". Returns (bytes, decoys) like planted_text.
    """
    out = bytearray()
    decoys = []
    while len(out) + 32 <= RODATA_PAGE:
        decoys.append((len(out), "arm"))          # 0xE92D4FF0
        out += struct.pack("<I", 0xE92D4FF0)
        decoys.append((len(out), "thumb"))        # 0xB5F0
        out += struct.pack("<HH", 0xB5F0, 0x4770)
        out += b"synthetic rodata string\0"
    return bytes(out).ljust(RODATA_PAGE, b"\0"), decoys


def noise_code(n):
    """Deterministic filler: a payload that is not code and not a known codec."""
    out = bytearray()
    x = 0x12345678
    for _ in range(n):
        x = (1103515245 * x + 12345) & 0xFFFFFFFF
        out.append((x >> 16) & 0xFF)
    return bytes(out)


NO_INDEX = 0xFFFFFFFF
NODE_ALIGN = 4


def _pad4(b):
    return b + b"\0" * (-len(b) % NODE_ALIGN)


def write_raw_blob(path, code_offset=0x4000, code_blocks=128, total=0x14000):
    """A blob with no container: noise, a known code region, more noise.

    This is the positive control for `romtool raw`, which finds a decoded
    program image inside an arbitrary blob. The location is known here so the
    sweep can be graded, not merely observed.
    """
    code = arm_like_code(code_blocks)
    data = bytearray(noise_code(total))
    if code_offset + len(code) > total:
        data.extend(bytes(code_offset + len(code) - total))
    data[code_offset:code_offset + len(code)] = code
    with open(path, "wb") as f:
        f.write(bytes(data))


def lzrev_encode(plain):
    """Our own LZrev encoder: the positive control for `romtool decode`.

    Written from the public LZrev format description in the reverse direction
    (src and dst both consumed from the high end down, header as a footer, match
    copies from disp+3). Greedy: only needs to be correct, not small. Synthetic
    input only - this never touches game data.
    """
    out = plain
    D = len(out)
    i = D - 1
    groups, toks, flags = [], [], 0

    def flush():
        nonlocal toks, flags
        if not toks:
            return
        f = (flags << (8 - len(toks))) & 0xFF   # first token must land on bit 7
        groups.append(b"".join(reversed(toks)) + bytes([f]))
        toks, flags = [], 0

    while i >= 0:
        best = (0, 0)
        hi = min(0x1002, D - 1 - i)
        for ln in range(min(18, i + 1), 2, -1):
            hit = None
            for disp in range(3, hi + 1):
                if out[i - ln + 1:i + 1] == out[i - ln + 1 + disp:i + 1 + disp]:
                    hit = disp
                    break
            if hit:
                best = (ln, hit)
                break
        if best[0]:
            ln, disp = best
            b0 = ((ln - 3) << 4) | ((disp - 3) >> 8)
            b1 = (disp - 3) & 0xFF
            toks.append(bytes([b1, b0]))        # decoder reads b0 at the higher address
            flags = (flags << 1) | 1
            i -= ln
        else:
            toks.append(bytes([out[i]]))
            flags <<= 1
            i -= 1
        if len(toks) == 8:
            flush()
    flush()
    low = i + 1
    body = b"".join(reversed(groups))
    delta = D - (low + len(body) + 8)
    if delta <= 0:
        raise SystemExit("fixture does not compress: choose a larger or more "
                         "repetitive code image")
    footer = struct.pack("<I", len(body) + 8)[:3] + bytes([8]) + struct.pack("<I", delta)
    return out[:low] + body + footer


def build_romfs(tamper_extent=False, tamper_cycle=False, tamper_merkle=False):
    """A minimal but structurally real RomFS: IVFC header, 4 sequential Level-3
    tables, offset-linked directory/file nodes, then the file data.

    Mirrors 3dbrew's RomFS layout, including the field this repo got wrong for a
    while: a file entry's +0x04 is the *next sibling file*, and the data offset
    is a u64 at +0x08.
    """
    tree = {
        "": [("root.bin", b"ROOT" + b"\x01\x00\x00\x00" + b"\xAA" * 12)],
        "dir1": [("item.bin", b"ITEM" + b"\xBB" * 29)],
        "dir2": [("sound.bin", b"BLOB" + b"\xCC" * 27),
                  ("stream.bin", b"STRM" + b"\xDD" * 27)],
    }
    subdirs = ["dir1", "dir2"]

    # File data first: 16-byte aligned, like the real thing.
    data = b""
    placements = {}
    for d in [""] + subdirs:
        for name, blob in tree[d]:
            while len(data) % 16:
                data += b"\0"
            placements[(d, name)] = (len(data), len(blob))
            data += blob

    # Directory metadata: root at offset 0, then the subdirectories.
    dir_meta = bytearray()
    dir_off = {}
    for i, d in enumerate([""] + subdirs):
        dir_off[d] = len(dir_meta)
        enc = d.encode("utf-16-le")
        dir_meta += b"\0" * 0x14 + struct.pack("<I", len(enc)) + _pad4(enc)

    # File metadata: root's files, then each subdirectory's.
    file_meta = bytearray()
    file_off = {}
    for d in [""] + subdirs:
        for name, blob in tree[d]:
            file_off[(d, name)] = len(file_meta)
            off, size = placements[(d, name)]
            file_meta += struct.pack("<II", dir_off[d], NO_INDEX)
            file_meta += struct.pack("<QQ", off, size)
            file_meta += struct.pack("<II", NO_INDEX, len(name.encode("utf-16-le")))
            file_meta += _pad4(name.encode("utf-16-le"))

    direct = [dir_off[d] for d in subdirs]
    for i, d in enumerate([""] + subdirs):
        first_file = file_off.get((d, tree[d][0][0]), NO_INDEX) if tree[d] else NO_INDEX
        sibling = direct[direct.index(dir_off[d]) + 1] if d in subdirs and direct.index(dir_off[d]) + 1 < len(direct) else NO_INDEX
        child = direct[0] if d == "" and direct else NO_INDEX
        struct.pack_into("<IIII", dir_meta, dir_off[d], dir_off[d], sibling, child, first_file)
    for d in [""] + subdirs:
        for i, (name, _) in enumerate(tree[d]):
            if i + 1 < len(tree[d]):
                nxt = file_off[(d, tree[d][i + 1][0])]
            else:
                nxt = NO_INDEX
            struct.pack_into("<I", file_meta, file_off[(d, name)] + 4, nxt)

    if tamper_cycle:
        # A directory that is its own sibling: the walk must report, not loop.
        struct.pack_into("<I", dir_meta, dir_off["dir2"] + 4, dir_off["dir2"])
    if tamper_extent:
        # Last file claims data past the end of the file-data region.
        d, name = "dir2", "stream.bin"
        struct.pack_into("<Q", file_meta, file_off[(d, name)] + 0x10, 1 << 40)

    dir_hash = b"\xFF" * 12          # 3 buckets, unused by a walk
    file_hash = b"\xFF" * 12
    tables = [dir_hash, _pad4(dir_meta), file_hash, _pad4(file_meta)]
    header_len = 0x28
    off = header_len
    offsets = []
    for t in tables:
        assert len(t) % 16 == 0 or True
        offsets.append(off)
        off += len(t)
    while off % 16:
        off += 1
    file_data_off = off
    body_len = file_data_off + len(data)

    body = bytearray()
    body += struct.pack("<10I", header_len, offsets[0], len(tables[0]),
                        offsets[1], len(tables[1]), offsets[2], len(tables[2]),
                        offsets[3], len(tables[3]), file_data_off)
    for t in tables:
        body += t
    body += b"\0" * (file_data_off - len(body))
    body += data
    del body_len

    # The IVFC hash tree: one 4096-byte block at each level, so the chain is
    # master -> level1 -> level2 -> level3 with one hash per level. Blocks are
    # hashed zero-padded to the full block size, as the real container does.
    block = 0x1000

    def padded(b):
        return b + b"\0" * (-len(b) % block)

    l2_hash = hashlib.sha256(padded(body)).digest()      # hashes level-3 data
    l1_hash = hashlib.sha256(padded(l2_hash)).digest()   # hashes the level-2 array
    master = hashlib.sha256(padded(l1_hash)).digest()    # hashes the level-1 array
    if tamper_merkle:
        l2_hash = bytes(32)                              # level 1 -> level 2 breaks

    romfs = bytearray(0x1000)
    romfs[0:4] = b"IVFC"
    struct.pack_into("<I", romfs, 0x04, 0x00010000)
    struct.pack_into("<I", romfs, 0x08, len(master))     # master hash array size
    struct.pack_into("<Q", romfs, 0x0C, 0)               # level 1 logical offset
    struct.pack_into("<Q", romfs, 0x14, len(l1_hash))    # level 1 array size
    struct.pack_into("<I", romfs, 0x1C, 12)              # block size, log2
    struct.pack_into("<Q", romfs, 0x24, 0x8000)          # level 2 logical offset
    struct.pack_into("<Q", romfs, 0x2C, len(l2_hash))    # level 2 array size
    struct.pack_into("<I", romfs, 0x34, 12)
    struct.pack_into("<Q", romfs, 0x3C, 0x1000)          # level 3 logical offset
    struct.pack_into("<Q", romfs, 0x44, len(body))       # level 3 logical size
    struct.pack_into("<I", romfs, 0x4C, 12)
    romfs[0x60:0x60 + len(master)] = master
    romfs += padded(body)                                # level 3 at 0x1000
    romfs += l1_hash + b"\0" * (block - 32)              # level 1 array
    romfs += l2_hash + b"\0" * (block - 32)              # level 2 array
    return bytes(romfs).ljust(-(-len(romfs) // UNIT) * UNIT, b"\0")


def icon_pixel(x, y):
    """The synthetic icon's pattern, 5/6/5 bits."""
    return (x * 31 // 47, y * 63 // 47, (x ^ y) & 31)


def smdh_icon():
    """A synthetic SMDH (0x36c0 bytes): magic 'SMDH', the large 48x48 RGB565 icon at
    0x24C0 in 8x8 tiles, the tiles row by row, inside a tile the index interleaving
    x (bits 0, 2, 4) and y (bits 1, 3, 5)."""
    d = bytearray(0x36C0)
    d[0:4] = b"SMDH"
    for ty in range(6):
        for tx in range(6):
            for i in range(64):
                x = tx * 8 + ((i & 1) | ((i >> 1) & 2) | ((i >> 2) & 4))
                y = ty * 8 + (((i >> 1) & 1) | ((i >> 2) & 2) | ((i >> 3) & 4))
                r, g, b = icon_pixel(x, y)
                struct.pack_into("<H", d, 0x24C0 + 2 * ((ty * 6 + tx) * 64 + i), (r << 11) | (g << 5) | b)
    return bytes(d)


def build(tamper_exheader=False, tamper_exefs=False, tamper_superblock=False,
          tamper_code_hash=False, tamper_romfs_extent=False,
          tamper_romfs_cycle=False, tamper_merkle=False, code_kind="arm",
          tamper_unused_hash=False, code_compressed=False, flag_compressed=False,
          code_noprologues=False, cfg_variant=None, icon=False):
    # --- ExeFS: a fake ".code" plus banner and logo --------------------------
    # .code is the flat image the exheader's Code Set Info describes: .text then
    # .rodata, each whole pages. The compressed fixture stays single-segment, so the
    # codec gate keeps measuring exactly what it measured before.
    cfg_sidecar = None
    if code_kind == "arm" and cfg_variant:
        # Blocks from the layout constants: the graph is written out here, not derived
        # from the tool later.
        text, cfg_sidecar = cfg_text(cfg_variant)
        planted = []
        rodata, decoys = rodata_blob()
    elif code_kind == "arm":
        text, planted = planted_text(prologues=not code_noprologues)
        rodata, decoys = rodata_blob()
    else:
        text, planted = noise_code(TEXT_PAGE), []
        rodata, decoys = b"", []
    if code_compressed:
        # Page-aligned, because a real .code is: the exheader describes the decoded
        # image's page span, and `romtool payload` checks the decode against it.
        text = (arm_like_code() * 2)[:0x2000].ljust(0x2000, b"\0")
        rodata, planted, decoys = b"", [], []
        code = lzrev_encode(text)
    else:
        code = text + rodata
    files = [
        (".code", code),
        ("banner", b"B" * 0x40),
        ("logo", b"L" * 0x20),
    ] + ([("icon", smdh_icon())] if icon else [])
    header = bytearray(0x200)
    blob = b""
    for i, (name, data) in enumerate(files):
        header[i * 16:i * 16 + 8] = name.encode().ljust(8, b"\0")
        struct.pack_into("<II", header, i * 16 + 8, len(blob), len(data))
        # ExeFS hashes are stored in reverse order: the hash at offset 0x1E0
        # corresponds to the first ExeFS section.
        digest = hashlib.sha256(data).digest()
        if tamper_code_hash and name == ".code":
            digest = bytes(32)
        header[0x200 - 32 * (i + 1):0x200 - 32 * i] = digest
        blob += data.ljust(0x40, b"\0")
    # Rewriting slots for entries that do not exist, *and rehashing the superblock*,
    # must still verify: a rebuild tool can produce that. It does not mean the slots
    # are free to vary in a shipped container - the ExeFS superblock hash covers
    # 0..0x1FF, so they are authenticated; --tamper-unused-hash only proves romtool
    # checks per-file hashes rather than hashing the whole region as if slots were
    # file data.
    if tamper_unused_hash:
        for i in range(len(files), 10):
            header[0x200 - 32 * (i + 1):0x200 - 32 * i] = b"\xAB" * 32
    exefs = bytes(header) + blob
    exefs = exefs.ljust(-(-len(exefs) // UNIT) * UNIT, b"\0")

    # --- RomFS: a real (tiny) FST, so romtool tree/get are testable ----------
    romfs = build_romfs(tamper_romfs_extent, tamper_romfs_cycle, tamper_merkle)

    # --- ExHeader: 0x400 bytes whose sha256 goes into the NCCH header -------
    # Code Set Info: three {address, page count, size} segment triples, chained
    # so page_align(addr[i] + size[i]) == addr[i+1].
    exheader = bytearray(0x400)
    exheader[0:8] = b"CtrApp\0\0"
    # ExHeader+0x0D bit 0 = Compressed .code file.
    if code_compressed or flag_compressed:
        exheader[0x0D] |= 0x01
    struct.pack_into("<Q", exheader, 0x200, 0x0004000000001234)
    addr = TEXT_BASE
    for i, (field, size) in enumerate(((0x010, len(text)), (0x020, len(rodata)),
                                       (0x030, 0))):
        struct.pack_into("<III", exheader, field, addr, -(-size // 0x1000), size)
        addr = (addr + size + 0xFFF) & ~0xFFF
    struct.pack_into("<I", exheader, 0x03C, 0x1000)          # bss
    struct.pack_into("<I", exheader, 0x01C, STACK_SIZE)      # main-thread stack
    exh_hash = hashlib.sha256(bytes(exheader)).digest()
    if tamper_exheader:
        exh_hash = bytes(32)

    # --- NCCH: header(0x200) + exheader(0x400) + plain(0x200) = 0x800 -------
    exefs_units = len(exefs) // UNIT
    exefs_off = 6                      # 0xC00, leaves room for header+exheader
    romfs_off = exefs_off + exefs_units
    romfs_units = len(romfs) // UNIT

    ncch = bytearray(0x200)
    ncch[0x100:0x104] = b"NCCH"   # 0x100-byte signature precedes the magic
    struct.pack_into("<I", ncch, 0x104, romfs_off + romfs_units)
    struct.pack_into("<Q", ncch, 0x108, 0x0003503000000001)
    struct.pack_into("<I", ncch, 0x110, 0x00020001)
    struct.pack_into("<Q", ncch, 0x114, 0x0004000000001234)
    ncch[0x150:0x160] = b"SYNTHETIC1".ljust(16, b"\0")
    ncch[0x160:0x180] = exh_hash
    struct.pack_into("<I", ncch, 0x180, 0x400)     # exheader size
    struct.pack_into("<I", ncch, 0x190, 5)         # plain offset (units)
    struct.pack_into("<I", ncch, 0x194, 1)         # plain size
    struct.pack_into("<I", ncch, 0x1A0, exefs_off if not tamper_exefs else 0x7FFFFF)
    struct.pack_into("<I", ncch, 0x1A4, exefs_units)
    struct.pack_into("<I", ncch, 0x1A8, 1)
    struct.pack_into("<I", ncch, 0x1B0, romfs_off)
    struct.pack_into("<I", ncch, 0x1B4, romfs_units)
    struct.pack_into("<I", ncch, 0x1B8, 1)
    # Superblock hashes cover the first 0x200 bytes of each region, so they
    # authenticate the entry table .code is read through. --tamper-superblock
    # breaks that on purpose.
    sb = bytes(32) if tamper_superblock else hashlib.sha256(exefs[:0x200]).digest()
    ncch[0x1C0:0x1E0] = sb
    ncch[0x1E0:0x200] = hashlib.sha256(romfs[:0x200]).digest()

    image = bytes(ncch) + bytes(exheader) + b"\0" * 0x200      # -> 0x800
    image = image.ljust(exefs_off * UNIT, b"\0")               # -> 0xC00
    image += exefs + romfs
    image = image.ljust(-(-len(image) // UNIT) * UNIT, b"\0")

    # --- NCSD ---------------------------------------------------------------
    head = bytearray(0x200)
    head[0x100:0x104] = b"NCSD"
    struct.pack_into("<I", head, 0x104, (0x4000 + len(image)) // UNIT)
    struct.pack_into("<Q", head, 0x108, 0x0003503000000001)
    struct.pack_into("<I", head, 0x120, 0x20)                  # partition 0 @0x4000
    struct.pack_into("<I", head, 0x124, len(image) // UNIT)
    out = bytes(head) + b"\0" * (0x4000 - 0x200) + image
    # The planted offsets in virtual addresses: what the symtab test grades against.
    rodata_at = (TEXT_BASE + len(text) + 0xFFF) & ~0xFFF
    sidecar = [("text", kind, TEXT_BASE + off) for off, kind in planted]
    sidecar += [("rodata", kind, rodata_at + off) for off, kind in decoys]
    return out.ljust(-(-len(out) // UNIT) * UNIT, b"\0"), sidecar, cfg_sidecar


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out", nargs="?", help="CCI path (omitted for --raw-blob)")
    ap.add_argument("--tamper-exheader", action="store_true")
    ap.add_argument("--tamper-exefs", action="store_true")
    ap.add_argument("--tamper-superblock", action="store_true")
    ap.add_argument("--tamper-code-hash", action="store_true")
    ap.add_argument("--tamper-romfs-extent", action="store_true")
    ap.add_argument("--tamper-romfs-cycle", action="store_true")
    ap.add_argument("--tamper-merkle", action="store_true")
    ap.add_argument("--tamper-unused-hash", action="store_true")
    ap.add_argument("--code-compressed", action="store_true",
                    help="store .code LZrev-compressed and set the exheader flag")
    ap.add_argument("--compressed-lie", action="store_true",
                    help="set the compressed flag but store plaintext: the decoder "
                         "must refuse it, not report garbage as code")
    ap.add_argument("--raw-blob", metavar="PATH",
                    help="write a containerless blob with a known code region")
    ap.add_argument("--raw-nocode-blob", metavar="PATH",
                    help="write a containerless blob with no code in it")
    ap.add_argument("--code-noise", action="store_true",
                    help="write a .code that is not ARM code (payload gate FAIL)")
    ap.add_argument("--cfg", choices=["planted", "selfloop"],
                    help="plant .text from the CFG constants, graph to <cci>.cfg")
    ap.add_argument("--code-noprologues", action="store_true",
                    help="ARM-ish .text that contains no prologue: the symtab must "
                         "come back empty while the .rodata decoys stay in the image")
    ap.add_argument("--icon", action="store_true",
                    help="add an ExeFS icon: a synthetic SMDH with a known 48x48 pattern")
    a = ap.parse_args()
    if a.raw_nocode_blob:
        write_raw_blob(a.raw_nocode_blob, code_blocks=0)
        print(f"wrote {a.raw_nocode_blob} (raw blob, no code)")
        return
    if a.raw_blob:
        write_raw_blob(a.raw_blob)
        print(f"wrote {a.raw_blob} (raw blob, code region at 0x4000)")
        return
    code_kind = "noise" if a.code_noise else "arm"
    data, sidecar, cfg_sidecar = build(a.tamper_exheader, a.tamper_exefs, a.tamper_superblock,
                          a.tamper_code_hash, a.tamper_romfs_extent,
                          a.tamper_romfs_cycle, a.tamper_merkle, code_kind,
                          a.tamper_unused_hash, a.code_compressed,
                          a.code_compressed or a.compressed_lie,
                          a.code_noprologues, a.cfg, a.icon)
    with open(a.out, "wb") as f:
        f.write(data)
    with open(a.out + ".prologues", "w") as f:
        f.write("# planted by make_fixture.py: <segment> <kind> <vaddr>, synthetic\n")
        for where, kind, addr in sidecar:
            f.write(f"{where} {kind} {addr:08x}\n")
    if cfg_sidecar:
        open(a.out + ".cfg", "w").write("\n".join(cfg_sidecar) + "\n")
    print(f"wrote {a.out} ({len(data)} B)")


if __name__ == "__main__":
    sys.exit(main())
