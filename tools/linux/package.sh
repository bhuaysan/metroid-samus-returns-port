#!/bin/sh
# The BananaOS release: build/linux-release/MSR.sh - one file the player copies into
# /data/roms/3ds - and README.txt beside it (the release text; the same file is inside). MSR.sh is tools/linux/banana/MSR.sh with VERSION, SUM and SKIP filled in and a
# gzip'd tar appended holding exactly msr-linux, msr-import, libguest.so (the NDK guest,
# build/guest/guest), run.sh, pick.sh, install.sh, README.txt and VERSION. No game data: the
# player's dump stays theirs, the import makes the rest on the card. Each file is checked for its
# kind (the two programs AArch64 ELF, the guest 32-bit ARM ELF, the rest text), nothing else is
# packed. The tar is made the same way each time (names in order, owner 0, mtime 0, gzip -n), so
# the same files give the same MSR.sh.
#   VERSION  "<git describe --always --dirty> <12 hex digits of the files' SHA-256s>": a start of
#            MSR.sh unpacks only when /data/msr/VERSION differs (MSR.sh's head).
#   SUM      the SHA-256 of the appended tar (checked on the device before anything is unpacked)
#   SKIP     the head's length in bytes (the tar starts after it)
#   sh tools/linux/package.sh [--bin DIR] [--guest FILE] [OUT]
#     --bin DIR     msr-linux and msr-import already built (default: build/linux-arm64,
#                   where the arm64 programs are built for the device)
#     --guest FILE  the guest (default build/guest/guest)
#     OUT           the folder to make (default build/linux-release; made anew)
set -eu
here=$(cd "$(dirname "$0")/../.." && pwd)
bin="" guest="$here/build/guest/guest" out="$here/build/linux-release"
while [ $# -gt 0 ]; do
  case "$1" in
    --bin) bin=$2; shift 2 ;;
    --guest) guest=$2; shift 2 ;;
    -*) echo "package: unknown option $1" >&2; exit 2 ;;
    *) out=$1; shift ;;
  esac
done
if [ -z "$bin" ]; then
  bin="$here/build/linux-arm64"
  [ -d "$bin" ] || { echo "package: --bin DIR not given and $bin does not exist (build the arm64 programs first)" >&2; exit 1; }
fi
# kind FILE: aarch64, arm32 (an NDK build), arm32-not-ndk, text (no NUL byte) or other.
kind() {
  python3 -I -c '
import sys
d = open(sys.argv[1], "rb").read()
if d[:4] == b"\x7fELF":
    m = int.from_bytes(d[18:20], "little")
    k = {(2, 183): "aarch64", (1, 40): "arm32"}.get((d[4], m), "other")
    # The guest is the NDK build: its ELF note names Android (code.elf, also 32-bit ARM, has none).
    print(k if k != "arm32" or b"Android" in d else "arm32-not-ndk")
else:
    print("text" if b"\0" not in d else "other")' "$1"
}
need() {  # need FILE KIND
  [ -f "$1" ] || { echo "package: missing $1" >&2; exit 1; }
  k=$(kind "$1")
  [ "$k" = "$2" ] || { echo "package: $1 is $k, not $2" >&2; exit 1; }
}
scripts="run.sh pick.sh install.sh README.txt"
need "$bin/msr-linux" aarch64
need "$bin/msr-import" aarch64
need "$guest" arm32
for f in $scripts MSR.sh; do
  need "$here/tools/linux/banana/$f" text
done
rm -rf "$out"
mkdir -p "$out/.stage"
st="$out/.stage"
cp "$bin/msr-linux" "$bin/msr-import" "$st/"
cp "$guest" "$st/libguest.so"
for f in $scripts; do cp "$here/tools/linux/banana/$f" "$st/"; done
files="msr-linux msr-import libguest.so run.sh pick.sh install.sh README.txt"
chmod 755 "$st/msr-linux" "$st/msr-import" "$st/libguest.so" "$st/run.sh" "$st/pick.sh" "$st/install.sh"
chmod 644 "$st/README.txt"
name=$(git -C "$here" describe --always --dirty 2>/dev/null || echo unknown)
hash=$(cd "$st" && sha256sum $files | sha256sum | cut -c 1-12)
version="$name $hash"
printf '%s\n' "$version" >"$st/VERSION"
chmod 644 "$st/VERSION"
tar -C "$st" --format=ustar --owner=0 --group=0 --numeric-owner --mtime=@0 -cf - $files VERSION |
  gzip -n -9 >"$out/payload.tgz"
python3 -I - "$here/tools/linux/banana/MSR.sh" "$out/payload.tgz" "$out/MSR.sh" "$version" <<'PYEOF'
import hashlib, sys
head, payload, dest, version = sys.argv[1:]
h = open(head, encoding="utf-8").read()
p = open(payload, "rb").read()
for k in ("@VERSION@", "@SUM@", "@SKIP@"):
    assert h.count(k) == 1, k
h = h.replace("@VERSION@", version).replace("@SUM@", hashlib.sha256(p).hexdigest())
width = 12
n = len(h.replace("@SKIP@", " " * width).encode())
h = h.replace("@SKIP@", str(n).ljust(width))
b = h.encode()
assert len(b) == n
open(dest, "wb").write(b + p)
PYEOF
rm -rf "$st" "$out/payload.tgz"
cp "$here/tools/linux/banana/README.txt" "$out/README.txt"
chmod 755 "$out/MSR.sh"
echo "package: $out/MSR.sh ($(wc -c <"$out/MSR.sh") bytes, version $version), $out/README.txt"
