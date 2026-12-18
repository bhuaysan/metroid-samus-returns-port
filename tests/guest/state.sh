#!/bin/sh
# Savestates: a synthetic program saved at a VBlank pair and loaded in a new process must print
# what the uninterrupted run prints, and a state that does not fit is refused by name before the
# guest runs.
#
# For each program and each frame k = 1, 2, ... until a run reaches no frame k:
#   uninterrupted run                       -> its lines after "guest: enter"   (the body)
#   --state-save-at k <dir>                 -> the same log plus one "guest: STATE saved" line;
#                                              its lines before that line are the first half
#   --state-load <dir>                      -> its lines after "guest: STATE loaded": the second
# The saving run without its STATE line must be the uninterrupted log, and first half + second
# half must be the body, byte for byte (svc lines, GetSystemTick values, gx lines included). For
# k = 2 the loaded run is saved again at k + 1 and that state loaded too (a chain).
# Then, each its own check: a state loaded into another image, cut short, of another version,
# with a record of the wrong size, with an object's reference count the records do not give; a save while a module that is not stored yet is in use, which
# is refused by name, writes nothing and changes nothing else.
# Usage: sh tests/guest/state.sh [guest-binary] [repeats] [fixture-dir]
#        defaults: build/guest/guest, 1, build/fixtures/guest (tests/guest/build.sh fills it)
# Prints "STATE: PASS <n> splits, <m> checks" or the differences and "STATE: FAIL".
set -u
cd "$(dirname "$0")/../.."
G=${1:-build/guest/guest}
N=${2:-1}
FX=${3:-build/fixtures/guest}
T=${STATE_DIR:-build/state-test}   # its own per run when several run at once
rm -rf "$T"
mkdir -p "$T"
PROGRAMS="t_state_kinds t_state_memory"
OPTS="--gx-hash 1"
fail=0
splits=0
checks=0
run() {  # run <log> <image> [options]: the guest's exit code in $rc
  log=$1
  shift
  sh tools/run-guest.sh "$@" >"$log" 2>&1
  rc=$?
}
after() { sed -n "/$2/,\$p" "$1" | tail -n +2; }       # the lines after the first that matches
upto() { sed -n "/$2/q;p" "$1"; }                       # the lines before the first that matches
i=0
while [ "$i" -lt "$N" ]; do
  i=$((i + 1))
  for p in $PROGRAMS; do
    img=$FX/$p.elf
    run "$T/$p.full" "$img" 30 "$G" $OPTS
    if [ "$rc" -ne 0 ] || ! grep -aq "^debug: PASS" "$T/$p.full"; then
      echo "FAIL: $p uninterrupted (exit $rc)"; tail -n 3 "$T/$p.full"; fail=1; continue
    fi
    after "$T/$p.full" '^guest: enter ' >"$T/$p.body"
    k=1
    while :; do
      st=$T/$p.$k.state
      run "$T/$p.$k.save" "$img" 30 "$G" $OPTS --state-save-at "$k" "$st"
      if [ "$rc" -eq 0 ] && ! grep -aq '^guest: STATE' "$T/$p.$k.save"; then
        [ "$k" -gt 1 ] || { echo "FAIL: $p reaches no frame"; fail=1; }
        break   # the program ended before frame k
      fi
      grep -av '^guest: STATE saved at frame ' "$T/$p.$k.save" >"$T/$p.$k.rest"
      if [ "$rc" -ne 0 ] || ! grep -aq "^guest: STATE saved at frame $k " "$T/$p.$k.save" ||
         ! cmp -s "$T/$p.full" "$T/$p.$k.rest" || [ ! -f "$st/guest.bin" ] || [ ! -f "$st/meta.txt" ]; then
        echo "FAIL: $p save at frame $k (exit $rc) changed the run or wrote no state"
        grep -a '^guest: STATE\|^guest: STOP' "$T/$p.$k.save"; diff "$T/$p.full" "$T/$p.$k.rest" | head -n 5
        fail=1; break
      fi
      run "$T/$p.$k.load" "$img" 30 "$G" $OPTS --state-load "$st"
      { after "$T/$p.$k.save" '^guest: enter ' | upto - '^guest: STATE saved'; after "$T/$p.$k.load" '^guest: STATE loaded'; } >"$T/$p.$k.split"
      if [ "$rc" -ne 0 ] || ! cmp -s "$T/$p.body" "$T/$p.$k.split"; then
        echo "FAIL: $p split at frame $k (load exit $rc):"
        diff "$T/$p.body" "$T/$p.$k.split" | head -n 10
        grep -a '^guest: STOP\|^guest: FAIL' "$T/$p.$k.load"
        fail=1
      else
        splits=$((splits + 1))
      fi
      if [ "$k" -eq 2 ]; then   # a loaded run saved again, and that state loaded
        k2=$((k + 1))
        run "$T/$p.chain.save" "$img" 30 "$G" $OPTS --state-load "$st" --state-save-at "$k2" "$T/$p.chain.state"
        run "$T/$p.chain.load" "$img" 30 "$G" $OPTS --state-load "$T/$p.chain.state"
        { after "$T/$p.$k.save" '^guest: enter ' | upto - '^guest: STATE saved';
          after "$T/$p.chain.save" '^guest: STATE loaded' | upto - '^guest: STATE saved';
          after "$T/$p.chain.load" '^guest: STATE loaded'; } >"$T/$p.chain.split"
        if [ "$rc" -ne 0 ] || ! cmp -s "$T/$p.body" "$T/$p.chain.split"; then
          echo "FAIL: $p chain (saved at $k, loaded, saved at $k2, loaded; exit $rc):"
          diff "$T/$p.body" "$T/$p.chain.split" | head -n 10
          grep -a '^guest: STATE\|^guest: STOP\|^guest: FAIL' "$T/$p.chain.save" "$T/$p.chain.load"
          fail=1
        else
          splits=$((splits + 1))
        fi
      fi
      k=$((k + 1))
    done
  done
done

# A state that does not fit is refused by name (exit 2) before the guest runs: no line of the
# program, nothing loaded.
refused() {  # refused <name> <image> <state-dir> <expected text>
  run "$T/$1.log" "$2" 30 "$G" --state-load "$3"
  if [ "$rc" -eq 2 ] && [ "$(grep -a '^guest: FAIL' "$T/$1.log")" = "guest: FAIL state-load: $4" ] &&
     ! grep -aq '^debug: \|^guest: STATE loaded\|^guest: enter' "$T/$1.log"; then
    checks=$((checks + 1))
  else
    echo "FAIL: $1: want \"guest: FAIL state-load: $4\" and exit 2 (exit $rc):"; tail -n 2 "$T/$1.log"; fail=1
  fi
}
st=$T/t_state_kinds.2.state
if [ -f "$st/guest.bin" ]; then
  size=$(wc -c <"$st/guest.bin")
  refused other "$FX/t_state_memory.elf" "$st" "saved from another image"
  mkdir -p "$T/cut" "$T/version" "$T/size"
  # Cut 100 bytes into the last THREAD record (560 bytes with its head): the records after it
  # (the services', END) are gone with it.
  last=$(python3 -c "
import struct,sys
d=open(sys.argv[1],'rb').read(); at=24; last=0
while at < len(d):
    t,n=struct.unpack_from('<II',d,at)
    if t == 8: last=at
    at+=8+n
print(last)" "$st/guest.bin")
  head -c $((last + 100)) "$st/guest.bin" >"$T/cut/guest.bin"
  refused cut "$FX/t_state_kinds.elf" "$T/cut" "the file ends early (record type 8 at byte $last)"
  # The format version is the word at byte 8; the first record (a range, 16 bytes) is at 24.
  python3 -c "import sys; d=bytearray(open(sys.argv[1],'rb').read()); d[8]=1; open(sys.argv[2],'wb').write(d)" "$st/guest.bin" "$T/version/guest.bin"
  refused version "$FX/t_state_kinds.elf" "$T/version" "format version 1, this guest reads 4"
  python3 -c "import sys; d=bytearray(open(sys.argv[1],'rb').read()); d[28]=20; open(sys.argv[2],'wb').write(d)" "$st/guest.bin" "$T/size/guest.bin"
  refused size "$FX/t_state_kinds.elf" "$T/size" "a record of type 1 has the wrong size 20"
  refused none "$FX/t_state_kinds.elf" "$T/nothing-here" "cannot open <dir>/guest.bin"
  # The first OBJECT record (type 4) with one reference more than its holders give it.
  mkdir -p "$T/refs"
  obj=$(python3 -c "
import struct,sys
d=bytearray(open(sys.argv[1],'rb').read()); at=24; k=0
while at < len(d):
    t,n=struct.unpack_from('<II',d,at)
    if t == 4:
        struct.pack_into('<I',d,at+12,struct.unpack_from('<I',d,at+12)[0]+1)
        open(sys.argv[2],'wb').write(d); print(k); break
    k += t == 4; at+=8+n" "$st/guest.bin" "$T/refs/guest.bin")
  refs=$(python3 -c "
import struct,sys
d=open(sys.argv[1],'rb').read(); at=24
while at < len(d):
    t,n=struct.unpack_from('<II',d,at)
    if t == 4: print(struct.unpack_from('<I',d,at+12)[0]); break
    at+=8+n" "$T/refs/guest.bin")
  refused refs "$FX/t_state_kinds.elf" "$T/refs" "object $obj has $refs references, the records give it another number"
else
  echo "FAIL: no state was written"; fail=1
fi
# A module whose state is not stored: the save is refused at its frame by name, nothing is
# written, and the run is the uninterrupted one but for that line. --measure (with --capture: its
# windows are wall-clock; at 3 frames it prints no MEASURE line).
run "$T/hid.full" "$FX/f_hid_no_input.elf" 30 "$G" --frames 3 --capture "$T/hid.cap.full" --measure 100
run "$T/hid.save" "$FX/f_hid_no_input.elf" 30 "$G" --frames 3 --capture "$T/hid.cap" --measure 100 --state-save-at 2 "$T/hid.state"
if [ "$rc" -eq 4 ] && [ ! -e "$T/hid.state" ] && [ ! -e "$T/hid.state.tmp" ] &&
   [ "$(grep -a '^guest: STATE' "$T/hid.save")" = "guest: STATE refused at frame 2: --measure (capture.cpp): in use, not stored yet (its window and stage times are wall-clock; a loaded run's MEASURE lines would start mid-window)" ] &&
   grep -av '^guest: STATE refused' "$T/hid.save" | sed "s|$T/hid.cap|$T/hid.cap.full|" | cmp -s "$T/hid.full" -; then
  checks=$((checks + 1))
else
  echo "FAIL: a save while --measure measures (exit $rc):"; grep -a '^guest: STATE\|^guest: STOP' "$T/hid.save"; fail=1
fi
# The --record-input recorder is a file the game never reads: a save while it records is made,
# and the run and its recording are the uninterrupted ones but for the STATE line.
run "$T/rec.full" "$FX/f_hid_no_input.elf" 30 "$G" --frames 3 --record-input "$T/rec.rec.full"
run "$T/rec.save" "$FX/f_hid_no_input.elf" 30 "$G" --frames 3 --record-input "$T/rec.rec" --state-save-at 2 "$T/rec.state"
if [ "$rc" -eq 4 ] && [ -f "$T/rec.state/guest.bin" ] && grep -aq '^guest: STATE saved at frame 2 ' "$T/rec.save" &&
   grep -av '^guest: STATE saved' "$T/rec.save" | sed "s|$T/rec.rec|$T/rec.rec.full|" | cmp -s "$T/rec.full" - &&
   cmp -s "$T/rec.rec" "$T/rec.rec.full"; then
  checks=$((checks + 1))
else
  echo "FAIL: a save while --record-input records (exit $rc):"; grep -a '^guest: STATE\|^guest: STOP' "$T/rec.save"; fail=1
fi

# The bounds of a load's checks, the save's directory, and what a load gives back that no line
# shows, each pinned by a mutation the checks above let through.
# patch <src> <dst-dir> <type> <nth> <offset> <u32>: the nth record of that type with the word at
# that payload offset replaced (offset -4: the record's size); type 0 offset -1: 8 bytes after END.
patch() {
  mkdir -p "$2"
  python3 -c "
import struct,sys
d=bytearray(open(sys.argv[1],'rb').read()); t,k,off,v=(int(x,0) for x in sys.argv[3:7]); at=24; i=0
while at < len(d):
    tt,n=struct.unpack_from('<II',d,at)
    if tt == t and i == k:
        if off == -1: d += bytes(8)
        else: struct.pack_into('<I',d,at+8+off,v)
        break
    i += tt == t; at+=8+n
open(sys.argv[2]+'/guest.bin','wb').write(d)" "$1" "$2" "$3" "$4" "$5" "$6"
}
add_range() {  # add_range <src> <dst-dir> <addr> <len> <writable>: one RANGE record more, before END
  mkdir -p "$2"
  python3 -c "
import struct,sys
d=bytearray(open(sys.argv[1],'rb').read()); a,n,w=(int(x,0) for x in sys.argv[3:6])
d[-8:-8]=struct.pack('<IIIIII',1,16,a,n,w,w); open(sys.argv[2]+'/guest.bin','wb').write(d)" "$1" "$2" "$3" "$4" "$5"
}
sm=$T/t_state_memory.2.state/guest.bin
if [ -f "$sm" ]; then
  mi=$FX/t_state_memory.elf
  # PAGES #1 (the image's data page) moved to 0x50000000: outside every range.
  patch "$sm" "$T/b_pages" 2 1 0 0x50000000
  refused b_pages "$mi" "$T/b_pages" "pages at 0x50000000+0x1000 lie outside every stored range"
  # A range over the stub area (0x01000000): mapped anew, it would wipe the stubs.
  add_range "$sm" "$T/b_stub" 0x01000000 0x1000 1
  refused b_stub "$mi" "$T/b_stub" "range 0x01000000+0x1000 is malformed"
  # RANGE #4, VRAM (read-only here), saved as writable: this process's VRAM is not in the state.
  patch "$sm" "$T/b_vram" 1 4 8 1
  python3 -c "
import struct,sys
d=bytearray(open(sys.argv[1],'rb').read()); struct.pack_into('<I',d,24+4*24+8+12,1); open(sys.argv[1],'wb').write(d)" "$T/b_vram/guest.bin"
  refused b_vram "$mi" "$T/b_vram" "range 0x1f000000+0x600000 is mapped here but not in the state"
  # THREAD #1 in slot 16: one past the table (kMaxThreads).
  patch "$sm" "$T/b_slot" 8 1 0 16
  refused b_slot "$mi" "$T/b_slot" "a thread record is malformed"
  # HANDLE #0 naming object 99 of 8.
  patch "$sm" "$T/b_handle" 5 0 8 99
  refused b_handle "$mi" "$T/b_handle" "handle record 0 is malformed"
  # Eight bytes after the END record.
  patch "$sm" "$T/b_tail" 0 0 -1 0
  refused b_tail "$mi" "$T/b_tail" "bytes after the end record"
else
  echo "FAIL: no state of t_state_memory at frame 2"; fail=1
fi

# A save into a directory that holds a state replaces it whole and leaves no <dir>.tmp; a refused
# save into it, or one whose directory cannot be made, writes nothing and changes no other line.
D=$T/dir.state
ki=$FX/t_state_kinds.elf
run "$T/dir.1" "$ki" 30 "$G" $OPTS --state-save-at 2 "$D"
cp "$D/guest.bin" "$T/dir.first" 2>/dev/null
run "$T/dir.2" "$ki" 30 "$G" $OPTS --state-save-at 3 "$D"
if [ "$rc" -eq 0 ] && grep -aq '^guest: STATE saved at frame 3 ' "$T/dir.2" && [ ! -e "$D.tmp" ] &&
   grep -qx 'frame 3' "$D/meta.txt" && cmp -s "$D/guest.bin" "$T/t_state_kinds.3.state/guest.bin" &&
   ! cmp -s "$D/guest.bin" "$T/dir.first"; then
  checks=$((checks + 1))
else
  echo "FAIL: a save over an older state (exit $rc):"; grep -a '^guest: STATE' "$T/dir.2"; ls -d "$D.tmp" 2>/dev/null; fail=1
fi
run "$T/dir.3" "$FX/f_hid_no_input.elf" 30 "$G" --frames 3 --capture "$T/dir.cap" --measure 100 --state-save-at 2 "$D"
if [ "$rc" -eq 4 ] && grep -aq '^guest: STATE refused at frame 2: --measure' "$T/dir.3" && [ ! -e "$D.tmp" ] &&
   cmp -s "$D/guest.bin" "$T/t_state_kinds.3.state/guest.bin" && grep -qx 'frame 3' "$D/meta.txt"; then
  checks=$((checks + 1))
else
  echo "FAIL: a refused save changed the older state in its directory (exit $rc)"; fail=1
fi
run "$T/dir.4" "$ki" 30 "$G" $OPTS --state-save-at 2 "$T/no-such-parent/x"
if [ "$rc" -eq 0 ] && [ ! -e "$T/no-such-parent" ] &&
   [ "$(grep -a '^guest: STATE' "$T/dir.4")" = "guest: STATE refused at frame 2: cannot make $T/no-such-parent/x.tmp: No such file or directory" ] &&
   grep -av '^guest: STATE refused' "$T/dir.4" | cmp -s "$T/t_state_kinds.full" -; then
  checks=$((checks + 1))
else
  echo "FAIL: a save whose directory cannot be made (exit $rc):"; grep -a '^guest: STATE' "$T/dir.4"; fail=1
fi
# A state directory that is the run's --save-dir (or lies inside it, or
# holds it) would be swapped and its old contents removed while the game still writes its save
# files there: t_state_services keeps /st.bin open and reads it back at the end. Each such save is
# refused by name, the run is the uninterrupted one but for that line (its read-back passes) and
# the save directory holds what the uninterrupted run's holds. So is a save onto a directory that
# is not a state, which is left as it was.
sv=$FX/t_state_services.elf
place() {  # place <name> <save-dir> <state-dir> <expected refusal>
  rm -rf "$T/pl.$1"; mkdir -p "$T/pl.$1" "$(dirname "$2")"
  run "$T/pl.$1.full" "$sv" 30 "$G" --romfs "$FX/romfs.bin:0x1000:0x1800" --save-dir "$T/pl.$1/full"
  run "$T/pl.$1.log" "$sv" 30 "$G" --romfs "$FX/romfs.bin:0x1000:0x1800" --save-dir "$2" --state-save-at 3 "$3"
  if [ "$rc" -eq 0 ] && grep -aq '^debug: PASS state_services' "$T/pl.$1.log" &&
     [ "$(grep -a '^guest: STATE' "$T/pl.$1.log")" = "guest: STATE refused at frame 3: $4" ] &&
     grep -av '^guest: STATE refused' "$T/pl.$1.log" | sed "s|$2|$T/pl.$1/full|g" | cmp -s "$T/pl.$1.full" - &&
     cmp -s "$T/pl.$1/full/savedata/st.bin" "$2/savedata/st.bin"; then
    checks=$((checks + 1))
  else
    echo "FAIL: a save onto its own --save-dir ($1, exit $rc):"; grep -a '^guest: STATE\|^debug: FAIL\|^guest: STOP' "$T/pl.$1.log"; fail=1
  fi
}
place same "$T/pl.same/x" "$T/pl.same/x" "the state directory $T/pl.same/x and --save-dir $T/pl.same/x lie inside one another"
place inside "$T/pl.inside/x" "$T/pl.inside/x/st" "the state directory $T/pl.inside/x/st and --save-dir $T/pl.inside/x lie inside one another"
place holds "$T/pl.holds/st/x" "$T/pl.holds/st" "the state directory $T/pl.holds/st and --save-dir $T/pl.holds/st/x lie inside one another"
mkdir -p "$T/pl.other.keep" && echo mine >"$T/pl.other.keep/notes.txt"
place other "$T/pl.other/x" "$T/pl.other.keep" "$T/pl.other.keep exists and is not a state (no MSRSTATE marker): not replaced"
[ "$(cat "$T/pl.other.keep/notes.txt" 2>/dev/null)" = mine ] && [ ! -e "$T/pl.other.keep.tmp" ] ||
  { echo "FAIL: a save onto a directory that is not a state changed it"; fail=1; }
# The same state loaded twice: the same lines.
run "$T/dir.l1" "$ki" 30 "$G" $OPTS --state-load "$D"
r1=$rc
run "$T/dir.l2" "$ki" 30 "$G" $OPTS --state-load "$D"
if [ "$r1" -eq 0 ] && [ "$rc" -eq 0 ] && cmp -s "$T/dir.l1" "$T/dir.l2"; then
  checks=$((checks + 1))
else
  echo "FAIL: one state loaded twice printed two logs (exits $r1 $rc)"; diff "$T/dir.l1" "$T/dir.l2" | head -n 5; fail=1
fi

# fs:USER's mutable service state: SetPriority(0) and a closed OpenDirectory session kept open
# survive a save and load; the archive's changed flag is checked next.
sv=$FX/t_state_services.elf
romfs_args="--romfs $FX/romfs.bin:0x1000:0x1800"
mkdir -p "$T/fsstate.full.sd" "$T/fsstate.save.sd" "$T/fsstate.load.sd"
run "$T/fsstate.full.log" "$sv" 30 "$G" $romfs_args --save-dir "$T/fsstate.full.sd"
run "$T/fsstate.save.log" "$sv" 30 "$G" $romfs_args --save-dir "$T/fsstate.save.sd" --state-save-at 3 "$T/fsstate.state"
run "$T/fsstate.load.log" "$sv" 30 "$G" $romfs_args --save-dir "$T/fsstate.load.sd" --state-load "$T/fsstate.state"
after "$T/fsstate.full.log" '^guest: enter ' >"$T/fsstate.body"
{ after "$T/fsstate.save.log" '^guest: enter ' | upto - '^guest: STATE saved';
  after "$T/fsstate.load.log" '^guest: STATE loaded'; } >"$T/fsstate.split"
if [ "$rc" -eq 0 ] && grep -aq "^debug: PASS state_services" "$T/fsstate.load.log" &&
   cmp -s "$T/fsstate.body" "$T/fsstate.split"; then
  checks=$((checks + 1))
else
  echo "FAIL: fs:USER service state across a save and load (exit $rc):"
  diff "$T/fsstate.body" "$T/fsstate.split" | head -n 8
  grep -a '^guest: STATE\|^guest: STOP\|^guest: FAIL' "$T/fsstate.load.log"; fail=1
fi
# The archive-changed flag: CloseArchive of the last archive stops on the uncommitted change in
# both the uninterrupted run and a load of a state saved after the change.
mkdir -p "$T/changed.full.sd" "$T/changed.save.sd" "$T/changed.load.sd"
chg=$FX/s_state_fs_changed.elf
run "$T/changed.full.log" "$chg" 30 "$G" $romfs_args --save-dir "$T/changed.full.sd"
run "$T/changed.save.log" "$chg" 30 "$G" $romfs_args --save-dir "$T/changed.save.sd" --state-save-at 1 "$T/changed.state"
run "$T/changed.load.log" "$chg" 30 "$G" $romfs_args --save-dir "$T/changed.load.sd" --state-load "$T/changed.state"
if [ "$rc" -eq 3 ] && grep -aq "^guest: STATE saved at frame 1 " "$T/changed.save.log" &&
   grep -aq '^guest: STOP CloseArchive 0x1: uncommitted changes$' "$T/changed.full.log" &&
   grep -aq '^guest: STOP CloseArchive 0x1: uncommitted changes$' "$T/changed.load.log" &&
   ! grep -aq '^debug: PASS' "$T/changed.load.log"; then
  checks=$((checks + 1))
else
  echo "FAIL: fs:USER archive-changed flag across a save and load (exit $rc):"
  grep -a '^guest: STATE\|^guest: STOP\|^debug: PASS' "$T/changed.save.log" "$T/changed.load.log"; fail=1
fi
# The archive-changed flag with every archive closed: a change pending after CloseArchive while
# the file session stays open is a valid state and the flag survives the load. The next
# CloseArchive stops on it in both the uninterrupted run and the loaded run.
mkdir -p "$T/closed.full.sd" "$T/closed.save.sd" "$T/closed.load.sd"
cls=$FX/s_state_fs_closed.elf
run "$T/closed.full.log" "$cls" 30 "$G" $romfs_args --save-dir "$T/closed.full.sd"
run "$T/closed.save.log" "$cls" 30 "$G" $romfs_args --save-dir "$T/closed.save.sd" --state-save-at 1 "$T/closed.state"
run "$T/closed.load.log" "$cls" 30 "$G" $romfs_args --save-dir "$T/closed.load.sd" --state-load "$T/closed.state"
if [ "$rc" -eq 3 ] && grep -aq "^guest: STATE saved at frame 1 " "$T/closed.save.log" &&
   grep -aq '^guest: STATE loaded from ' "$T/closed.load.log" &&
   grep -aq '^guest: STOP CloseArchive 0x2: uncommitted changes$' "$T/closed.full.log" &&
   grep -aq '^guest: STOP CloseArchive 0x2: uncommitted changes$' "$T/closed.load.log" &&
   ! grep -aq '^debug: PASS' "$T/closed.load.log"; then
  checks=$((checks + 1))
else
  echo "FAIL: fs:USER archive-changed flag after the last archive closed (exit $rc):"
  grep -a '^guest: STATE\|^guest: STOP\|^debug: PASS\|^guest: FAIL' "$T/closed.save.log" "$T/closed.load.log"; fail=1
fi
# A save refused with a reason returned by the scheduler prints that reason, not an empty one.
run "$T/refused.log" "$FX/t_state_refused.elf" 30 "$G" $OPTS --state-save-at 1 "$T/refused.state"
if [ "$rc" -eq 0 ] && [ ! -e "$T/refused.state" ] &&
   grep -aqx 'guest: STATE refused at frame 1: the main thread has exited' "$T/refused.log" &&
   grep -aq '^debug: PASS state_refused' "$T/refused.log"; then
  checks=$((checks + 1))
else
  echo "FAIL: a save refusal with a named reason (exit $rc):"
  grep -a '^guest: STATE\|^debug:' "$T/refused.log"; fail=1
fi

# c_state_ro_heap: a read-only heap page, mapped anew by the load, stays read-only (V's write at
# frame 4 kills the loaded run as it kills the uninterrupted one); a thread that exits after the
# load, and a CreateThread after it, give the uninterrupted run's lines. No core file.
p=c_state_ro_heap
img=$FX/$p.elf
(ulimit -c 0; sh tools/run-guest.sh "$img" 30 "$G" $OPTS >"$T/$p.full" 2>&1); rc=$?
if [ "$rc" -ne 139 ] || ! grep -aq '^debug: VRAM read$' "$T/$p.full"; then
  echo "FAIL: $p uninterrupted (exit $rc)"; fail=1
else
  after "$T/$p.full" '^guest: enter ' >"$T/$p.body"
  for k in 1 2 3 4; do
    st=$T/$p.$k.state
    (ulimit -c 0; sh tools/run-guest.sh "$img" 30 "$G" $OPTS --state-save-at "$k" "$st" >"$T/$p.$k.save" 2>&1); rs=$?
    (ulimit -c 0; sh tools/run-guest.sh "$img" 30 "$G" $OPTS --state-load "$st" >"$T/$p.$k.load" 2>&1); rc=$?
    { after "$T/$p.$k.save" '^guest: enter ' | upto - '^guest: STATE saved'; after "$T/$p.$k.load" '^guest: STATE loaded'; } >"$T/$p.$k.split"
    if [ "$rs" -eq 139 ] && [ "$rc" -eq 139 ] && grep -aq "^guest: STATE saved at frame $k " "$T/$p.$k.save" &&
       ! grep -aq '^debug: PASS' "$T/$p.$k.load" && cmp -s "$T/$p.body" "$T/$p.$k.split"; then
      splits=$((splits + 1))
    else
      echo "FAIL: $p split at frame $k (save exit $rs, load exit $rc):"; diff "$T/$p.body" "$T/$p.$k.split" | head -n 6; fail=1
    fi
  done
fi
if [ "$fail" -eq 0 ]; then echo "STATE: PASS $splits splits, $checks checks"; else echo "STATE: FAIL"; exit 1; fi
