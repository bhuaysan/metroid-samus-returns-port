#!/bin/sh
# Savestates: a damaged or hostile state whose records are well formed but whose values point
# outside guest memory must end by name before the guest runs ("guest: FAIL state-load: ...",
# exit 2), never run with them:
#   pc      THREAD #0's GuestCpu pc 0x50000000 (guest_resume pops it into pc: host code)
#   sp      THREAD #0's GuestCpu sp 0x50000000 (guest_resume pushes the pc there: a host write)
#   shared  the GSP block's OBJECT b (its mapped address) 0x50000000 (gsp_vblank writes there)
#   linear  MEMORY's linear heap end 0x50000000 (the next linear commit maps there, MAP_FIXED,
#           outside the reservation)
# and one case for each further address-valued field a state stores (below, with the line the
# refusal must name). tests/guest/run.sh runs it.
# Usage: sh tests/guest/state_hostile.sh [guest-binary] [fixture-dir]
#        defaults: build/guest/guest, build/fixtures/guest (tests/guest/build.sh fills it)
# Prints "STATE-HOSTILE: PASS <n> checks" or what ran and "STATE-HOSTILE: FAIL".
set -u
cd "$(dirname "$0")/../.."
G=${1:-build/guest/guest}
FX=${2:-build/fixtures/guest}
T=${STATE_DIR:-build/state-hostile}
rm -rf "$T"
mkdir -p "$T"
img=$FX/t_state_memory.elf
SRC=$T/src/guest.bin   # the state hostile() changes
ARGS=                  # the options a load of it needs besides --state-load
fail=0
checks=0
sh tools/run-guest.sh "$img" 30 "$G" --gx-hash 1 --state-save-at 2 "$T/src" >"$T/src.log" 2>&1
if [ ! -f "$T/src/guest.bin" ]; then
  echo "FAIL: no state of t_state_memory at frame 2"; echo "STATE-HOSTILE: FAIL"; exit 1
fi
# hostile <name> <type> <nth> <payload offset> <u32> <what> [<reason>]: that word of the nth
# record of that type replaced (offsets and values may be comma lists of the same length: the
# words of one record); the load must end by name before any line of the program, and its FAIL
# line must contain <reason> when one is given.
hostile() {
  mkdir -p "$T/$1"
  python3 -c "
import struct,sys
d=bytearray(open(sys.argv[1],'rb').read()); t,k=(int(x,0) for x in sys.argv[3:5]); at=24; i=0
offs=[int(x,0) for x in sys.argv[5].split(',')]; vals=[int(x,0) for x in sys.argv[6].split(',')]
while at < len(d):
    tt,n=struct.unpack_from('<II',d,at)
    if tt == t and i == k:
        for off,v in zip(offs,vals): struct.pack_into('<I',d,at+8+off,v)
        break
    i += tt == t; at+=8+n
open(sys.argv[2]+'/guest.bin','wb').write(d)" "$SRC" "$T/$1" "$2" "$3" "$4" "$5"
  judge "$1" "$6" "${7:-}"
}
# judge <name> <what> <reason>: load $T/<name>; it must end by name, its FAIL line with <reason>.
judge() {
  # Its own empty save directory: a load copies the state's save files there.
  mkdir -p "$T/$1.sd"
  # shellcheck disable=SC2086
  (ulimit -c 0; sh tools/run-guest.sh "$img" 30 "$G" --gx-hash 1 $ARGS --save-dir "$T/$1.sd" --state-load "$T/$1" >"$T/$1.log" 2>&1)
  rc=$?
  if [ "$rc" -eq 2 ] && grep -a '^guest: FAIL state-load: ' "$T/$1.log" | grep -aqF -- "$3" &&
     ! grep -aq '^debug: \|^guest: STATE loaded' "$T/$1.log"; then
    checks=$((checks + 1))
  else
    echo "FAIL: $1: a state with $2 was not refused by name (exit $rc):"
    grep -a '^guest: \(STATE\|FAIL\|STOP\)\|^debug: \(PASS\|V frame 3 made\)\|^qemu' "$T/$1.log" | head -n 3
    fail=1
  fi
}
# THREAD record: GuestCpu at payload offset 336; sp at +0x34, pc at +0x3C (runtime/guest/guest.h).
hostile pc 8 0 $((336 + 0x3C)) 0x50000000 "a thread's pc outside guest memory" "its pc 0x50000000"
hostile sp 8 0 $((336 + 0x34)) 0x50000000 "a thread's sp outside guest memory" "its sp 0x50000000"
# OBJECT #5 is t_state_memory's GSP block (kind 5, memory block); b is the word at offset 12.
hostile shared 4 5 12 0x50000000 "the GSP block mapped outside guest memory" "memory block 5 is mapped at 0x50000000"
# MEMORY: commit total, then the linear heap's end.
# HANDLES: the next handle value at the first one handed out, which a stored handle has (the
# counter would otherwise hand it out again).
hostile handle_next 6 0 0 0x10000 "a handle counter at or below a stored handle" "handle record 0 is malformed"
hostile linear 3 0 4 0x50000000 "the linear heap's end outside guest memory" "the linear heap's end 0x50000000"

# The further address-valued fields (the fix's commit body lists every field and its check).
# THREAD: pc in mapped memory that is not the image's code; svc_site not pc - 4; sp below
# read-only memory (VRAM); the thread-local block and host stack the resume sets anew; the main
# thread's entry (threads_init leaves it 0); thread #1's entry and stack top (CreateThread's).
# pc and svc_site (+0xD4) moved together, so that only the pc's own check can refuse them.
hostile pc_site 8 0 $((336 + 0x3C)),$((336 + 0xD4)) 0x50000000,0x4FFFFFFC "a thread's pc and svc site outside guest memory" "its pc 0x50000000"
hostile pc_heap 8 0 $((336 + 0x3C)),$((336 + 0xD4)) 0x08000004,0x08000000 "a thread's pc in the heap" "its pc 0x08000004"
hostile pc_odd 8 0 $((336 + 0x3C)),$((336 + 0xD4)) 0x001102DE,0x001102DA "a thread's pc not word-aligned" "its pc 0x001102de"
hostile sp_odd 8 0 $((336 + 0x34)) 0x0FFFFF12 "a thread's sp not word-aligned" "its sp 0x0fffff12"
hostile svc_site 8 0 $((336 + 0xD4)) 0x50000000 "a thread's svc site not before its pc" "its pc 0x"
hostile sp_ro 8 0 $((336 + 0x34)) 0x1F000010 "a thread's sp in read-only VRAM" "its sp 0x1f000010"
hostile tls 8 0 $((336 + 0xCC)) 0x50000000 "a thread's TLS block outside the TLS area" "its thread-local block 0x50000000"
hostile host_sp 8 0 $((336 + 0xC8)) 0x50000000 "a thread's host stack set" "its host stack 0x50000000"
hostile main_entry 8 0 320 0x00110000 "the main thread with an entry" "its entry 0x00110000"
hostile entry 8 1 320 0x50000000 "a thread's entry outside guest memory" "its entry 0x50000000"
hostile stack_top 8 1 324 0x50000000 "a thread's stack top outside guest memory" "its stack top 0x50000000"
# THREAD's polling word (332) and its continuation (44, Cont::poll 6) go together. Thread #0 is
# parked in a wait here: marked as in a poll yield too, the first idle event would make it ready
# with its wait unfinished; in Cont::poll without the mark, the record contradicts itself
# (threads_state_check).
hostile poll_mark 8 0 332 1 "a waiting thread marked as in a poll yield" "a thread record is malformed"
hostile poll_cont 8 0 44 6 "a thread in Cont::poll without the poll mark" "a thread record is malformed"
# A wait entry naming a session (not an event, thread, semaphore or mutex), with the two objects'
# reference counts moved to match so only the kind check can refuse it.
mkdir -p "$T/wait_session"
python3 -c "
import struct,sys
d=bytearray(open(sys.argv[1],'rb').read()); at=24; th=[]; objs=[]
while at < len(d):
    t,n=struct.unpack_from('<II',d,at)
    if t == 4: objs.append(at)
    if t == 8: th.append(at)
    at+=8+n
    if t == 0: break
thread=th[0]; old=struct.unpack_from('<I',d,thread+8+52)[0]
sess=next(i for i,o in enumerate(objs) if struct.unpack_from('<I',d,o+8)[0] == 4)
assert sess != old
struct.pack_into('<I',d,thread+8+52,sess)
for idx,delta in ((old,-1),(sess,1)):
    o=objs[idx]; refs=struct.unpack_from('<I',d,o+8+4)[0]
    struct.pack_into('<I',d,o+8+4,refs+delta)
open(sys.argv[2]+'/guest.bin','wb').write(d)" "$SRC" "$T/wait_session"
judge wait_session "a wait entry naming a session" "a thread record is malformed"
# THREAD's arbiter fields: t_state_kinds' thread slot 4 is C, blocked in ArbitrateAddress
# (continuation 3) on arbiter object 8 at a freed heap page; main (slot 0) is a sleeper with no
# arbiter. A blocked waiter's address must lie in a stored range or the heap/linear reservation,
# as ArbitrateAddress's guest_range_ok accepted it, and the arbiter and continuation must agree.
sh tools/run-guest.sh "$FX/t_state_kinds.elf" 30 "$G" --gx-hash 1 --state-save-at 2 "$T/kinds" >"$T/kinds.save" 2>&1
if [ ! -f "$T/kinds/guest.bin" ]; then echo "FAIL: no state of t_state_kinds at frame 2"; fail=1; fi
img_memory=$img; src_memory=$SRC
img=$FX/t_state_kinds.elf
SRC=$T/kinds/guest.bin
hostile arbiter_address 8 4 312 0x50000000 "a blocked arbiter waiter's address outside every range" "its arbiter address 0x50000000"
hostile arbiter_stub 8 4 312 0x01000000 "a blocked arbiter waiter's address in the stub area" "its arbiter address 0x01000000"
hostile arbiter_stale_stub 8 0 312 0x01000000 "a non-waiter's arbiter address in the stub area" "its arbiter address 0x01000000"
hostile arbiter_cont 8 4 44 2 "a thread with an arbiter but not in its continuation" "its arbiter and continuation do not match"
hostile arbiter_missing 8 0 44 3 "a thread in the arbiter continuation without an arbiter" "its arbiter and continuation do not match"
img=$img_memory; SRC=$src_memory
# OBJECT #5, the GSP block: its size a (offset 8) past the shared-block area; mapped at an
# address of the area that no stored range has. OBJECT #2, a session: service 4, an fs file
# (whose c would be a host descriptor).
hostile block_size 4 5 8 0x50000000 "a memory block larger than the shared-block area" "memory block 5 has the size 0x50000000"
hostile block_at 4 5 12 0x10001000 "a memory block mapped where no range is" "memory block 5 is mapped at 0x10001000"
hostile session 4 2 8 4 "an fs file session no OpenFile made" "object 2 is an fs:USER file no OpenFile could have left"
# The ids on either side of the session range in ipc.h (ServiceId).
hostile service_zero 4 2 8 0 "a session with no service" "object 2 is a session of service 0"
hostile service 4 2 8 14 "a session of a service neither srv: nor a port hands out" "object 2 is a session of service 14"
# MEMORY: the linear heap's end below the stored linear range 0x30000000+0x3000, and unaligned.
hostile linear_low 3 0 4 0x30001000 "the linear heap's end below a stored linear range" "range 0x30000000+0x3000 is not one a run could have mapped"
hostile linear_odd 3 0 4 0x30003800 "the linear heap's end not page-aligned" "the linear heap's end 0x30003800"
# RANGE #6 (0x08010000+0x1000, the read-only heap commit): moved to where no call maps, past
# the guest's end, over the image; PAGES #0's address outside every range.
hostile range_where 1 6 0 0x02000000 "a range no call could have mapped" "range 0x02000000+0x1000 is not one a run could have mapped"
hostile range_out 1 6 0 0x50000000 "a range outside guest memory" "range 0x50000000+0x1000 is malformed"
hostile range_image 1 6 0 0x00110000 "a range over the image" "range 0x00110000+0x1000 is malformed"
hostile pages 2 0 0 0x50000000 "pages outside every range" "pages at 0x50000000"

# Memory the HLE writes after a load with no mprotect of its own must be stored writable.
# RANGE #2, the thread-local area (command buffers): stored read-only without contents.
hostile tls_ro 1 2 8,12 0,0 "the thread-local area stored read-only" "range 0x1ff82000+0x2000 is mapped here but not in the state"
# The GSP block: OBJECT c 1 (MapMemoryBlock's read-only right), its RANGE stored read-only
# (with its contents: a read-only block of the shared-block area is HID's kind, whose bytes are
# stored), so that every other check holds; gsp::Gpu's VBlank queue write would fault in host
# code (exit 139).
mkdir -p "$T/gsp_ro"
python3 -c "
import struct,sys
d=bytearray(open(sys.argv[1],'rb').read()); at=24; recs=[]
while at < len(d):
    t,n=struct.unpack_from('<II',d,at); recs.append((at,t,n)); at+=8+n
    if t == 0: break
gsp=[at for at,t,n in recs if t == 9][0]
block=struct.unpack_from('<I',d,gsp+8+8)[0]            # StateGsp.shared: the block's index
o=[at for at,t,n in recs if t == 4][block]
addr=struct.unpack_from('<I',d,o+8+12)[0]; size=struct.unpack_from('<I',d,o+8+8)[0]
assert addr != 0
struct.pack_into('<I',d,o+8+16,1)                      # c: read-only
for at,t,n in recs:
    if t == 1 and struct.unpack_from('<II',d,at+8) == (addr,size):
        struct.pack_into('<II',d,at+8+8,0,1)           # writable 0, contents 1
open(sys.argv[2],'wb').write(d)" "$T/src/guest.bin" "$T/gsp_ro/guest.bin"
judge gsp_ro "the GSP block stored read-only" "the gsp::Gpu shared block is not read-write"
# The GSP block's size: OBJECT a 0x1000 changed to 0x2000 with its RANGE length matched, a page
# multiple inside the shared-block area, so only gsp_state_check's size check can refuse it.
mkdir -p "$T/gsp_size"
python3 -c "
import struct,sys
d=bytearray(open(sys.argv[1],'rb').read()); at=24; recs=[]
while at < len(d):
    t,n=struct.unpack_from('<II',d,at); recs.append((at,t,n)); at+=8+n
    if t == 0: break
gsp=[at for at,t,n in recs if t == 9][0]
block=struct.unpack_from('<I',d,gsp+8+8)[0]            # StateGsp.shared: the block's index
o=[at for at,t,n in recs if t == 4][block]
addr=struct.unpack_from('<I',d,o+8+12)[0]; size=struct.unpack_from('<I',d,o+8+8)[0]
assert size == 0x1000
new=0x2000
target=None
for at,t,n in recs:
    if t != 1: continue
    ra,rl=struct.unpack_from('<II',d,at+8)
    if (ra,rl) == (addr,size): target=at
    elif ra < addr+new and addr < ra+rl: raise SystemExit('ranges overlap')
assert target is not None
struct.pack_into('<I',d,o+8+8,new)                      # a: the block's size
struct.pack_into('<I',d,target+8+4,new)                 # the stored range's length
open(sys.argv[2],'wb').write(d)" "$T/src/guest.bin" "$T/gsp_size/guest.bin"
judge gsp_size "the GSP block of size 0x2000" "the gsp::Gpu shared block is not 0x1000 bytes"

# The seccomp net's sites (NET, record 21: count, then 64 sites) and the frame records' part
# (CAPTURE 19: frame, shadow size; SHADOW 20: address, then pages).
# insert <name> <type> <payload as hex> <what> <reason>: a record put before END.
insert() {
  mkdir -p "$T/$1"
  python3 -c "
import struct,sys
d=bytearray(open(sys.argv[1],'rb').read()); at=24
while at < len(d):
    t,n=struct.unpack_from('<II',d,at)
    if t == 0: break
    at+=8+n
p=bytes.fromhex(sys.argv[4]); d[at:at]=struct.pack('<II',int(sys.argv[3]),len(p))+p
open(sys.argv[2]+'/guest.bin','wb').write(d)" "$SRC" "$T/$1" "$2" "$3"
  judge "$1" "$4" "$5"
}
hostile net_count 21 0 0 65 "more net sites than the net keeps" "the NET record reports more sites than the net keeps"
hostile net_site 21 0 0,4 1,0x50000000 "a net site outside the image's code" "the NET record's site 0x50000000 is not in the image's code"
insert shadow_alone 20 "00000030$(printf '%08192d' 0)" "SHADOW records without CAPTURE" "SHADOW records without a CAPTURE record"
mkdir -p "$T/net_missing"
python3 -c "
import struct,sys
d=bytearray(open(sys.argv[1],'rb').read()); at=24
while at < len(d):
    t,n=struct.unpack_from('<II',d,at)
    if t == 21: del d[at:at+8+n]; break
    at+=8+n
open(sys.argv[2],'wb').write(d)" "$SRC" "$T/net_missing/guest.bin"
judge net_missing "no NET record" "record type 21 appears 0 times"
# A state saved without frame records, loaded with --capture: its first compare would record
# what the run that was never stopped did not.
cp -R "$T/src/." "$T/cap_none/"
ARGS="--capture $T/cap_none.cap"
judge cap_none "no CAPTURE record and --capture" "the state was saved without frame records"
ARGS=
# f_boundary_draw recorded (--capture) to frame 3: its CAPTURE record and its shadow.
SRC_KEEP=$SRC
img=$FX/f_boundary_draw.elf
ARGS="--romfs $FX/romfs.bin:0x1000:0x1800 --frames 6 --capture $T/cap.cap"
mkdir -p "$T/cap.save"
# shellcheck disable=SC2086
sh tools/run-guest.sh "$img" 30 "$G" --gx-hash 1 $ARGS --save-dir "$T/cap.save" --state-save-at 3 "$T/cap" >"$T/cap.log" 2>&1
SRC=$T/cap/guest.bin
[ -f "$SRC" ] || { echo "FAIL: no state of f_boundary_draw at frame 3"; fail=1; }
hostile cap_frame 19 0 0 2 "a CAPTURE frame not the state's" "the CAPTURE record (frame 2"
hostile cap_odd 19 0 4 0x1800 "a shadow of part of a page" "shadow 0x1800 bytes) is malformed"
hostile cap_big 19 0 4 0x08000000 "a shadow past the linear heap handed out" "shadow 0x8000000 bytes) is malformed"
insert cap_twice 19 "0300000000000000" "a second CAPTURE record" "more than one CAPTURE record"
insert shadow_out 20 "00000050$(printf '%08192d' 0)" "shadow pages outside the shadow" "shadow pages at 0x50000000+0x1000 lie outside the shadow"
insert shadow_odd 20 "00080030$(printf '%08192d' 0)" "shadow pages not page-aligned" "shadow pages at 0x30000800+0x1000 lie outside the shadow"
SRC=$SRC_KEEP
img=$FX/t_state_memory.elf
ARGS=

# The services' records. source <name> <program> <frame> [options]: its state at that
# frame becomes the one hostile() changes, loaded with the same options.
source_state() {
  n=$1; img=$FX/$2.elf; f=$3; shift 3
  ARGS="--romfs $FX/romfs.bin:0x1000:0x1800 $*"
  mkdir -p "$T/$n.save"
  # shellcheck disable=SC2086
  sh tools/run-guest.sh "$img" 30 "$G" --gx-hash 1 $ARGS --save-dir "$T/$n.save" --state-save-at "$f" "$T/$n" >"$T/$n.log" 2>&1
  SRC=$T/$n/guest.bin
  [ -f "$SRC" ] || { echo "FAIL: no state of $2 at frame $f"; grep -a '^guest: STATE' "$T/$n.log"; fail=1; }
}
# hid:USER (record 12, StateHid): f_hid_input with its input script, at frame 5. Words: 0 the
# block, 4-20 the events, 24 pad, 28 circle pad, 40 accelerometer on, 48 script lines, 52 the
# next line, 56 anchors, 64 the frame of the last input, 68/72 touch, 80 the script's hash,
# 88 the gyroscope on, 92 its ring entries, 96-104 the frame's turn, 112-128 the carry (f64
# each, degrees).
source_state hid f_hid_input 5 --frames 10 --input-script tests/guest/f_hid_input.input
hostile hid_block 12 0 0 0x7FFF "the HID block an object that is not there" "the hid:USER record is malformed"
hostile hid_event 12 0 4 0xFFFFFFFF "a HID block without its events" "the hid:USER record is malformed"
hostile hid_pad 12 0 24 0x1000 "a pad bit no button has" "the hid:USER record is malformed"
hostile hid_cpad 12 0 28 0x9D "a circle pad out of range" "the hid:USER record is malformed"
hostile hid_accel 12 0 40 2 "the accelerometer flag 2" "the hid:USER record is malformed"
hostile hid_gyro 12 0 88 2 "the gyroscope flag 2" "the hid:USER record is malformed"
hostile hid_carry 12 0 132 0x42300000 "a carry on word 2 past the writer's bound (2^36 degrees)" "the hid:USER record is malformed"
hostile hid_carry_neg 12 0 116 0xC2300000 "a carry on word 0 below the writer's bound" "the hid:USER record is malformed"
hostile hid_carry_nan 12 0 124 0x7FF80000 "a carry on word 1 that is not a number" "the hid:USER record is malformed"
hostile hid_next 12 0 52 0x7FFFFFFF "the script's next line past its end" "the hid:USER record is malformed"
hostile hid_now 12 0 64 0x7FFFFFFF "the last input's frame after the state's" "the hid:USER record is malformed"
hostile hid_touch 12 0 68,72 320,1 "a touch off the screen" "the hid:USER record is malformed"
hostile hid_script 12 0 80 0 "another input script" "saved with another --input-script"
hostile hid_lines 12 0 48 100 "another number of script lines" "saved with another --input-script"
hostile hid_anchors 12 0 56 1 "an anchor count without its HIDANCHOR records" "the hid:USER record's anchors are not its HIDANCHOR records"
hostile hid_touch_y 12 0 68,72 0x00F00000,1 "a touch below the screen (y 240)" "the hid:USER record is malformed"
# A script line with TOUCH up writes the touch section though touch_xy and touch_down are both 0:
# the script hash must refuse loading the state under a script without that flag.
mkdir -p "$T/hid_touch_up"
cp -R "$T/hid/." "$T/hid_touch_up/"
sed 's/^5 none$/5 none TOUCH up/' tests/guest/f_hid_input.input >"$T/hid_touch_up.input"
ARGS="--romfs $FX/romfs.bin:0x1000:0x1800 --frames 10 --input-script $T/hid_touch_up.input"
judge hid_touch_up "a script line 5 with TOUCH up" "saved with another --input-script"
# APT:U (record 10, StateApt): f_apt_notify at frame 3. Words: 0 the lock, 4/8 the events, 12
# Enable, 20 the parameter's command, 24 the notification, 28-40 the sleep and HOME flags.
source_state apt f_apt_notify 3 --frames 7 --input-script tests/guest/f_apt_notify.input
hostile apt_event 10 0 4 0xFFFFFFFF "one of Initialize's two events" "the APT:U record is malformed"
hostile apt_lock 10 0 0 0x7FFF "a lock that is not there" "the APT:U record is malformed"
hostile apt_flag 10 0 12 2 "the Enable flag 2" "the APT:U record is malformed"
hostile apt_command 10 0 20 2 "a parameter command APT never sets" "the APT:U record is malformed"
hostile apt_notified 10 0 24 2 "a notification APT never queues" "the APT:U record is malformed"
# objreset <name> <record type> <offset> <reset>: the event whose object index is the word at that
# offset of the service's record gets that reset type (OBJECT a; threads.h: 0 ONESHOT, 1 STICKY).
objreset() {
  mkdir -p "$T/$1"
  python3 -c "
import struct,sys
d=bytearray(open(sys.argv[1],'rb').read()); at=24; recs=[]
while at < len(d):
    t,n=struct.unpack_from('<II',d,at); recs.append((at,t,n)); at+=8+n
    if t == 0: break
svc=[at for at,t,n in recs if t == int(sys.argv[3])][0]
idx=struct.unpack_from('<I',d,svc+8+int(sys.argv[4]))[0]
o=[at for at,t,n in recs if t == 4][idx]
struct.pack_into('<I',d,o+8+8,int(sys.argv[5]))
open(sys.argv[2]+'/guest.bin','wb').write(d)" "$SRC" "$T/$1" "$2" "$3" "$4"
}
objreset apt_oneshot 10 4 0
judge apt_oneshot "Initialize's notification event ONESHOT (apt_event makes it STICKY)" "the APT:U record is malformed"
# dsp::DSP (record 14, StateDsp; 15, StateDspInput, 24 of them): t_dsp_mix_adpcm at frame 1.
# StateDsp words: 4 memory mapped, 12 the semaphore event, 16 the pipe's tail, 36 the master
# volume (f32). StateDspInput: 208 the playing buffer (address, samples, ...), 228 has_buffer,
# 244 the buffer-id flag, 248 decoded (s64).
source_state dsp t_dsp_mix_adpcm 1
hostile dsp_memory 14 0 4 0 "DSP memory stored though the DSP says it is not mapped" "range 0x1ff00000+0x80000 is not one a run could have mapped"
hostile dsp_event 14 0 12 0x7FFF "a semaphore event that is not there" "the dsp::DSP record is malformed"
hostile dsp_pipe 14 0 16 33 "more of the pipe left than it holds" "the dsp::DSP record is malformed"
hostile dsp_volume 14 0 36 0x7FC00000 "a master volume that is not a number" "the dsp::DSP record is malformed"
hostile dsp_samples 15 0 228,212 1,0 "an input playing a buffer of 0 samples" "the dsp::DSP input 0 is malformed"
hostile dsp_decoded 15 0 228,212,248,252 1,10,10,0 "an input decoded past its buffer's end" "the dsp::DSP input 0 is malformed"
hostile dsp_flag 15 3 244 2 "a buffer-id flag 2" "the dsp::DSP input 3 is malformed"
mkdir -p "$T/dsp_count"
python3 -c "
import struct,sys
d=bytearray(open(sys.argv[1],'rb').read()); at=24
while at < len(d):
    t,n=struct.unpack_from('<II',d,at)
    if t == 15: del d[at:at+8+n]; break
    at+=8+n
open(sys.argv[2],'wb').write(d)" "$SRC" "$T/dsp_count/guest.bin"
judge dsp_count "23 DSPINPUT records" "fewer DSPINPUT records than the DSP has inputs"
# duprec <name> <type> <copies>: the first record of that type followed by that many copies of
# itself (a count past what the load's tables hold must end by name, not write past them).
duprec() {
  mkdir -p "$T/$1"
  python3 -c "
import struct,sys
d=bytearray(open(sys.argv[1],'rb').read()); at=24
while at < len(d):
    t,n=struct.unpack_from('<II',d,at)
    if t == int(sys.argv[3]): d[at:at]=d[at:at+8+n]*int(sys.argv[4]); break
    at+=8+n
open(sys.argv[2]+'/guest.bin','wb').write(d)" "$SRC" "$T/$1" "$2" "$3"
}
duprec dsp_more 15 1
judge dsp_more "25 DSPINPUT records" "more DSPINPUT records than the DSP has inputs"
hostile dsp_decoded_low 15 0 228,212,248,252 1,10,0xFFFFFFFE,0xFFFFFFFF "an input decoded to sample -2" "the dsp::DSP input 0 is malformed"
# fs:USER (record 16, StateFs: 16 u64 archive handles, the next one at 128, priority at 136,
# priority_set at 140, archive_changed at 144, pad at 148; 17, StateFsFile: the session's object
# index, then at 8 its name) and y2r:u (18): t_state_services at frame 3,
# with /st.bin open for writing (object 7) and the RomFS open (object 8). A case that changes
# the state's directory copies it whole first (hostile() writes only guest.bin).
source_state fs t_state_services 3
cp "$T/fs/savedata/st.bin" "$T/st.bin.keep"
withsave() { mkdir -p "$T/$1/savedata" && cp "$T/st.bin.keep" "$T/$1/savedata/st.bin"; }
hostile fs_archive 16 0 0 7 "an archive handle OpenArchive has not handed out yet" "the fs:USER record is malformed"
hostile fs_next 16 0 128 0 "the next archive handle 0" "the fs:USER record is malformed"
hostile fs_priority 16 0 136 1 "a priority SetPriority never accepts" "the fs:USER record is malformed"
hostile fs_priority_set 16 0 140 2 "the priority-set flag 2" "the fs:USER record is malformed"
hostile fs_archive_changed 16 0 144 2 "the archive-changed flag 2" "the fs:USER record is malformed"
hostile fs_pad 16 0 148 1 "a non-zero pad word" "the fs:USER record is malformed"
# The closed FSDir session (service 12) with fields no OpenDirectory/FSDir:Close could leave.
cp -R "$T/fs/." "$T/fs_dir/"
python3 -c "
import struct,sys
d=bytearray(open(sys.argv[1],'rb').read()); at=24
while at < len(d):
    t,n=struct.unpack_from('<II',d,at)
    if t == 4 and struct.unpack_from('<I',d,at+8+8)[0] == 12:
        struct.pack_into('<II',d,at+8+12,0,1)
        break
    at+=8+n
open(sys.argv[2],'wb').write(d)" "$SRC" "$T/fs_dir/guest.bin"
judge fs_dir "a directory session that is not closed" "an fs:USER directory no OpenDirectory could have left"
withsave fsfile_name; hostile fsfile_name 17 0 8 0x2f2e2e2f "a save file named /../" "an FSFILE record is malformed"
withsave fsfile_object; hostile fsfile_object 17 0 0 8 "the RomFS session named as a save file" "an FSFILE record is malformed"
withsave fs_flags; hostile fs_flags 4 8 8,12,16 4,12,0 "the RomFS opened for writing" "object 8 is an fs:USER file no OpenFile could have left"
hostile y2r_flag 18 0 0 2 "the y2r:u driver flag 2" "the y2r:u record is malformed"
# Y2RCONV (22: end_interrupt, end_event, then the settings: line width at 24, the output
# transfer's address at 88). A width no multiple of 8 (a conversion of it writes past its output
# bytes); the output in a read-only stored range (the 0x1FF80000 page), which the conversion's
# write would fault on. With the save file, so that only the record's own check can refuse them.
withsave y2r_width; hostile y2r_width 22 0 24 12 "a y2r:u line width of 12" "the y2r:u record is malformed"
withsave y2r_out_ro; hostile y2r_out_ro 22 0 88 0x1FF80000 "the y2r:u output in read-only memory" "the y2r:u record is malformed"
withsave fs_twice; hostile fs_twice 16 0 0,8,128 1,1,2 "one archive handle open twice" "the fs:USER record is malformed"
# A name without its leading "/": the reopen path "<save-dir>/savedata" + name would be a file
# beside savedata/ ("savedataXst.bin"), which the state's directory also holds here.
withsave fsfile_noslash; cp "$T/st.bin.keep" "$T/fsfile_noslash/savedataXst.bin"
hostile fsfile_noslash 17 0 8 0x2E747358 "a save file name without its slash" "an FSFILE record is malformed"
if [ -e "$T/fsfile_noslash.sd/savedataXst.bin" ]; then echo "FAIL: fsfile_noslash: a file was made beside savedata/"; fail=1; fi
withsave fsfile_many; duprec fsfile_many 17 1100
judge fsfile_many "1101 FSFILE records (the table holds 1024)" "too many FSFILE records"
# The open save file's FSFILE record dropped: its session would write to a stored descriptor.
mkdir -p "$T/fs_unnamed/savedata" && cp "$T/st.bin.keep" "$T/fs_unnamed/savedata/st.bin"
python3 -c "
import struct,sys
d=bytearray(open(sys.argv[1],'rb').read()); at=24
while at < len(d):
    t,n=struct.unpack_from('<II',d,at)
    if t == 17: del d[at:at+8+n]; break
    at+=8+n
open(sys.argv[2],'wb').write(d)" "$SRC" "$T/fs_unnamed/guest.bin"
judge fs_unnamed "an open save file without its name" "object 7 is an fs:USER file no OpenFile could have left"
# The state's save files: the open one missing; a name OpenFile could not have made.
mkdir -p "$T/fs_missing" && cp "$SRC" "$T/fs_missing/guest.bin" && mkdir -p "$T/fs_missing/savedata"
judge fs_missing "an open save file not among its save files" "an open save file (FSFILE) is not in the state's savedata/"
mkdir -p "$T/fs_badname" && cp -R "$T/fs/." "$T/fs_badname/" && : >"$T/fs_badname/savedata/a b"
judge fs_badname "a save file named 'a b'" "the state's savedata/ holds something OpenFile could not have made"
mkdir -p "$T/fs_nested_dir" && cp -R "$T/fs/." "$T/fs_nested_dir/" && mkdir -p "$T/fs_nested_dir/savedata/sav/deeper"
judge fs_nested_dir "a directory inside a save directory" "the state's savedata/ holds something OpenFile could not have made"
# A --save-dir that already holds a save file: the load would mix the two; nothing is copied.
mkdir -p "$T/fs_full.sd/savedata" && echo keep >"$T/fs_full.sd/savedata/other.bin" && cp -R "$T/fs/." "$T/fs_full/"
judge fs_full "a --save-dir holding a save file" "--save-dir's savedata/ holds files"
if [ "$(cat "$T/fs_full.sd/savedata/other.bin")" != keep ] || [ -e "$T/fs_full.sd/savedata/st.bin" ]; then
  echo "FAIL: fs_full: the refused load changed the --save-dir"; fail=1
fi
# The RomFS open and no --romfs given to the load.
cp -R "$T/fs/." "$T/fs_romfs/"
ARGS=
judge fs_romfs "the RomFS open and no --romfs" "the state has the RomFS open: give --romfs"
if [ "$fail" -eq 0 ]; then echo "STATE-HOSTILE: PASS $checks checks"; else echo "STATE-HOSTILE: FAIL"; exit 1; fi
