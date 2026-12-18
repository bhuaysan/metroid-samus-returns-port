#!/bin/sh
# Savestates and the player's own saves (--state-saves): a load on the device (live, the app's)
# leaves --save-dir's save files as they are; a load on the host (copy, the default) refuses a
# --save-dir that holds any.
# t_state_services keeps /st.bin open for writing across its frames and writes 4 bytes at 4 * f in
# frame f; it is saved at frame 3. The live save directory holds /keep.bin (4096 bytes the game
# never opens) and its own /st.bin (0x40 bytes of 0xEE).
#   live      the load runs; keep.bin is byte-identical; st.bin's slot of frame 1 (written before
#             the save, so in the state's copy) is still 0xEE: nothing of the state's copy came
#             in; its slot of frame 8 is the game's write after the load (the file was reopened)
#   copy      the same live directory is refused by name ("holds files"), keep.bin untouched
#   default   no --state-saves: the same refusal (copy is the default)
#   no-file   live, without st.bin in --save-dir: the write-opened file is reopened (made, as
#             Write|Create makes it) and keep.bin is byte-identical
#   not-file  live, st.bin a directory: refused by name before the guest runs
#   usage     --state-saves without --state-load, and a mode that is not live or copy: exit 2
# Usage: sh tests/guest/state_live.sh [guest-binary] [fixture-dir]
# Prints "STATE-LIVE: PASS <n> checks" or what failed and "STATE-LIVE: FAIL".
set -u
cd "$(dirname "$0")/../.."
G=${1:-build/guest/guest}
FX=${2:-build/fixtures/guest}
T=${STATE_DIR:-build/state-live}
rm -rf "$T"
mkdir -p "$T"
IMG=$FX/t_state_services.elf
ROMFS=$FX/romfs.bin:0x1000:0x1800
fail=0
checks=0
ok() { checks=$((checks + 1)); }
bad() { echo "FAIL: $*"; fail=1; }
guest() { sh tools/run-guest.sh "$IMG" 30 "$G" --romfs "$ROMFS" "$@"; }
live_dir() {  # live_dir <name> [no-st | st-dir]: a save directory as a player's
  mkdir -p "$T/$1/savedata"
  python3 -c "
import sys, random
r = random.Random(186)
open(sys.argv[1], 'wb').write(bytes(r.randrange(256) for _ in range(4096)))" "$T/$1/savedata/keep.bin"
  case ${2:-} in
    no-st) ;;
    st-dir) mkdir "$T/$1/savedata/st.bin" ;;
    *) python3 -c "import sys; open(sys.argv[1], 'wb').write(b'\xee' * 0x40)" "$T/$1/savedata/st.bin" ;;
  esac
  cp "$T/$1/savedata/keep.bin" "$T/$1.keep"
}
word() {  # word <file> <offset>: the 4 bytes there as 8 hex digits
  python3 -c "import sys; print(open(sys.argv[1], 'rb').read()[int(sys.argv[2]):][:4].hex())" "$1" "$2"
}

mkdir -p "$T/a.sd"
guest --save-dir "$T/a.sd" --state-save-at 3 "$T/s3" >"$T/a.log" 2>&1
grep -aq '^guest: STATE saved at frame 3 ' "$T/a.log" && [ -f "$T/s3/savedata/st.bin" ] && ok ||
  { bad "no state at frame 3: $(grep -a '^guest: STATE\|^guest: STOP' "$T/a.log")"; echo "STATE-LIVE: FAIL"; exit 1; }
[ "$(word "$T/s3/savedata/st.bin" 4)" = 01010101 ] && ok || bad "the state's st.bin lacks frame 1's write: the check below would prove nothing"

# --- live --------------------------------------------------------------------------------------
live_dir live
guest --save-dir "$T/live" --state-load "$T/s3" --state-saves live >"$T/live.log" 2>&1
rc=$?
grep -aq '^guest: STATE loaded from ' "$T/live.log" && ok || bad "live: not loaded (exit $rc): $(grep -a 'FAIL\|STOP' "$T/live.log" | head -n 2)"
cmp -s "$T/live.keep" "$T/live/savedata/keep.bin" && ok || bad "live: keep.bin changed"
[ "$(word "$T/live/savedata/st.bin" 4)" = eeeeeeee ] && ok ||
  bad "live: st.bin's frame-1 slot is $(word "$T/live/savedata/st.bin" 4), not the live file's eeeeeeee: the state's copy came in"
[ "$(word "$T/live/savedata/st.bin" 32)" = 08080808 ] && ok ||
  bad "live: st.bin's frame-8 slot is $(word "$T/live/savedata/st.bin" 32): the reopened file was not written by the game"
[ "$(ls "$T/live/savedata" | tr '\n' ' ')" = "keep.bin st.bin " ] && ok || bad "live: savedata/ holds $(ls "$T/live/savedata" | tr '\n' ' ')"

# --- copy and the default -------------------------------------------------------------------------
for mode in copy default; do
  live_dir "$mode"
  if [ "$mode" = copy ]; then set -- --state-saves copy; else set --; fi
  guest --save-dir "$T/$mode" --state-load "$T/s3" "$@" >"$T/$mode.log" 2>&1
  rc=$?
  [ "$rc" -eq 2 ] && grep -aq "^guest: FAIL state-load: --save-dir's savedata/ holds files" "$T/$mode.log" && ok ||
    bad "$mode: a non-empty --save-dir was not refused (exit $rc): $(grep -a '^guest: STATE\|FAIL' "$T/$mode.log" | head -n 1)"
  cmp -s "$T/$mode.keep" "$T/$mode/savedata/keep.bin" && ok || bad "$mode: keep.bin changed"
done

# --- no-file, not-file ------------------------------------------------------------------------------
live_dir nofile no-st
guest --save-dir "$T/nofile" --state-load "$T/s3" --state-saves live >"$T/nofile.log" 2>&1
rc=$?
grep -aq '^guest: STATE loaded from ' "$T/nofile.log" && [ -f "$T/nofile/savedata/st.bin" ] &&
  cmp -s "$T/nofile.keep" "$T/nofile/savedata/keep.bin" && ok ||
  bad "no-file: (exit $rc) $(grep -a 'FAIL\|STOP' "$T/nofile.log" | head -n 1)"
live_dir notfile st-dir
guest --save-dir "$T/notfile" --state-load "$T/s3" --state-saves live >"$T/notfile.log" 2>&1
rc=$?
[ "$rc" -eq 2 ] && grep -aq "^guest: FAIL state-load: --state-saves live: an open save file's name in --save-dir's savedata/ is not a regular file" "$T/notfile.log" &&
  cmp -s "$T/notfile.keep" "$T/notfile/savedata/keep.bin" && ok ||
  bad "not-file: not refused (exit $rc): $(grep -a 'FAIL\|STATE' "$T/notfile.log" | head -n 1)"

# --- usage ------------------------------------------------------------------------------------------
guest --save-dir "$T/a.sd" --state-saves live >"$T/u1.log" 2>&1
rc=$?
[ "$rc" -eq 2 ] && grep -aqx 'guest: FAIL state-saves: only with --state-load' "$T/u1.log" && ok || bad "usage: --state-saves alone (exit $rc)"
guest --save-dir "$T/a.sd" --state-load "$T/s3" --state-saves keep >"$T/u2.log" 2>&1
rc=$?
[ "$rc" -eq 2 ] && grep -aq '^guest: FAIL state-saves: the mode is not "live" or "copy"' "$T/u2.log" && ok || bad "usage: a bad mode (exit $rc)"

if [ "$fail" -eq 0 ]; then echo "STATE-LIVE: PASS $checks checks"; else echo "STATE-LIVE: FAIL"; exit 1; fi
