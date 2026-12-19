#!/bin/sh
# tests/app: the app's host tests of app/jni/resample.h, app/jni/chord.h and app/jni/counter.h.
# Run by tests/run.sh, or alone: sh tests/app/run.sh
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

area_done app
