#!/bin/sh
# Savestates of the services: synthetic programs for gsp::Gpu with VRAM, hid:USER with an input
# script, APT:U, dsp::DSP, fs:USER, nfc:u and y2r:u. A save at a VBlank pair loaded in a new
# process must print what the uninterrupted run prints. tests/guest/state.sh does the same for the
# kernel's side; this one runs the programs as tests/guest/run-one.sh does (--romfs, a --save-dir
# made by save_dir, an f_ program's --frames and input script).
#
# For each program and each frame k from 1 (every frame up to 12, then every STEP-th) until a
# run reaches no frame k:
#   uninterrupted run (its own save dir)    -> its lines after "guest: enter"   (the body)
#   --state-save-at k <dir> (its own)       -> the same log plus one "guest: STATE saved" line
#   --state-load <dir> with a fresh, empty --save-dir: the state brings the save files
# The saving run without its STATE line must be the uninterrupted log, and its lines before the
# STATE line followed by the loaded run's lines after "guest: STATE loaded" must be the body.
# A mixer program's --audio-out after the load must be the end of the uninterrupted run's.
# Every program must give at least one split, and the save directory the loaded run leaves must
# hold the files the uninterrupted run's holds, byte for byte.
# Usage: sh tests/guest/state_services.sh [guest-binary] [fixture-dir] [programs...]
#        defaults: build/guest/guest, build/fixtures/guest, the list below
# Prints "STATE-SERVICES: PASS <n> splits" or the differences and "STATE-SERVICES: FAIL".
set -u
cd "$(dirname "$0")/../.."
G=${1:-build/guest/guest}
FX=${2:-build/fixtures/guest}
[ $# -ge 2 ] && shift 2 || set --
T=${STATE_DIR:-build/state-services}
STEP=${STEP:-5}
rm -rf "$T"
mkdir -p "$T/save"
PROGRAMS=${*:-f_apt_notify f_apt_home_held f_apt_notify_closed f_hid_input f_hid_accel_script f_hid_cpad f_hid_touch f_hid_five_events f_hid_gyro_event f_hid_gyro_state f_dsp_frame t_dsp_mix_pcm t_dsp_mix_adpcm t_dsp_mix_aux t_dsp_mix_filter t_dsp_mix_filter_edge t_dsp_voice_queue t_dsp_voice_state t_state_services t_nfc f_input_anchor f_hid_no_input}
fail=0
splits=0
after() { sed -n "/$2/,\$p" "$1" | tail -n +2; }
upto() { sed -n "/$2/q;p" "$1"; }
for p in $PROGRAMS; do
  src=tests/guest/$p.c
  img=$FX/$p.elf
  romfs=$FX/romfs.bin:0x1000:0x1800
  [ "$(sed -n '2p' "$src")" = "// romfs: tree" ] && romfs="$FX/romfs-tree.bin:$(cat "$FX/romfs-tree.range")"
  set -- --romfs "$romfs" --gx-hash 1
  # As tests/guest/run-one.sh: only a program that names the title row gets it.
  case $p in
    f_capture_track|f_hid_no_input) set -- "$@" --title eur ;;
  esac
  n=$(sed -n '1s|^// frames: \([0-9][0-9]*\)$|\1|p' "$src")
  [ -n "$n" ] && set -- "$@" --frames "$n"
  [ -e "tests/guest/$p.input" ] && set -- "$@" --input-script "tests/guest/$p.input"
  want=0; [ -n "$n" ] && want=4
  # A mixer program also writes its sound (--audio-out, which changes no line): the loaded run's
  # samples must be the last samples of the uninterrupted run's, as many as it made.
  wav=; case $p in t_dsp_mix_*) wav=1 ;; esac
  full_sd=$T/save/$p.full
  sh tests/guest/save_dir.sh "$src" "$full_sd"
  sh tools/run-guest.sh "$img" 30 "$G" "$@" --save-dir "$full_sd" ${wav:+--audio-out "$T/$p.full.wav"} >"$T/$p.full" 2>&1
  rc=$?
  if [ "$rc" -ne "$want" ] || ! grep -aq '^debug: PASS' "$T/$p.full"; then
    echo "FAIL: $p uninterrupted (exit $rc)"; grep -av '^svc ' "$T/$p.full" | tail -n 3; fail=1; continue
  fi
  after "$T/$p.full" '^guest: enter ' >"$T/$p.body"
  k=1
  mine=0
  while :; do
    st=$T/$p.$k.state
    save_sd=$T/save/$p.$k.s
    sh tests/guest/save_dir.sh "$src" "$save_sd"
    sh tools/run-guest.sh "$img" 30 "$G" "$@" --save-dir "$save_sd" --state-save-at "$k" "$st" >"$T/$p.$k.save" 2>&1
    rc=$?
    if ! grep -aq '^guest: STATE' "$T/$p.$k.save"; then
      break   # the program ended before frame k
    fi
    grep -av '^guest: STATE saved at frame ' "$T/$p.$k.save" >"$T/$p.$k.rest"
    if [ "$rc" -ne "$want" ] || ! grep -aq "^guest: STATE saved at frame $k " "$T/$p.$k.save" ||
       ! cmp -s "$T/$p.full" "$T/$p.$k.rest"; then
      echo "FAIL: $p save at frame $k (exit $rc) changed the run or wrote no state"
      grep -a '^guest: STATE\|^guest: STOP' "$T/$p.$k.save"; diff "$T/$p.full" "$T/$p.$k.rest" | head -n 5
      fail=1; break
    fi
    load_sd=$T/save/$p.$k.l
    mkdir -p "$load_sd"
    sh tools/run-guest.sh "$img" 30 "$G" "$@" --save-dir "$load_sd" ${wav:+--audio-out "$T/$p.$k.wav"} --state-load "$st" >"$T/$p.$k.load" 2>&1
    rc=$?
    sound=ok
    if [ -n "$wav" ] && ! python3 -c "
import sys
a=open(sys.argv[1],'rb').read()[44:]; b=open(sys.argv[2],'rb').read()[44:]
sys.exit(0 if 0 < len(b) <= len(a) and a[len(a)-len(b):] == b else 1)" "$T/$p.full.wav" "$T/$p.$k.wav" 2>/dev/null; then
      sound=differs
    fi
    { after "$T/$p.$k.save" '^guest: enter ' | upto - '^guest: STATE saved'; after "$T/$p.$k.load" '^guest: STATE loaded'; } >"$T/$p.$k.split"
    if [ "$rc" -ne "$want" ] || ! cmp -s "$T/$p.body" "$T/$p.$k.split"; then
      echo "FAIL: $p split at frame $k (load exit $rc):"
      diff "$T/$p.body" "$T/$p.$k.split" | head -n 10
      grep -a '^guest: STOP\|^guest: FAIL' "$T/$p.$k.load"
      fail=1
    elif [ "$sound" != ok ]; then
      echo "FAIL: $p split at frame $k: the loaded run's sound is not the end of the uninterrupted run's"
      fail=1
    elif ! diff -r "$full_sd" "$load_sd" >/dev/null 2>&1; then
      echo "FAIL: $p split at frame $k: the loaded run's save directory differs"
      diff -r "$full_sd" "$load_sd" | head -n 5
      fail=1
    else
      splits=$((splits + 1)); mine=$((mine + 1))
    fi
    if [ "$k" -lt 12 ]; then k=$((k + 1)); else k=$((k + STEP)); fi
  done
  [ "$mine" -gt 0 ] || { echo "FAIL: $p gave no split (first save: $(grep -a '^guest: STATE' "$T/$p.1.save"))"; fail=1; }
done
if [ "$fail" -eq 0 ]; then echo "STATE-SERVICES: PASS $splits splits"; else echo "STATE-SERVICES: FAIL"; exit 1; fi
