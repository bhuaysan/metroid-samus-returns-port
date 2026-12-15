#!/bin/sh
# tests/romtool: romtool on synthetic containers: verif, raw, payload, decode, extract, elf, tree, get, romfs-range, check, import, selftest.
# Run by tests/run.sh, or alone: sh tests/romtool/run.sh
. "$(dirname "$0")/../lib.sh"
ROMTOOL="$BUILD/romtool"
[ -x "$ROMTOOL" ] || { echo "FAIL: build romtool first (cmake --build $BUILD)"; exit 1; }
MKFIX=tests/romtool/make_fixture.py

genfix "$FIX/good.cci" python3 "$MKFIX" "$FIX/good.cci" >/dev/null
genfix "$FIX/bad-exheader.cci" python3 "$MKFIX" "$FIX/bad-exheader.cci" --tamper-exheader >/dev/null
genfix "$FIX/bad-exefs.cci" python3 "$MKFIX" "$FIX/bad-exefs.cci" --tamper-exefs >/dev/null
genfix "$FIX/bad-superblock.cci" python3 "$MKFIX" "$FIX/bad-superblock.cci" --tamper-superblock >/dev/null
genfix "$FIX/bad-payload.cci" python3 "$MKFIX" "$FIX/bad-payload.cci" --code-noise >/dev/null
genfix "$FIX/bad-codehash.cci" python3 "$MKFIX" "$FIX/bad-codehash.cci" --tamper-code-hash >/dev/null
genfix "$FIX/bad-romfs-extent.cci" python3 "$MKFIX" "$FIX/bad-romfs-extent.cci" --tamper-romfs-extent >/dev/null
genfix "$FIX/bad-romfs-cycle.cci" python3 "$MKFIX" "$FIX/bad-romfs-cycle.cci" --tamper-romfs-cycle >/dev/null
genfix "$FIX/bad-merkle.cci" python3 "$MKFIX" "$FIX/bad-merkle.cci" --tamper-merkle >/dev/null
genfix "$FIX/unused-hash.cci" python3 "$MKFIX" "$FIX/unused-hash.cci" --tamper-unused-hash >/dev/null
python3 "$MKFIX" --raw-blob "$FIX/blob.bin" >/dev/null
python3 "$MKFIX" --raw-nocode-blob "$FIX/nocode.bin" >/dev/null
genfix "$FIX/compressed.cci" python3 "$MKFIX" "$FIX/compressed.cci" --code-compressed >/dev/null
genfix "$FIX/lie.cci" python3 "$MKFIX" "$FIX/lie.cci" --compressed-lie >/dev/null
: > "$FIX/empty.bin"

expect 0 "verif accepts a well-formed dump"      "$ROMTOOL" verif "$FIX/good.cci"
case "$LAST_OUT" in
  *"exheader sha256"*"decrypted + intact"*) echo "ok:   verif reports the decryption check" ;;
  *) echo "FAIL: verif did not report the exheader check"; fail=1 ;;
esac

# The superblock hashes authenticate the region headers, i.e. the entry table
# .code is read through. Without them "the payload is not code" could always be
# an offset of our own making rather than the container's.
case "$LAST_OUT" in
  *"ExeFS superblock sha256"*"matches"*"RomFS superblock sha256"*"matches"*)
    echo "ok:   verif authenticates both superblocks" ;;
  *) echo "FAIL: verif did not verify the ExeFS/RomFS superblocks"; fail=1 ;;
esac

# The RomFS IVFC hash tree is the container's own integrity chain, so verif must
# report it, not a NOT-verified note.
case "$LAST_OUT" in
  *"RomFS merkle chain"*"all match"*) echo "ok:   verif verifies the RomFS hash tree" ;;
  *) echo "FAIL: verif did not verify the RomFS merkle chain"; fail=1 ;;
esac
expect 1 "verif rejects a broken merkle chain"   "$ROMTOOL" verif "$FIX/bad-merkle.cci"

# Per-file hashes are what make the extracted bytes checkable against the container:
# without them every surprising payload could still be blamed on our extraction.
case "$LAST_OUT" in
  *"ExeFS per-file sha256"*"match"*) echo "ok:   verif checks the per-file hashes" ;;
  *) echo "FAIL: verif did not check the ExeFS per-file hashes"; fail=1 ;;
esac

expect 1 "verif rejects a bad exheader hash"     "$ROMTOOL" verif "$FIX/bad-exheader.cci"
expect 1 "verif rejects an exefs outside range"  "$ROMTOOL" verif "$FIX/bad-exefs.cci"
expect 1 "verif rejects a bad superblock hash"   "$ROMTOOL" verif "$FIX/bad-superblock.cci"
expect 1 "verif rejects a per-file hash mismatch" "$ROMTOOL" verif "$FIX/bad-codehash.cci"

# Unused ExeFS hash slots hold arbitrary bytes in shipped containers: two images of
# the same build can differ only there and both verify. A tool that hashed the whole
# ExeFS region would call that corruption.
expect 0 "verif accepts arbitrary unused hash slots" "$ROMTOOL" verif "$FIX/unused-hash.cci"
n_unused=$("$ROMTOOL" payload "$FIX/unused-hash.cci" 2>/dev/null | sed -n 's/.*sha256 \([0-9a-f]\{64\}\).*/\1/p')
n_good=$("$ROMTOOL" payload "$FIX/good.cci" 2>/dev/null | sed -n 's/.*sha256 \([0-9a-f]\{64\}\).*/\1/p')
if [ -n "$n_unused" ] && [ "$n_unused" = "$n_good" ]; then
  echo "ok:   unused hash slots do not disturb the .code hash"
else
  echo "FAIL: a tampered unused hash slot changed the .code hash"; fail=1
fi
# `romtool raw` is how a decoded image would be found inside a memory dump, so it is
# graded against a blob whose code region we placed ourselves: the offset must come
# back, and a dump with no code must report none rather than the best-looking window.
expect 0 "raw measures a containerless blob"    "$ROMTOOL" raw "$FIX/blob.bin"
expect 0 "raw --scan finds the code region"     "$ROMTOOL" raw "$FIX/blob.bin" --scan
case "$LAST_OUT" in
  *"longest contiguous code-like run: 2 window"*"run starts at  0x00004000"*)
    echo "ok:   raw locates the known code region" ;;
  *) echo "FAIL: raw did not locate the planted code region at 0x4000"; fail=1 ;;
esac
expect 0 "raw states a zero finding"            "$ROMTOOL" raw "$FIX/empty.bin" --scan
case "$LAST_OUT" in
  *"no code found anywhere"*) echo "ok:   raw states the zero instead of omitting it" ;;
  *) echo "FAIL: raw reported zero by silence"; fail=1 ;;
esac
expect 1 "raw refuses a directory"              "$ROMTOOL" raw "$FIX" --scan
expect 0 "raw --scan runs"                      "$ROMTOOL" raw "$FIX/nocode.bin" --scan
case "$LAST_OUT" in
  *"0 window(s) with AL >= 60 %"*) echo "ok:   raw reports no code in a noise-only blob" ;;
  *) echo "FAIL: raw claims code where there is none"; fail=1 ;;
esac
# The payload is not code when the exheader says it is compressed: it is LZrev. The
# decoder and its refusals are gated rather than trusted.
expect 0 "payload decodes a compressed .code"   "$ROMTOOL" payload "$FIX/compressed.cci"
case "$LAST_OUT" in
  *"LZrev decoded"*) echo "ok:   payload names the codec it applied" ;;
  *) echo "FAIL: payload decoded without saying so"; fail=1 ;;
esac
case "$LAST_OUT" in
  *"page-aligned span 8192 B: exact match"*)
    echo "ok:   decoded size matches the exheader" ;;
  *) echo "FAIL: decoded size did not match the exheader span"; fail=1 ;;
esac
expect 0 "decode writes the image"              "$ROMTOOL" decode "$FIX/compressed.cci" --out "$FIX/dec"
if [ "$(wc -c < "$FIX/dec/code.image" 2>/dev/null || echo 0)" = "8192" ]; then
  echo "ok:   decoded image is the declared size on disk"
else
  echo "FAIL: decode wrote the wrong number of bytes"; fail=1
fi
# A flag that lies must be refused: reporting garbage as code is worse than failing.
expect 1 "payload refuses a lying compressed flag" "$ROMTOOL" payload "$FIX/lie.cci"
# Hashing is over the stored bytes, so compression must not disturb verification.
expect 0 "verif accepts a compressed .code"     "$ROMTOOL" verif "$FIX/compressed.cci"
expect 0 "list works"                            "$ROMTOOL" list "$FIX/good.cci"
expect 0 "list --json works"                     "$ROMTOOL" list "$FIX/good.cci" --json

# platform gcc links libstdc++ without the static runtime flag on some hosts
expect 0 "extract writes files"                  "$ROMTOOL" extract "$FIX/good.cci" --out "$FIX/out1"
expect 0 "extract is repeatable"                 "$ROMTOOL" extract "$FIX/good.cci" --out "$FIX/out2"

if diff -q "$FIX/out1/manifest.json" "$FIX/out2/manifest.json" >/dev/null 2>&1; then
  echo "ok:   manifest is deterministic"
else
  echo "FAIL: manifest differs between runs"; fail=1
fi

for f in exefs/code.bin exefs/banner exefs/logo; do
  [ -s "$FIX/out1/$f" ] || { echo "FAIL: missing $f"; fail=1; }
done
grep -q '"code.bin"' "$FIX/out1/manifest.json" || { echo "FAIL: manifest lacks code.bin"; fail=1; }

expect 0 "elf emits an analysable image"          "$ROMTOOL" elf "$FIX/good.cci" --out "$FIX/elf"
python3 - "$FIX/elf/code.elf" <<'PYEOF'
import struct, sys
d = open(sys.argv[1], 'rb').read()
assert d[:4] == b'\x7fELF', "magic"
assert d[4] == 1 and d[5] == 1, "ELFCLASS32 + little endian"
etype, machine = struct.unpack_from('<HH', d, 16)
entry, phoff = struct.unpack_from('<II', d, 24)
phnum = struct.unpack_from('<H', d, 44)[0]
assert (etype, machine) == (2, 40), f"ET_EXEC/EM_ARM, got {etype}/{machine}"
assert entry == 0x100000, "entry/base"
assert phnum >= 1, "at least one PT_LOAD"
PF_X, PF_W, PF_R = 1, 2, 4
execs = 0
stacks = []
for i in range(phnum):
    ptype, off, vaddr, _, filesz, memsz, flags, align = struct.unpack_from(
        '<IIIIIIII', d, phoff + i * 32)
    if ptype == 0x6474e551:   # PT_GNU_STACK: carries the main-thread stack size, maps nothing
        assert (off, vaddr, filesz) == (0, 0, 0), "PT_GNU_STACK maps nothing"
        assert flags == (PF_R | PF_W), "a stack is never executable"
        stacks.append(memsz)
        continue
    assert ptype == 1, "PT_LOAD"
    assert align == 0x1000, "page aligned"
    assert vaddr % 0x1000 == off % 0x1000, f"PT_LOAD {i} congruence"
    assert flags & PF_R, f"PT_LOAD {i} must be readable"
    assert filesz <= memsz, f"PT_LOAD {i} filesz <= memsz"
    assert off + filesz <= len(d), f"PT_LOAD {i} inside the file"
    if flags & PF_X:
        execs += 1
        assert not (flags & PF_W), "no writable+executable segment"
# Exactly one executable segment, and it is the lowest-addressed one: that is the
# property that stops rodata being disassembled as code.
assert execs == 1, f"exactly one executable segment, got {execs}"
# The stack size is the fixture's planted exheader value (make_fixture.py STACK_SIZE): a
# header that is missing, doubled or carries another number is a loader given a wrong stack.
assert stacks == [0x4000], f"exactly one PT_GNU_STACK of 0x4000 bytes, got {stacks}"
first = struct.unpack_from('<I', d, phoff + 8)[0]
for i in range(phnum):
    vaddr, flags = struct.unpack_from('<I', d, phoff + i * 32 + 8)[0], \
                   struct.unpack_from('<I', d, phoff + i * 32 + 24)[0]
    if flags & PF_X:
        assert vaddr == first, "the executable segment is the lowest"
print("ok:   elf header/segment validated, stack size carried")
PYEOF

# Function seeding (the analyser saw one procedure because we handed it no
# symbols). A seed is a decodable prologue word, so the
# fixture plants a known set in .text AND decoys in .rodata: the scan must find the
# first and ignore the second. Empty is checked first - an always-empty table passes
# a loosely written positive case.
planted=$(grep -c '^text ' "$FIX/good.cci.prologues")
case "$LAST_OUT" in  # the elf run above
  *"symtab         $planted STT_FUNC seeds"*)
    echo "ok:   the printed seed count is the fixture's planted $planted" ;;
  *) echo "FAIL: the seed count is not the planted $planted"; fail=1 ;;
esac
genfix "$FIX/noprologues.cci" python3 "$MKFIX" "$FIX/noprologues.cci" --code-noprologues >/dev/null
expect 0 "elf seeds nothing from a .text with no prologue" \
  "$ROMTOOL" elf "$FIX/noprologues.cci" --out "$FIX/elf0"
case "$LAST_OUT" in
  *"symtab         0 STT_FUNC seeds"*"nothing to seed"*)
    echo "ok:   an empty seed set is stated, not left silent" ;;
  *) echo "FAIL: elf did not report zero seeds"; fail=1 ;;
esac
if python3 tests/romtool/elf-symtab.py "$FIX/elf0/code.elf" "$FIX/noprologues.cci.prologues" \
     --expect-empty &&
   python3 tests/romtool/elf-symtab.py "$FIX/elf/code.elf" "$FIX/good.cci.prologues"; then
  echo "ok:   the symtab is exactly the planted prologues, decoys excluded"
else
  echo "FAIL: the symtab does not match the planted prologues"; fail=1
fi

# The flat fallback: when the exheader's split cannot be applied
# there is no byte range known to be code, so seeding is refused instead of run over
# the whole image - which is how a "seed from prologues" pass turns .rodata constants
# into functions. The fixture plants prologues in .text AND decoys in .rodata, so
# "0 symbols" cannot come from an image that merely has no prologues; the sidecar
# proves the words are there. The three-segment run above is the other direction.
expect 0 "elf refuses to seed a flat image" \
  "$ROMTOOL" elf "$FIX/bad-exheader.cci" --out "$FIX/elfflat"
case "$LAST_OUT" in
  *"one flat RX segment"*"0 seeds: exheader split not applied, so no byte range is known to be code"*)
    echo "ok:   the flat image prints why it seeded nothing" ;;
  *) echo "FAIL: the flat elf did not state that no code range is known"; fail=1 ;;
esac
if python3 tests/romtool/elf-symtab.py "$FIX/elfflat/code.elf" "$FIX/bad-exheader.cci.prologues" \
     --expect-refused; then
  echo "ok:   the flat symtab is empty although the image holds prologues"
else
  echo "FAIL: the flat symtab is not the refused empty table"; fail=1
fi


# The payload gate: if .code is not ARM code the recompiler has nothing to
# recompile, and prose alone does not notice when that changes. Both directions
# are checked - a gate that can only fail proves nothing about a real image, and
# one that can only pass is decoration.
expect 0 "payload accepts an ARM-like .code"      "$ROMTOOL" payload "$FIX/good.cci"
case "$LAST_OUT" in
  *"VERDICT"*"looks like an ARM program image"*) echo "ok:   payload states a usable verdict" ;;
  *) echo "FAIL: payload printed no usable verdict"; fail=1 ;;
esac
expect 1 "payload rejects a non-code .code"       "$ROMTOOL" payload "$FIX/bad-payload.cci"
expect 0 "payload --scan runs"                    "$ROMTOOL" payload "$FIX/good.cci" --scan
case "$LAST_OUT" in
  *"code-like layout present"*) echo "ok:   sweep locates ARM-like code" ;;
  *) echo "FAIL: sweep found no code in a fixture that is code"; fail=1 ;;
esac

# RomFS FST: the walk is the product here, so it is checked against its
# acceptance tests, plus both failure modes - a dangling data extent and a
# sibling cycle - which a heuristic scan cannot see.
expect 0 "tree walks the FST"                    "$ROMTOOL" tree "$FIX/good.cci"
case "$LAST_OUT" in
  *"all reachable"*"no cycles"*"all inside"*)
    echo "ok:   tree satisfies the FST acceptance tests" ;;
  *) echo "FAIL: tree did not report the FST acceptance tests"; fail=1 ;;
esac
case "$LAST_OUT" in
  *"/dir2/sound.bin"*"/dir2/stream.bin"*) echo "ok:   tree recovers real paths" ;;
  *) echo "FAIL: tree did not recover the fixture's paths"; fail=1 ;;
esac
expect 1 "tree rejects a file outside the data region" "$ROMTOOL" tree "$FIX/bad-romfs-extent.cci"
expect 1 "tree rejects a sibling cycle"          "$ROMTOOL" tree "$FIX/bad-romfs-cycle.cci"
expect 0 "get extracts one RomFS file"           "$ROMTOOL" get "$FIX/good.cci" "dir2/sound.bin" --out "$FIX/sound.bin"
if python3 - "$FIX/sound.bin" <<'PYEOF'
import sys
d = open(sys.argv[1], 'rb').read()
assert d[:4] == b'BLOB', d[:8]
assert d[4:7] == b'\xcc' * 3, "expected the fixture's filler after the magic"
PYEOF
then echo "ok:   get returns the right bytes"; else echo "FAIL: get returned the wrong bytes"; fail=1; fi
# romfs-range: the guest's --romfs argument. Graded against what make_fixture.py wrote, not a
# second parse: the range must begin with the level-3 header length 0x28 and end with the last
# bytes of the last file (stream.bin's filler), and be the only line printed.
expect 0 "romfs-range names the level-3 image"   "$ROMTOOL" romfs-range "$FIX/good.cci"
if python3 - "$LAST_OUT" "$FIX/good.cci" <<'PYEOF'
import sys
line, cci = sys.argv[1], sys.argv[2]
path, off, size = line.rsplit(':', 2)
assert path == cci and off.startswith('0x') and size.startswith('0x'), line
off, size = int(off, 16), int(size, 16)
d = open(cci, 'rb').read()
assert d[off:off + 4] == b'\x28\0\0\0', d[off:off + 4]
assert d[off + size - 27:off + size] == b'\xdd' * 27, "range does not end at the last file"
PYEOF
then echo "ok:   romfs-range starts at the level-3 header and ends at the last file"
else echo "FAIL: romfs-range printed a wrong range: $LAST_OUT"; fail=1; fi
expect 1 "romfs-range refuses a broken hash chain" "$ROMTOOL" romfs-range "$FIX/bad-merkle.cci"

if [ -s "$FIX/out1/romfs-names.txt" ] && grep -qx "dir1/item.bin" "$FIX/out1/romfs-names.txt"; then
  echo "ok:   extract writes the RomFS path inventory"
else
  echo "FAIL: romfs path inventory missing a known nested file"; fail=1
fi

# The app's import check (romtool check, romtool/src/romcore.h): the container's
# header checks, then verif's hashes. Fixtures from good.cci: the product code and
# title version patched (no container hash covers them).
python3 - "$FIX/good.cci" "$FIX/rc" <<'PYEOF'
import hashlib, os, struct, sys
src, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
base = open(src, 'rb').read()
ncch = struct.unpack_from('<I', base, 0x120)[0] * 0x200
def patch(product, version, d=None):
    d = bytearray(base if d is None else d)
    d[ncch + 0x150:ncch + 0x160] = product.ljust(0x10, b'\0')
    struct.pack_into('<H', d, 0x310, version)
    return d
card = patch(b'SYNTHETIC1', 16)
open(f'{out}/card.cci', 'wb').write(card)
open(f'{out}/other.cci', 'wb').write(patch(b'OTHERCODE1', 16))
# The ExeFS header's .code hash changed: differs from the container's own hash.
def bad_code_hash(d):
    d = bytearray(d)
    exefs = ncch + struct.unpack_from('<I', d, ncch + 0x1A0)[0] * 0x200
    d[exefs + 0x1E0] ^= 0xFF  # entry 0 (.code): its hash is the last 32 bytes of the header
    return d
# Title version 0 and card info 0xFFFFFFFF: the header checks read the container's hashes.
def zeroed(d):
    struct.pack_into('<I', d, 0x200, 0xFFFFFFFF)
    return d
open(f'{out}/badcode.cci', 'wb').write(bad_code_hash(card))
open(f'{out}/tv0.cci', 'wb').write(zeroed(patch(b'SYNTHETIC1', 0)))
enc = bytearray(card)
for i in range(0x400):
    enc[ncch + 0x200 + i] ^= hashlib.sha256(b'ctr%d' % (i // 32)).digest()[i % 32]
open(f'{out}/encrypted.cci', 'wb').write(enc)
nogame = bytearray(card)
struct.pack_into('<I', nogame, 0x124, 0)
open(f'{out}/nogame.cci', 'wb').write(nogame)
nomagic = bytearray(card)
nomagic[ncch + 0x100:ncch + 0x104] = b'XXXX'
open(f'{out}/nomagic.cci', 'wb').write(nomagic)
open(f'{out}/short.cci', 'wb').write(card[:ncch + 0x180])
open(f'{out}/notcard.bin', 'wb').write(b'\0' * 0x400)
PYEOF
cp "$FIX/bad-merkle.cci" "$FIX/rc/badmerkle.cci"

expect 0 "check accepts a decrypted synthetic card image" "$ROMTOOL" check "$FIX/rc/card.cci"
range=$("$ROMTOOL" romfs-range "$FIX/rc/card.cci")
if [ "$LAST_OUT" = "CHECK: ok $range" ]; then
  echo "ok:   check prints the range romfs-range prints"
else
  echo "FAIL: check printed \"$LAST_OUT\", romfs-range \"$range\""; fail=1
fi
# check_kind <kind> <file> <label>: exit 1 and "CHECK: <kind> ...".
check_kind() {
  expect 1 "$3" "$ROMTOOL" check "$2"
  case "$LAST_OUT" in
    "CHECK: $1 "*) echo "ok:   check names it $1" ;;
    *) echo "FAIL: check printed \"$LAST_OUT\", not kind $1"; fail=1 ;;
  esac
}
# The container's product code and title version are read and reported, not policed.
expect 0 "check accepts another product code's image" "$ROMTOOL" check "$FIX/rc/other.cci"
expect 0 "check accepts title version 0 and card info 0xFFFFFFFF" "$ROMTOOL" check "$FIX/rc/tv0.cci"
check_kind verif "$FIX/rc/badcode.cci" "check refuses a .code hash that differs from the container's"
check_kind encrypted "$FIX/rc/encrypted.cci" "check refuses a scrambled extended header"
check_kind no_game "$FIX/rc/nogame.cci" "check refuses an empty game partition"
check_kind no_game "$FIX/rc/nomagic.cci" "check refuses a partition without NCCH"
check_kind cut_short "$FIX/rc/short.cci" "check refuses a file cut inside the header"
check_kind not_card "$FIX/rc/notcard.bin" "check refuses a file without NCSD"
check_kind unreadable "$FIX/rc/no-such.cci" "check refuses a missing file"
check_kind verif "$FIX/rc/badmerkle.cci" "check refuses a changed RomFS block"
python3 - "$FIX/rc/encrypted.cci" "$FIX/rc/enc-other.cci" <<'PYEOF'
import struct, sys
d = bytearray(open(sys.argv[1], 'rb').read())
ncch = struct.unpack_from('<I', d, 0x120)[0] * 0x200
d[ncch + 0x150:ncch + 0x160] = b'OTHERCODE1'.ljust(0x10, b'\0')
open(sys.argv[2], 'wb').write(d)
PYEOF
check_kind encrypted "$FIX/rc/enc-other.cci" "check names encryption regardless of product code"

# Header fields no hash covers that size buffers: a huge value is
# refused as verif, never allocated. Under a 2 GB address-space limit, so an allocation of the
# field's size fails loudly here instead of succeeding on a host with the memory.
python3 - "$FIX/rc/card.cci" "$FIX/rc" <<'PYEOF'
import struct, sys
src, out = sys.argv[1], sys.argv[2]
base = open(src, 'rb').read()
ncch = struct.unpack_from('<I', base, 0x120)[0] * 0x200
exefs = ncch + struct.unpack_from('<I', base, ncch + 0x1A0)[0] * 0x200
romfs = ncch + struct.unpack_from('<I', base, ncch + 0x1B0)[0] * 0x200
def write(name, off, fmt, value):
    d = bytearray(base)
    struct.pack_into(fmt, d, off, value)
    open(f'{out}/{name}.cci', 'wb').write(d)
write('huge-exefs-entry', exefs + 0xC, '<I', 0xFFFFFFF0)
write('huge-romfs-region', ncch + 0x1B4, '<I', 0xFFFFFFFF)
write('huge-exheader', ncch + 0x180, '<I', 0xFFFFFFF0)
write('huge-ivfc-l1', romfs + 0x14, '<Q', 0x7FFFFFFFF0)
write('huge-ivfc-master', romfs + 0x08, '<I', 0xFFFFFFE0)
PYEOF
for n in huge-exefs-entry huge-romfs-region huge-exheader huge-ivfc-l1 huge-ivfc-master; do
  expect 1 "check refuses $n without allocating it" \
    sh -c 'ulimit -v 2000000; exec "$1" check "$2"' sh "$ROMTOOL" "$FIX/rc/$n.cci"
  case "$LAST_OUT" in
    "CHECK: verif "*) echo "ok:   check names $n verif" ;;
    *) echo "FAIL: $n: \"$LAST_OUT\", not kind verif"; fail=1 ;;
  esac
done
expect 1 "elf refuses a .code past the end of the file" \
  sh -c 'ulimit -v 2000000; exec "$1" elf "$2" --out "$3"' sh "$ROMTOOL" \
  "$FIX/rc/huge-exefs-entry.cci" "$FIX/rc/elf-huge"

# The LZrev footer is unhashed beyond the ExeFS header: a delta
# that asks for a 2 GiB image is refused by the exheader's code span, not allocated.
python3 - "$FIX/compressed.cci" "$FIX/rc/huge-lzrev.cci" <<'PYEOF'
import struct, sys
d = bytearray(open(sys.argv[1], 'rb').read())
ncch = struct.unpack_from('<I', d, 0x120)[0] * 0x200
exefs = ncch + struct.unpack_from('<I', d, ncch + 0x1A0)[0] * 0x200
for i in range(10):
    name = bytes(d[exefs + i * 16:exefs + i * 16 + 8]).rstrip(b'\0')
    off, size = struct.unpack_from('<II', d, exefs + i * 16 + 8)
    if name == b'.code':
        struct.pack_into('<I', d, exefs + 0x200 + off + size - 4, 0x7FF00000)
        break
else:
    sys.exit('no .code')
open(sys.argv[2], 'wb').write(d)
PYEOF
expect 1 "elf refuses an LZrev footer past the exheader's code span" \
  sh -c 'ulimit -v 2000000; exec "$1" elf "$2" --out "$3"' sh "$ROMTOOL" \
  "$FIX/rc/huge-lzrev.cci" "$FIX/rc/elf-lzrev"
case "$LAST_OUT" in
  *"more than the exheader's code span"*) echo "ok:   the refusal names the code span" ;;
  *) echo "FAIL: huge-lzrev: \"$LAST_OUT\""; fail=1 ;;
esac

expect 0 "selftest: sha256 against FIPS 180-4's examples" "$ROMTOOL" selftest
case "$LAST_OUT" in
  *"sha256 engine: "*"SELFTEST: PASS"*) echo "ok:   selftest names its engine" ;;
  *) echo "FAIL: selftest printed no engine line"; fail=1 ;;
esac

# The core as the app compiles it: progress, stop, the range, code.elf byte for byte.
rm -rf "$FIX/rc/elf-cli" "$FIX/rc/elf-core"
"$ROMTOOL" elf "$FIX/rc/card.cci" --out "$FIX/rc/elf-cli" >/dev/null
mkdir -p "$FIX/rc/elf-core"
cp "$FIX/bad-codehash.cci" "$FIX/rc/badexefs.cci"
# A changed byte inside level 3 (its last byte): found while level 3 is copied, by level 2.
python3 - "$FIX/rc/card.cci" "$range" "$FIX/rc/badl3.cci" <<'PYEOF'
import sys
d = bytearray(open(sys.argv[1], 'rb').read())
_, off, size = sys.argv[2].rsplit(':', 2)
d[int(off, 16) + int(size, 16) - 1] ^= 0xFF
open(sys.argv[3], 'wb').write(d)
PYEOF
expect 0 "the core's API (t_romcore)" "$BUILD/romcore/t_romcore" "$FIX/rc/card.cci" \
  "$FIX/rc/badmerkle.cci" "$range" "$FIX/rc/elf-core" "$FIX/rc/elf-cli/code.elf" \
  "$FIX/rc/other.cci" "$FIX/rc/badexefs.cci" "$FIX/rc/badl3.cci"
case "$LAST_OUT" in
  *"ROMCORE: PASS"*) echo "ok:   t_romcore passes every check" ;;
  *) echo "FAIL: t_romcore: $LAST_OUT"; fail=1 ;;
esac

# romtool import: the same import from the command line; a refusal leaves no file.
rm -rf "$FIX/rc/imp-cli"
expect 0 "import writes romfs.bin and code.elf" "$ROMTOOL" import "$FIX/rc/card.cci" --out "$FIX/rc/imp-cli"
if [ "$LAST_OUT" = "IMPORT: ok $(( ${range##*:} )) SYNTHETIC1" ] && cmp -s "$FIX/rc/imp-cli/code.elf" "$FIX/rc/elf-cli/code.elf"; then
  echo "ok:   import prints the level-3 size and writes romtool elf's code.elf"
else
  echo "FAIL: import printed \"$LAST_OUT\""; fail=1
fi
expect 0 "import prints the container's product code" "$ROMTOOL" import "$FIX/rc/other.cci" --out "$FIX/rc/imp-other"
[ "$LAST_OUT" = "IMPORT: ok $(( ${range##*:} )) OTHERCODE1" ] && echo "ok:   import prints OTHERCODE1 for the other container" || { echo "FAIL: import printed \"$LAST_OUT\""; fail=1; }
expect 1 "import refuses a changed RomFS block" "$ROMTOOL" import "$FIX/rc/badmerkle.cci" --out "$FIX/rc/imp-cli"
if [ -z "$(ls -A "$FIX/rc/imp-cli")" ]; then echo "ok:   the refused import left the directory empty"
else echo "FAIL: a refused import left $(ls "$FIX/rc/imp-cli")"; fail=1; fi

area_done romtool
