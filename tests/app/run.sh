#!/bin/sh
# tests/app: the app's host tests of app/jni/resample.h, chord.h, counter.h, ontime.h, record.h
# and private_dir.h (with end_log.h). Run by tests/run.sh, or alone: sh tests/app/run.sh.
. "$(dirname "$0")/../lib.sh"

mkdir -p "$FIX/app"

# The app's audio resampler, 32728 -> 48000 Hz (tests/app/t_resample.cpp over app/jni/resample.h):
# refused rates, equal rates, every frame against linear interpolation at its exact position,
# a stream cut into calls equal to one call, exact rate over 10 s, a 1000 Hz tone kept at 1000 Hz.
set +e
timeout -s KILL 60 "$BUILD/app/t_resample" >"$FIX/app/t_resample.txt" 2>&1; trs=$?
set -e
if [ "$trs" -eq 0 ] && [ "$(tail -n 1 "$FIX/app/t_resample.txt")" = "PASS resample" ]; then
  echo "ok:   the app's audio resampler: rates, identity, values, chunks, exact rate, frequency (t_resample)"
else
  echo "FAIL: t_resample (exit $trs):"; sed 's/^/      /' "$FIX/app/t_resample.txt"; fail=1
fi

# The stick clicks' chords (tests/app/t_chord.cpp over app/jni/chord.h).
set +e
timeout -s KILL 60 "$BUILD/app/t_chord" >"$FIX/app/t_chord.txt" 2>&1; tch=$?
set -e
if [ "$tch" -eq 0 ] && [ "$(tail -n 1 "$FIX/app/t_chord.txt")" = "PASS chord" ]; then
  echo "ok:   the stick clicks: L3 alone a mark and R3 alone the counter at their release, L3+R3 a save and SELECT+L3+R3 a load at the press that completes the chord, once while held, a new edge again, SELECT kept from the game while a load's chord holds it, focus loss releases both clicks with no action (t_chord)"
else
  echo "FAIL: t_chord (exit $tch):"; sed 's/^/      /' "$FIX/app/t_chord.txt"; fail=1
fi

# R3's counter on a synthetic display clock (tests/app/t_counter.cpp over app/jni/counter.h).
set +e
timeout -s KILL 60 "$BUILD/app/t_counter" >"$FIX/app/t_counter.txt" 2>&1; tco=$?
set -e
if [ "$tco" -eq 0 ] && [ "$(tail -n 1 "$FIX/app/t_counter.txt")" = "PASS counter" ]; then
  echo "ok:   R3's counter on a synthetic 60 Hz display clock: 30, 60 and 24 new pictures a second, nothing before the first whole second, 0 in a stall, a late present time not counted; its digits in the bar above the top image (t_counter)"
else
  echo "FAIL: t_counter (exit $tco):"; sed 's/^/      /' "$FIX/app/t_counter.txt"; fail=1
fi

# The on-time count (tests/app/t_ontime.cpp over app/jni/ontime.h).
set +e
timeout -s KILL 60 "$BUILD/app/t_ontime" >"$FIX/app/t_ontime.txt" 2>&1; tot=$?
set -e
if [ "$tot" -eq 0 ] && [ "$(tail -n 1 "$FIX/app/t_ontime.txt")" = "PASS ontime" ]; then
  echo "ok:   the on-time count: a picture on time when its refreshes equal its guest VBlanks, late (and by 2+) or early otherwise, a game gap of 4+ VBlanks a load pause left out of the share; on a synthetic 30 fps stretch and every late cause (t_ontime)"
else
  echo "FAIL: t_ontime (exit $tot):"; sed 's/^/      /' "$FIX/app/t_ontime.txt"; fail=1
fi

# The recording's files (tests/app/t_record.cpp over app/jni/record.h).
set +e
timeout -s KILL 60 "$BUILD/app/t_record" "$FIX" >"$FIX/app/t_record.txt" 2>&1; trc=$?
set -e
if [ "$trc" -eq 0 ] && [ "$(tail -n 1 "$FIX/app/t_record.txt")" = "PASS record" ]; then
  echo "ok:   the recording's files: named by the start time, the save copied (0600/0700, any depth, a symlink left out), a tree deleted without following a link, the newest kept and other names left alone (t_record)"
else
  echo "FAIL: t_record (exit $trc):"; sed 's/^/      /' "$FIX/app/t_record.txt"; fail=1
fi

# The app's private directories and end logs (tests/app/t_private_dir.cpp over app/jni/private_dir.h
# and app/jni/end_log.h).
set +e
timeout -s KILL 60 "$BUILD/app/t_private_dir" "$FIX" >"$FIX/app/t_private_dir.txt" 2>&1; tpd=$?
set -e
if [ "$tpd" -eq 0 ] && [ "$(tail -n 1 "$FIX/app/t_private_dir.txt")" = "PASS private_dir" ]; then
  echo "ok:   the app's private directories: made 0700, six wider modes repaired to 0700, a symlink / dangling link / file / foreign uid / missing parent refused (t_private_dir); the end log's name and ordering, the guest log's last 64 KiB and the END line, a second log in a second past a planted symlink, the ten newest kept (a clock set back too), a failed write removed, a cut guest log ended, a directory with a log's name not pruned, a symlinked or missing logs folder refused"
else
  echo "FAIL: t_private_dir (exit $tpd):"; sed 's/^/      /' "$FIX/app/t_private_dir.txt"; fail=1
fi

area_done app
