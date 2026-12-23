#!/bin/sh
# Savestates with frame records (runtime/hle/capture.cpp, runtime/shared/boundary.h):
# f_boundary_draw, which draws on both screens in every frame, saved at frame k and loaded in a
# new process must give the pictures of the run that was never stopped.
#   capture   for k = 1..5: the loaded run's recording (--capture) starts at frame k and holds
#             the uninterrupted recording's frame records k..6 byte for byte; replayed from the
#             renderer's part that pica-replay digest --save wrote from the saving run's
#             recording, its pictures (one digest of both screens per frame) are the
#             uninterrupted replay's from frame k on.
#   boundary  for k = 1..5: under pica-live (the app's stand-in) the save asks for the
#             renderer's part and pica-live writes it; pica-live --state starts from it, and its
#             pictures are the uninterrupted run's from frame k on.
#   request   the app's save request (pica-live --request), then in a second run the app's load
#             request: the guest answers, ends (exit 7), pica-live starts it again from the state,
#             and the pictures from the state's frame are those of the run that saved it.
#   record    a save while --record-input records (the owner's play) is made and the recording
#             goes on to the run's end; a load with --record-input is refused
#   renderer  a damaged renderer.bin is refused by name (pica-replay digest --load): no session
#             starts from it.
# Usage: sh tests/guest/state_frames.sh [guest-binary] [fixture-dir] [build-dir]
#        defaults: build/guest/guest, build/fixtures/guest, build (pica-live, pica-replay)
# Prints "STATE-FRAMES: PASS <n> checks" or what failed and "STATE-FRAMES: FAIL".
set -u
cd "$(dirname "$0")/../.."
G=${1:-build/guest/guest}
FX=${2:-build/fixtures/guest}
B=${3:-build}
T=${STATE_DIR:-build/state-frames}
rm -rf "$T"
mkdir -p "$T"
IMG=$FX/f_boundary_draw.elf
ROMFS=$FX/romfs.bin:0x1000:0x1800
fail=0
checks=0
ok() { checks=$((checks + 1)); }
bad() { echo "FAIL: $*"; fail=1; }
guest() {  # guest <tag> <frames> [options]: the guest's run, its save dir its own
  tag=$1 frames=$2
  shift 2
  mkdir -p "$T/$tag.sd"
  if [ "$IMG" = "$FX/f_capture_track.elf" ]; then
    # f_capture_track's cfg language byte expects 1: the EUR row.
    sh tools/run-guest.sh "$IMG" 30 "$G" --romfs "$ROMFS" --save-dir "$T/$tag.sd" --frames "$frames" --title eur "$@"
  else
    sh tools/run-guest.sh "$IMG" 30 "$G" --romfs "$ROMFS" --save-dir "$T/$tag.sd" --frames "$frames" "$@"
  fi
}
records() {  # records <a.cap> <l.cap> <k>: L's records are A's from frame k on
  python3 - "$1" "$2" "$3" <<'EOF'
import struct, sys
def frames(d):
    idx = open(d + '/index.bin', 'rb').read()
    data = open(d + '/capture.bin', 'rb').read()
    return [(struct.unpack_from('<I', idx, 16 + 16 * k)[0],
             data[struct.unpack_from('<Q', idx, 24 + 16 * k)[0]:][:struct.unpack_from('<I', idx, 20 + 16 * k)[0]])
            for k in range((len(idx) - 16) // 16)]
a, l, n = frames(sys.argv[1]), frames(sys.argv[2]), int(sys.argv[3])
sys.exit(0 if l and [x for x in a if x[0] >= n] == l and l[0][0] == n else 1)
EOF
}

# --- capture ---------------------------------------------------------------------------------
guest a 6 --capture "$T/a.cap" >"$T/a.log" 2>&1
"$B/pica-replay" digest "$T/a.cap" >"$T/a.dig" 2>&1 || bad "pica-replay of the uninterrupted recording: $(tail -n 1 "$T/a.dig")"
for k in 1 2 3 4 5; do
  guest "b$k" "$k" --capture "$T/b$k.cap" --state-save-at "$k" "$T/s$k" >"$T/b$k.log" 2>&1
  grep -aq "^guest: STATE saved at frame $k " "$T/b$k.log" || { bad "capture: no state at frame $k: $(grep -a '^guest: STATE' "$T/b$k.log")"; continue; }
  guest "l$k" 6 --capture "$T/l$k.cap" --state-load "$T/s$k" >"$T/l$k.log" 2>&1
  rc=$?
  [ "$rc" -eq 4 ] && records "$T/a.cap" "$T/l$k.cap" "$k" && ok ||
    bad "capture k=$k: the loaded run's records (exit $rc) are not the uninterrupted run's from frame $k"
  "$B/pica-replay" digest "$T/b$k.cap" --save "$k" "$T/r$k.bin" >"$T/b$k.dig" 2>&1
  "$B/pica-replay" digest "$T/l$k.cap" --load "$T/r$k.bin" >"$T/l$k.dig" 2>&1
  grep -a '^frame ' "$T/a.dig" | awk -v n="$k" '$2 >= n' >"$T/a$k.pic"
  grep -a '^frame ' "$T/l$k.dig" >"$T/l$k.pic"
  [ -s "$T/a$k.pic" ] && cmp -s "$T/a$k.pic" "$T/l$k.pic" && ok ||
    bad "capture k=$k: the pictures after the load differ: $(tail -n 1 "$T/l$k.dig")"
done

# The recorder's programs (tests/guest/run.sh's capture checks), records only (they show no
# screen): f_capture writes the heap after its last command before a pair, so its states hold
# SHADOW records (pages of the shadow that differ from the heap), which at least one must.
shadows=0
for pf in f_capture:3 f_capture_heap:3 f_capture_track:4 f_fault_history:15 f_fault_predict:20; do
  p=${pf%%:*} n=${pf#*:}
  IMG=$FX/$p.elf
  guest "$p.a" "$n" --capture "$T/$p.a.cap" >"$T/$p.a.log" 2>&1
  k=1
  while [ "$k" -lt "$n" ]; do
    guest "$p.b$k" "$k" --capture "$T/$p.b$k.cap" --state-save-at "$k" "$T/$p.s$k" >"$T/$p.b$k.log" 2>&1
    guest "$p.l$k" "$n" --capture "$T/$p.l$k.cap" --state-load "$T/$p.s$k" >"$T/$p.l$k.log" 2>&1
    rc=$?
    [ "$rc" -eq 4 ] && records "$T/$p.a.cap" "$T/$p.l$k.cap" "$k" && ok ||
      bad "capture $p k=$k: the loaded run's records (exit $rc) are not the uninterrupted run's from frame $k"
    s=$(python3 -c "
import struct, sys
d = open(sys.argv[1], 'rb').read(); at = 24; n = 0
while at < len(d):
    t, size = struct.unpack_from('<II', d, at); n += t == 20; at += 8 + size
print(n)" "$T/$p.s$k/guest.bin" 2>/dev/null || echo 0)
    shadows=$((shadows + s))
    k=$((k + 1))
  done
done
IMG=$FX/f_boundary_draw.elf
[ "$shadows" -gt 0 ] && ok || bad "capture: no state held a SHADOW record: the shadow went untested"

# --- boundary --------------------------------------------------------------------------------
live() {  # live <tag> [pica-live options] -- [guest options]: pica-live's log in $T/<tag>.txt
  tag=$1
  shift
  lopts=
  while [ "$1" != -- ]; do lopts="$lopts $1"; shift; done
  shift
  mkdir -p "$T/$tag.sd"
  # shellcheck disable=SC2086
  timeout -s KILL 120 "$B/pica-live" "$T/$tag.bin" "$T/$tag" 2000 --digest $lopts -- \
    sh tools/run-guest.sh "$IMG" 30 "$G" --romfs "$ROMFS" --save-dir "$T/$tag.sd" --boundary "$T/$tag.bin" "$@" \
    >"$T/$tag.txt" 2>&1
}
live la -- --frames 6
grep -qx 'pica-live: command exit 4' "$T/la.txt" || bad "boundary: the uninterrupted run did not end at its frames"
for k in 1 2 3 4 5; do
  live "lb$k" -- --frames 6 --state-save-at "$k" "$T/q$k"
  grep -aqx "pica-live: renderer state for frame $k written" "$T/lb$k.txt" &&
    grep -aq "^guest: STATE saved at frame $k " "$T/lb$k.txt" && [ -f "$T/q$k/renderer.bin" ] && ok ||
    { bad "boundary k=$k: no state with the renderer's part: $(grep -a 'STATE\|renderer' "$T/lb$k.txt" | head -n 2)"; continue; }
  live "ll$k" --state "$T/q$k" -- --frames 6 --state-load "$T/q$k"
  awk -v n="$k" '$2 >= n' "$T/la/digests.txt" >"$T/la$k.pic"
  grep -qx 'pica-live: command exit 4' "$T/ll$k.txt" && [ -s "$T/la$k.pic" ] &&
    cmp -s "$T/la$k.pic" "$T/ll$k/digests.txt" && ok ||
    bad "boundary k=$k: the loaded run's pictures differ: $(grep -a '^pica-live\|^guest: \(STOP\|FAIL\|END\)' "$T/ll$k.txt" | tail -n 2)"
done

# --- the app's requests ----------------------------------------------------------------------
# The guest takes a request at its next VBlank pair, which the ring puts up to three frames ahead
# of the app: the frame the state holds is the one its STATE line names.
live ra --request 1 save "$T/rs" -- --frames 12
f=$(sed -n 's/^guest: STATE saved at frame \([0-9]*\) .*/\1/p' "$T/ra.txt")
if [ -n "$f" ] && grep -qx "pica-live: renderer state for frame $f written" "$T/ra.txt" &&
   grep -qx 'pica-live: state request answered 1' "$T/ra.txt" && grep -qx 'pica-live: command exit 4' "$T/ra.txt"; then
  ok
  live rb --request "$((f + 1))" load "$T/rs" -- --frames 12
  # The restarted guest's pictures, from the state's frame on: the saving run's.
  awk -v n="$f" '$2 >= n' "$T/ra/digests.txt" >"$T/ra.pic"
  sed -n "/^frame $f /,\$p" "$T/rb/digests.txt" | tail -n "$(wc -l <"$T/ra.pic")" >"$T/rb.pic"
  if grep -qx 'pica-live: state request answered 3' "$T/rb.txt" &&
     grep -qx "pica-live: restarted from $T/rs at frame $f" "$T/rb.txt" &&
     grep -aq "^guest: END the app asked for a load of $T/rs after " "$T/rb.txt" &&
     grep -qx 'pica-live: command exit 4' "$T/rb.txt" && cmp -s "$T/ra.pic" "$T/rb.pic"; then
    ok
  else
    bad "request: the load was not answered, restarted or shown as saved: $(grep -a '^pica-live\|STATE\|END' "$T/rb.txt" | tail -n 4 | tr '\n' ' ')"
  fi
else
  bad "request: the save was not answered with both parts: $(grep -a '^pica-live\|STATE' "$T/ra.txt" | tail -n 3 | tr '\n' ' ')"
fi
# A load of a directory that holds no state is refused at the pair and the run goes on.
live rc --request 1 load "$T/nothing" -- --frames 12
grep -aq "^guest: STATE load refused at frame [0-9]*: $T/nothing: its guest.bin is missing" "$T/rc.txt" &&
  grep -qx 'pica-live: state request answered 2' "$T/rc.txt" && grep -qx 'pica-live: command exit 4' "$T/rc.txt" && ok ||
  bad "request: a load of no state was not refused by name: $(grep -a '^pica-live\|STATE' "$T/rc.txt" | tail -n 3 | tr '\n' ' ')"

# The owner's play is recorded (--record-input): a save goes on recording, and the recording
# still ends at the run's end; a load with --record-input is refused (it would not replay from the
# start).
live rd --request 1 save "$T/rds" -- --frames 12 --record-input "$T/rd.input"
grep -aq "^guest: STATE saved at frame [0-9]* to $T/rds: " "$T/rd.txt" && grep -qx 'pica-live: state request answered 1' "$T/rd.txt" &&
  grep -qx 'pica-live: command exit 4' "$T/rd.txt" && tail -n 1 "$T/rd.input" | grep -qx '# end at frame 12' && ok ||
  bad "record: a save while recording was not made, or the recording did not go on: $(grep -a '^pica-live\|STATE' "$T/rd.txt" | tail -n 3 | tr '\n' ' ')"
guest re 12 --state-load "$T/rds" --record-input "$T/re.input" >"$T/re.log" 2>&1
rc=$?
[ "$rc" -eq 2 ] && grep -aqx 'guest: FAIL record-input: a run loaded from a state is not recorded (its recording would not replay from the start)' "$T/re.log" &&
  [ ! -e "$T/re.input" ] && ok || bad "record: a load with --record-input was not refused (exit $rc): $(tail -n 1 "$T/re.log")"

# A load of a directory whose guest.bin is this image's but that has no renderer.bin is refused at
# the pair (the app could not start a session from it), and the run goes on; without that check
# the guest ended (exit 7) for a load the app cannot make.
rm -rf "$T/norend"
cp -R "$T/q3" "$T/norend" 2>/dev/null && rm -f "$T/norend/renderer.bin"
live rn --request 1 load "$T/norend" -- --frames 12
grep -aq "^guest: STATE load refused at frame [0-9]*: $T/norend: it has no renderer.bin" "$T/rn.txt" &&
  grep -qx 'pica-live: state request answered 2' "$T/rn.txt" && grep -qx 'pica-live: command exit 4' "$T/rn.txt" && ok ||
  bad "request: a load of a state without renderer.bin was not refused by name: $(grep -a '^pica-live\|STATE' "$T/rn.txt" | tail -n 3 | tr '\n' ' ')"
# A request word whose kind the app never writes (7) stops the guest by name at the pair that
# takes it (state.cpp state_at_frame), not ignored unanswered: the word is written into the
# boundary file after pica-live made it and before the guest starts (the command does it first).
mkdir -p "$T/rk.sd"
timeout -s KILL 120 "$B/pica-live" "$T/rk.bin" "$T/rk" 2000 --digest -- sh -c '
  python3 -c "
import mmap, struct, sys
f = open(sys.argv[1], \"r+b\"); m = mmap.mmap(f.fileno(), 0x1000)
struct.pack_into(\"<I\", m, 0x380, 1 << 8 | 7); m.flush()" "$1" && shift && exec "$@"' poke "$T/rk.bin" \
  sh tools/run-guest.sh "$IMG" 30 "$G" --romfs "$ROMFS" --save-dir "$T/rk.sd" --boundary "$T/rk.bin" --frames 12 \
  >"$T/rk.txt" 2>&1
grep -aq "^guest: STOP boundary state request: app_state's kind 7 is not one the app writes" "$T/rk.txt" &&
  grep -qx 'pica-live: command exit 3' "$T/rk.txt" && ok ||
  bad "request: a request of kind 7 did not stop the guest by name: $(grep -a '^pica-live\|^guest: \(STOP\|END\)' "$T/rk.txt" | tail -n 2 | tr '\n' ' ')"

# --- a damaged renderer.bin ------------------------------------------------------------------
# renderer <name> <reason> <python on d, a bytearray of renderer.bin>: refused naming <reason>.
R=$T/r3.bin
renderer() {
  python3 -c "
import struct, sys
d = bytearray(open(sys.argv[1], 'rb').read())
recs = []
at = 16
while at < len(d):
    t, n = struct.unpack_from('<II', d, at); recs.append((at, t, n)); at += 8 + n
    if t == 0: break
$3
open(sys.argv[2], 'wb').write(d)" "$R" "$T/bad-$1.bin"
  "$B/pica-replay" digest "$T/l3.cap" --load "$T/bad-$1.bin" >"$T/bad-$1.txt" 2>&1
  rc=$?
  [ "$rc" -eq 2 ] && grep -q "^pica-replay: FAIL session: renderer state: .*$2" "$T/bad-$1.txt" && ! grep -q '^frame ' "$T/bad-$1.txt" && ok ||
    bad "renderer.bin $1 was not refused by name (exit $rc): $(tail -n 1 "$T/bad-$1.txt")"
}
gpu='[x for x in recs if x[1] == 1][0]'
renderer magic "not a renderer state of this version" "d[0] = 0x41"
renderer version "not a renderer state of this version" "struct.pack_into('<I', d, 8, 2)"
renderer gpu_size "the GPU record is not this build's" "a, t, n = $gpu; struct.pack_into('<I', d, a + 4, n - 4); del d[a + 8:a + 12]"
renderer gpu_stop "holds what no list leaves" "a, t, n = $gpu; d[a + 8:a + 8 + n] = b'\xff' * n"
renderer screens "the SCREENS record is malformed" "a = [x for x in recs if x[1] == 2][0][0]; struct.pack_into('<I', d, a + 8, 2)"
renderer screen_at "a screen's framebuffer lies outside" "a = [x for x in recs if x[1] == 2][0][0]; struct.pack_into('<II', d, a + 8, 1, 0x50000000)"
renderer vram_out "a memory record is malformed or lies outside its memory" "a = [x for x in recs if x[1] == 3][0][0]; struct.pack_into('<I', d, a + 8, 0x600000)"
renderer linear_odd "a memory record is malformed or lies outside its memory" "a = [x for x in recs if x[1] == 4][0][0]; struct.pack_into('<I', d, a + 8, 0x800)"
renderer unknown "a record of unknown type" "struct.pack_into('<I', d, recs[-1][0], 9)"
renderer tail "bytes after the END record" "d += b'\0' * 4"
renderer cut "the file ends early" "del d[recs[-1][0]:]"
renderer gpu_twice "the GPU record is not this build's" "a, t, n = $gpu; d[recs[-1][0]:recs[-1][0]] = d[a:a + 8 + n]"
# Without its GPU or its SCREENS record a renderer.bin started a session from a fresh processor or
# no screens, unrefused (the check of both was dropped, the tests passed).
renderer gpu_missing "the GPU or SCREENS record is missing" "a, t, n = $gpu; del d[a:a + 8 + n]"
renderer screens_missing "the GPU or SCREENS record is missing" "a, t, n = [x for x in recs if x[1] == 2][0]; del d[a:a + 8 + n]"

if [ "$fail" -eq 0 ]; then echo "STATE-FRAMES: PASS $checks checks"; else echo "STATE-FRAMES: FAIL"; exit 1; fi
