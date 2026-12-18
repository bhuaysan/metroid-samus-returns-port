#!/bin/sh
# Savestates without RENAME_EXCHANGE: Android's shared storage (FUSE) answers renameat2's
# exchange with EINVAL, and the app's states live there. MSR_STATE_NO_EXCHANGE=1 takes the
# guest's other way on the host (runtime/hle/state.cpp, no_exchange):
#   replace   a second save into the same <dir> replaces the first (its frame in meta.txt), with
#             neither <dir>.old nor <dir>.tmp left, and the new state loads
#   killed    a save killed between its two renames (<dir>.old, no <dir>): the next load puts the
#             old state back and loads it; the same before a save, which then replaces it
#   foreign   a <dir>.old that is not a state (no marker) is never removed: the save is refused by
#             name and the old state stays at <dir>
# Usage: sh tests/guest/state_fuse.sh [guest-binary] [fixture-dir]
# Prints "STATE-FUSE: PASS <n> checks" or what failed and "STATE-FUSE: FAIL".
set -u
cd "$(dirname "$0")/../.."
G=${1:-build/guest/guest}
FX=${2:-build/fixtures/guest}
T=${STATE_DIR:-build/state-fuse}
rm -rf "$T"
mkdir -p "$T"
IMG=$FX/t_state_kinds.elf
fail=0
checks=0
ok() { checks=$((checks + 1)); }
bad() { echo "FAIL: $*"; fail=1; }
guest() { MSR_STATE_NO_EXCHANGE=1 sh tools/run-guest.sh "$IMG" 30 "$G" --gx-hash 1 "$@"; }
frame_of() { sed -n 's/^frame \([0-9]*\).*/\1/p' "$1/meta.txt" 2>/dev/null | head -n 1; }
saved() { grep -aq "^guest: STATE saved at frame $2 " "$1"; }
loaded() { grep -aq '^guest: STATE loaded from ' "$1"; }

# --- replace -------------------------------------------------------------------------------------
guest --save-dir "$T/sd1" --state-save-at 1 "$T/s" >"$T/a.log" 2>&1
saved "$T/a.log" 1 && ok || { bad "no first save: $(grep -a 'STATE\|STOP' "$T/a.log" | head -n 2)"; echo "STATE-FUSE: FAIL"; exit 1; }
[ -n "$(frame_of "$T/s")" ] && ok || bad "meta.txt names no frame: $(head -n 3 "$T/s/meta.txt" 2>/dev/null)"
first=$(frame_of "$T/s")
guest --save-dir "$T/sd2" --state-save-at 2 "$T/s" >"$T/b.log" 2>&1
saved "$T/b.log" 2 && ok || bad "the second save into the same dir was refused: $(grep -a 'STATE' "$T/b.log" | head -n 2)"
[ "$(frame_of "$T/s")" != "$first" ] && ok || bad "the second save did not replace the first (frame $(frame_of "$T/s"))"
[ ! -e "$T/s.old" ] && [ ! -e "$T/s.tmp" ] && ok || bad "s.old or s.tmp left: $(ls -d "$T"/s.* 2>/dev/null)"
guest --save-dir "$T/sd3" --state-load "$T/s" >"$T/c.log" 2>&1
loaded "$T/c.log" && ok || bad "the replaced state does not load: $(grep -a 'STATE\|FAIL' "$T/c.log" | head -n 2)"

# --- killed: <dir>.old and no <dir> --------------------------------------------------------------
before=$(frame_of "$T/s")
mv "$T/s" "$T/s.old"
guest --save-dir "$T/sd4" --state-load "$T/s" >"$T/d.log" 2>&1
grep -aq '^guest: STATE .* put back from ' "$T/d.log" && ok || bad "the load did not put s.old back: $(grep -a 'STATE' "$T/d.log" | head -n 2)"
loaded "$T/d.log" && [ "$(frame_of "$T/s")" = "$before" ] && [ ! -e "$T/s.old" ] && ok ||
  bad "after the put-back the old state is not loaded at s (s.old left: $([ -e "$T/s.old" ] && echo yes || echo no))"
mv "$T/s" "$T/s.old"
guest --save-dir "$T/sd5" --state-save-at 1 "$T/s" >"$T/e.log" 2>&1
grep -aq '^guest: STATE .* put back from ' "$T/e.log" && saved "$T/e.log" 1 && [ "$(frame_of "$T/s")" = "$first" ] &&
  [ ! -e "$T/s.old" ] && ok || bad "a save after a killed one: $(grep -a 'STATE' "$T/e.log" | head -n 3)"

# --- foreign: a <dir>.old that is not a state ----------------------------------------------------
mkdir "$T/s.old"
echo mine >"$T/s.old/keep.txt"
before=$(frame_of "$T/s")
guest --save-dir "$T/sd6" --state-save-at 2 "$T/s" >"$T/f.log" 2>&1
grep -aq "^guest: STATE refused at frame 2: .*s.old exists and is not a state" "$T/f.log" && ok ||
  bad "a foreign s.old was not refused by name: $(grep -a 'STATE' "$T/f.log" | head -n 2)"
[ "$(cat "$T/s.old/keep.txt" 2>/dev/null)" = mine ] && [ "$(frame_of "$T/s")" = "$before" ] && [ ! -e "$T/s.tmp" ] && ok ||
  bad "the foreign s.old or the old state was changed, or s.tmp left"

if [ "$fail" -eq 0 ]; then echo "STATE-FUSE: PASS $checks checks"; else echo "STATE-FUSE: FAIL"; fi
[ "$fail" -eq 0 ]
