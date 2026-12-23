#!/bin/sh
# tests/boundary: the boundary between the app and the guest (runtime/shared), both sides as host processes.
# Run by tests/run.sh, or alone: sh tests/boundary/run.sh
. "$(dirname "$0")/../lib.sh"

# --- the boundary's protocol, both sides in two host processes -------------------------------
# (tests/boundary/t_boundary.cpp, killed after 120 s: a lost wake-up costs 2 s a frame): 2000
# frames bound to their numbers, no wait timed out, the stop
# and the guest's end wake the waiter, the guest sees a dead app, other layouts are refused; a
# record built in its slot or in the buffer publishes the same bytes, and is unseen before.
mkdir -p "$FIX/boundary"
set +e
timeout -s KILL 120 "$BUILD/boundary/t_boundary" "$FIX/boundary" >"$FIX/boundary/t_boundary.txt" 2>&1; tbc=$?
set -e
if [ "$tbc" -eq 0 ] && [ "$(tail -n 1 "$FIX/boundary/t_boundary.txt")" = "PASS boundary" ]; then
  echo "ok:   the boundary's protocol holds between two processes, records built in their slots too (t_boundary)"
else
  echo "FAIL: t_boundary (exit $tbc):"; sed 's/^/      /' "$FIX/boundary/t_boundary.txt" | tail -n 8; fail=1
fi
# Forced: the guest's last publish and its stop between next()'s two loads
# (tests/boundary/t_boundary_order.cpp) must not lose the last frame.
set +e
timeout -s KILL 60 "$BUILD/boundary/t_boundary_order" "$FIX/boundary" >"$FIX/boundary/t_boundary_order.txt" 2>&1; tbo=$?
set -e
if [ "$tbo" -eq 0 ] && [ "$(tail -n 1 "$FIX/boundary/t_boundary_order.txt")" = "PASS boundary_order" ]; then
  echo "ok:   a publish and a stop between the reader's two loads lose no frame (t_boundary_order)"
else
  echo "FAIL: t_boundary_order (exit $tbo):"; sed 's/^/      /' "$FIX/boundary/t_boundary_order.txt"; fail=1
fi

# --- the boundary's input block ----------------------------------------------------------------
# (tests/boundary/t_input.cpp): its layout, no torn sample under a concurrent writer process
# (2,000,000 samples), and a reader that never waits for a writer stopped mid-write; the
# app_event word (its place, a new word per event, the count's wrap).
set +e
timeout -s KILL 60 "$BUILD/boundary/t_input" "$FIX/boundary" >"$FIX/boundary/t_input.txt" 2>&1; tin=$?
set -e
if [ "$tin" -eq 0 ] && [ "$(tail -n 1 "$FIX/boundary/t_input.txt")" = "PASS input" ]; then
  echo "ok:   the boundary's input block: layout, no torn sample, no wait, the latch, the stick, the app's system event, the angles and the gravity with the sample (t_input)"
else
  echo "FAIL: t_input (exit $tin):"; sed 's/^/      /' "$FIX/boundary/t_input.txt"; fail=1
fi

# --- the boundary's audio ring -----------------------------------------------------------------
# (tests/boundary/t_audio.cpp): its layout, 20,000 frames through the 32-entry ring with no torn
# or lost frame and never more than the high-water mark unread, the guest's wait at the mark,
# the stop request waking it, a stalled consumer (one counted timeout, then counted drops), a
# dead consumer, a broken index.
set +e
timeout -s KILL 60 "$BUILD/boundary/t_audio" "$FIX/boundary" >"$FIX/boundary/t_audio.txt" 2>&1; tau=$?
set -e
if [ "$tau" -eq 0 ] && [ "$(tail -n 1 "$FIX/boundary/t_audio.txt")" = "PASS audio" ]; then
  echo "ok:   the boundary's audio ring: layout, wrap, high-water wait, stop, stall, gone, bad index (t_audio)"
else
  echo "FAIL: t_audio (exit $tau):"; sed 's/^/      /' "$FIX/boundary/t_audio.txt"; fail=1
fi

# --- create() on a path an earlier run still holds --------------------------------------------
# (tests/boundary/t_create.cpp): the second create fails by the lock and the first mapping stays
# whole (the old O_TRUNC at open shrank the file under it: SIGBUS, exit 135); once released, the
# path is created afresh from a zeroed control page.
set +e
timeout -s KILL 60 "$BUILD/boundary/t_create" "$FIX/boundary" >"$FIX/boundary/t_create.txt" 2>&1; tcr=$?
set -e
if [ "$tcr" -eq 0 ] && [ "$(tail -n 1 "$FIX/boundary/t_create.txt")" = "PASS create" ]; then
  echo "ok:   a second create on a held boundary file fails by the lock and leaves the first mapping whole; a create after the app died beside its still running guest replaces the file, the guest's mapping whole and its app gone (t_create)"
else
  echo "FAIL: t_create (exit $tcr):"; sed 's/^/      /' "$FIX/boundary/t_create.txt"; fail=1
fi
# Two creates racing (tests/boundary/t_create_race.cpp): a create that locked a file no longer at
# the path fails; one at another's rename fails by the old file's lock; a left .new is not reused
# with its bytes; 4 processes at once, 200 times, exactly one passes.
set +e
timeout -s KILL 60 "$BUILD/boundary/t_create_race" "$FIX/boundary" >"$FIX/boundary/t_create_race.txt" 2>&1; tcrr=$?
set -e
if [ "$tcrr" -eq 0 ] && [ "$(tail -n 1 "$FIX/boundary/t_create_race.txt")" = "PASS create_race" ]; then
  echo "ok:   two creates racing on one boundary path never both pass; a left .new starts zeroed (t_create_race)"
else
  echo "FAIL: t_create_race (exit $tcrr):"; sed 's/^/      /' "$FIX/boundary/t_create_race.txt"; fail=1
fi

# --- the savestate words (layout version 8) ---------------------------------------------------
# (tests/boundary/t_state.cpp): a file made for a loaded state's frame takes only a guest that
# starts there, frames go on from it; the guest's ask for the renderer's part reaches the app as
# kAsk once it has read every frame before the state's, and the answer (written, not written)
# reaches the guest; the app's request and the guest's answer keep their count; the stop ends an
# open ask.
set +e
timeout -s KILL 60 "$BUILD/boundary/t_state" "$FIX/boundary" >"$FIX/boundary/t_state.txt" 2>&1; tst=$?
set -e
if [ "$tst" -eq 0 ] && [ "$(tail -n 1 "$FIX/boundary/t_state.txt")" = "PASS state" ]; then
  echo "ok:   the boundary's savestate words: first frame, the renderer ask and answer, the request, the stop (t_state)"
else
  echo "FAIL: t_state (exit $tst):"; sed 's/^/      /' "$FIX/boundary/t_state.txt"; fail=1
fi

area_done boundary
