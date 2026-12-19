#!/bin/sh
# Host test of app/screen-check.py's scaled compare: the device run compares a screencap of a
# screen the app drew at its ship size with the host PNG of the same frame. Here the "screencap"
# is the 640x480 buffer the app's own blit drew on the host's GLES (tests/app/g_blit writes it and
# the image it drew), so the script's scaling must agree with the real blit (sharp, nearest)
# exactly, tolerance 0, at 1.6x (top, at y=48) and 2.0x (bottom). And it must refuse what is
# wrong: the 1.6x picture compared 1:1 or one row off, a size the picture was not drawn at, a
# size that is not <w>x<h>.
# Usage: sh tests/app/check-screen.sh <g_blit> <scratch dir>    Prints "SCREEN-CHECK CHECK: PASS".
set -eu
cd "$(dirname "$0")/../.."
G=${1:?usage: check-screen.sh <g_blit> <scratch dir>}
OUT=${2:?usage: check-screen.sh <g_blit> <scratch dir>}
mkdir -p "$OUT"
rm -f "$OUT"/sharp-*.png "$OUT"/host-*.png
"$G" "$OUT" >"$OUT/g_blit.txt" 2>&1 || { echo "SCREEN-CHECK CHECK: FAIL g_blit:"; cat "$OUT/g_blit.txt"; exit 1; }
bad=0
want() {  # want PASS|FAIL <screen-check arguments...>
  w=$1; shift
  got=$(python3 "$SC" "$@" 2>&1 || true)
  case "$got" in
    "SCREEN CHECK: $w "*) ;;
    *) echo "want $w: screen-check.py $*"; echo "  got: $got"; bad=1 ;;
  esac
}
S=$OUT
SC=${SCREEN_CHECK:-app/screen-check.py}  # a scratch copy for revert experiments
want PASS "$S/sharp-400.png" "$S/host-400.png" 0 48 0 --size 640x384
want PASS "$S/sharp-320.png" "$S/host-320.png" 0 0 0 --size 640x480
want FAIL "$S/sharp-400.png" "$S/host-400.png" 0 48 1
want FAIL "$S/sharp-400.png" "$S/host-400.png" 0 47 1 --size 640x384
want FAIL "$S/sharp-400.png" "$S/host-400.png" 0 0 1 --size 640x480
want FAIL "$S/sharp-320.png" "$S/host-320.png" 0 0 1 --size 641x480
want FAIL "$S/sharp-400.png" "$S/host-400.png" 0 48 1 --size 640x
[ "$bad" -eq 0 ] || { echo "SCREEN-CHECK CHECK: FAIL"; exit 1; }
echo "SCREEN-CHECK CHECK: PASS"
