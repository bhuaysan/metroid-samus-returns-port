#!/bin/sh
# tests/app: the app's host tests of app/jni/resample.h, audio.cpp (audio.h, cbtime.h), chord.h,
# counter.h, ontime.h, record.h, private_dir.h (with end_log.h), menu.h (with png_store.h),
# shader_prep.h, shader_link.h (with preload_keys.h), motion_core.h, app.cpp (app_core.h,
# ledger.h, queue_phase.h, input_core.cpp, app_android.cpp, input.cpp, motion.cpp), the Android
# shell's Java parts, its source checks and scripts, app/linux/text.h and the APK build (app/build.sh).
# Run by tests/run.sh, or alone: sh tests/app/run.sh.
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

# The app's audio sink on the host (tests/app/t_audio_sink.cpp over app/jni/audio.cpp with the
# AAudio stand-in, tests/app/fake.h): one process per case, each with its own boundary file.
AS=$FIX/app/audio-sink; rm -rf "$AS"; mkdir -p "$AS"
nas=0; bas=""
for c in play open-fails reopen error-in-reopen second-run late-error late-error-reused stop-in-reopen pause reopen-reused pause-next-run reopen-fails fade empty-resume callback-times stretch-full stretch-slow stretch-off stretch-recover stretch-stop stretch-limit stretch-window; do
  set +e
  timeout -s KILL 60 "$BUILD/app/t_audio_sink" "$c" "$AS" >"$AS/$c.txt" 2>&1; ras=$?
  set -e
  if [ "$ras" -eq 0 ] && [ "$(tail -n 1 "$AS/$c.txt")" = "PASS $c" ]; then
    nas=$((nas + 1))
  else
    bas="$bas $c"
  fi
done
if [ -z "$bas" ]; then
  echo "ok:   the app's audio sink: play, a failed open, a reopen after an error, an error during the reopen, a second run, a late error of the last run (also at a reused address), stop() during a reopen, a pause, a reopen at the old address, a pause left by the last run, a failed reopen, fades at every start, pause and underrun, every callback's time counted as p50, p95 and max, a slow guest's sound stretched at its pitch without gaps and left alone at full speed ($nas cases, t_audio_sink)"
else
  echo "FAIL: t_audio_sink:$bas"; for c in $bas; do sed 's/^/      /' "$AS/$c.txt" | tail -n 8; done; fail=1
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

# The in-game menu without the run (tests/app/t_menu.cpp over app/jni/menu.h and png_store.h,
# with app/linux/text.cpp and runtime/guest/title.cpp).
MNU=$FIX/app/menu
rm -rf "$MNU"; mkdir -p "$MNU"
set +e
timeout -s KILL 60 "$BUILD/app/t_menu" "$MNU" >"$FIX/app/t_menu.txt" 2>&1; tmn=$?
set -e
if [ "$tmn" -eq 0 ] && [ "$(tail -n 1 "$FIX/app/t_menu.txt")" = "PASS menu" ]; then
  echo "ok:   the in-game menu: the list wraps, A on Resume, B and the menu key close it, the slot chosen on either savestate entry, each setting told and kept in its range, the game language offered for this title's EUR row as title.cpp has it, Quit game only at the second A, the settings file read back with bad lines left out, every line within the RG DS Plus's 40 columns, the chosen row and the top's bars painted, the screenshot's PNG read back block by block (t_menu)"
else
  echo "FAIL: t_menu (exit $tmn):"; sed 's/^/      /' "$FIX/app/t_menu.txt"; fail=1
fi

# Aiming by motion's pure half (tests/app/t_motion.cpp over app/jni/motion_core.cpp):
# trapezoid integration on event timestamps, bias and re-acquisition, gaps, wrapping, options and
# gravity on synthetic streams.
set +e
timeout -s KILL 60 "$BUILD/app/t_motion" >"$FIX/app/t_motion.txt" 2>&1; tmo=$?
set -e
if [ "$tmo" -eq 0 ] && [ "$(tail -n 1 "$FIX/app/t_motion.txt")" = "PASS motion" ]; then
  echo "ok:   aiming by motion: 90 degrees about each axis within 2^-16 degree on jittered timestamps (yaw +Z, pitch +X, roll +Y), a biased noisy device at rest drifting under 0.5 degree in 60 s, a slow turn in the first still window refused or replaced by the windows at rest (never locked), a gap over 50 ms not integrated, the fraction carried, the wrap, sensitivity, inversion, enable; a linear ramp of rate exact (the trapezoid), a slow yaw after the bias's estimate a turn, not bias; an offset step after 150 s at rest re-estimated within 60 s, a slow turn broken by short holds and disagreeing slow pans never made a bias; the gravity none before an event, 1 g as 512 in the sensor's own axes, low-passed with tau 50 ms on the events' times, a reanchor taking the next event as is, clamped, none with enable off (t_motion)"
else
  echo "FAIL: t_motion (exit $tmo):"; sed 's/^/      /' "$FIX/app/t_motion.txt"; fail=1
fi

# Plain text on a panel (tests/app/t_linux_text.cpp over app/linux/text.cpp): the 5x7 font,
# normalisation, wrapping and drawing.
set +e
timeout -s KILL 60 "$BUILD/app/t_linux_text" >"$FIX/app/t_linux_text.txt" 2>&1; tlt=$?
set -e
if [ "$tlt" -eq 0 ] && [ "$(tail -n 1 "$FIX/app/t_linux_text.txt")" = "PASS linux_text" ]; then
  echo "ok:   plain text on a panel: its own 5x7 font (95 printable glyphs, each its own, '?' for any other byte), a player's text normalised (UTF-8 as one '?'), wrapped at spaces with long words cut, drawn at its scale and margin, an overflow ending in ... (t_linux_text)"
else
  echo "FAIL: t_linux_text (exit $tlt):"; sed 's/^/      /' "$FIX/app/t_linux_text.txt"; fail=1
fi

# The Linux shell's panels, clock, sound, input, command line, links and core on the host.
if sh tests/app/check-banana.sh "$BUILD/app/msr-import" "$FIX/banana" >"$FIX/banana.txt" 2>&1; then
  grep '^ok:' "$FIX/banana.txt"
else
  echo "FAIL: tests/app/check-banana.sh:"; grep -v '^ok:' "$FIX/banana.txt" | sed 's/^/      /' | tail -n 12; fail=1
fi
# The Linux arm64 build script with a stand-in podman (no image or container here).
if sh tests/app/check-linux-build.sh "$FIX/linux-build" >"$FIX/linux-build.txt" 2>&1; then
  grep '^ok:' "$FIX/linux-build.txt"
else
  echo "FAIL: tests/app/check-linux-build.sh:"; grep -v '^ok:' "$FIX/linux-build.txt" | sed 's/^/      /' | tail -n 20; fail=1
fi
set +e
timeout -s KILL 60 "$BUILD/app/t_linux_kms" >"$FIX/t_linux_kms.txt" 2>&1; tlk=$?
timeout -s KILL 60 "$BUILD/app/t_linux_cli" >"$FIX/t_linux_cli.txt" 2>&1; tlc=$?
mkdir -p "$FIX/linux-prelink"
timeout -s KILL 60 "$BUILD/app/t_linux_prelink" "$FIX/linux-prelink" >"$FIX/t_linux_prelink.txt" 2>&1; tlpl=$?
timeout -s KILL 60 "$BUILD/app/t_linux_evdev" >"$FIX/t_linux_evdev.txt" 2>&1; tle=$?
timeout -s KILL 60 "$BUILD/app/t_linux_evdev_edges" >"$FIX/t_linux_evdev_edges.txt" 2>&1; tlee=$?
timeout -s KILL 60 "$BUILD/app/t_linux_clock" >"$FIX/t_linux_clock.txt" 2>&1; tlx=$?
mkdir -p "$FIX/linux-audio"
timeout -s KILL 60 "$BUILD/app/t_linux_audio" "$FIX/linux-audio" >"$FIX/t_linux_audio.txt" 2>&1; tla=$?
mkdir -p "$FIX/linux-core"
timeout -s KILL 60 "$BUILD/app/t_linux_core" "$FIX/linux-core" "$BUILD/app/fake_guest" >"$FIX/t_linux_core.txt" 2>&1; tlr=$?
mkdir -p "$FIX/linux-core-pair"
timeout -s KILL 60 "$BUILD/app/t_linux_core" "$FIX/linux-core-pair" "$BUILD/app/fake_guest" 2 1 3900000 6 >"$FIX/t_linux_core_pair.txt" 2>&1; tlp=$?
mkdir -p "$FIX/linux-core-pace3"
timeout -s KILL 60 "$BUILD/app/t_linux_core" "$FIX/linux-core-pace3" "$BUILD/app/fake_guest" 2 1 3900000 6 3 >"$FIX/t_linux_core_pace3.txt" 2>&1; tl3=$?
mkdir -p "$FIX/linux-core-limited"
timeout -s KILL 60 "$BUILD/app/t_linux_core" "$FIX/linux-core-limited" "$BUILD/app/fake_guest" limited >"$FIX/t_linux_core_limited.txt" 2>&1; tll=$?
mkdir -p "$FIX/linux-core-unbounded"
timeout -s KILL 60 "$BUILD/app/t_linux_core" "$FIX/linux-core-unbounded" "$BUILD/app/fake_guest" unbounded >"$FIX/t_linux_core_unbounded.txt" 2>&1; tlu=$?
set -e
if [ "$tlk" -eq 0 ] && [ "$(tail -n 1 "$FIX/t_linux_kms.txt")" = "PASS linux_kms" ]; then
  echo "ok:   the Linux shell's panels: connector, mode and CRTC choice, refusals by name, mode set and page flips, held buffers returned, a stalled flip, a refused mode set, release and the flip thread (t_linux_kms)"
else
  echo "FAIL: t_linux_kms (exit $tlk):"; sed 's/^/      /' "$FIX/t_linux_kms.txt" | tail -n 12; fail=1
fi
if [ "$tle" -eq 0 ] && [ "$(tail -n 1 "$FIX/t_linux_evdev.txt")" = "PASS linux_evdev" ]; then
  echo "ok:   the Linux shell's input over fake evdev devices: device roles, buttons and hat, SYN_REPORT packets, split records, stick and L3/R3, touch and off-image, lid as SLEEP, home hold, SYN_DROPPED and devices gone (t_linux_evdev)"
else
  echo "FAIL: t_linux_evdev (exit $tle):"; sed 's/^/      /' "$FIX/t_linux_evdev.txt" | grep -v '^      log: ' | tail -n 12; fail=1
fi
if [ "$tlee" -eq 0 ] && [ "$(tail -n 1 "$FIX/t_linux_evdev_edges.txt")" = "PASS linux_evdev_edges" ]; then
  echo "ok:   the Linux shell's input edges: one-packet load chord, touchscreen last pixel, lid open, hat release, re-touch (t_linux_evdev_edges)"
else
  echo "FAIL: t_linux_evdev_edges (exit $tlee):"; sed 's/^/      /' "$FIX/t_linux_evdev_edges.txt" | grep -v '^      log: ' | tail -n 12; fail=1
fi
if [ "$tlx" -eq 0 ] && [ "$(tail -n 1 "$FIX/t_linux_clock.txt")" = "PASS linux_clock" ]; then
  echo "ok:   the Linux shell's display clock on a fake DRM device: present times from flip events, frame and blanking timing, held flips, late/2+/early counting and pause, non-CLOCK_MONOTONIC refused (t_linux_clock)"
else
  echo "FAIL: t_linux_clock (exit $tlx):"; sed 's/^/      /' "$FIX/t_linux_clock.txt" | tail -n 12; fail=1
fi
if [ "$tla" -eq 0 ] && [ "$(tail -n 1 "$FIX/t_linux_audio.txt")" = "PASS linux_audio" ]; then
  echo "ok:   the Linux shell's sound over a fake ALSA PCM: DSP-rate pacing, fade-in/out, underruns and xruns, dead device, pause/resume, startup silence, buffer and period edges, a slow guest's sound stretched at its pitch without gaps and left alone at full speed (t_linux_audio)"
else
  echo "FAIL: t_linux_audio (exit $tla):"; sed 's/^/      /' "$FIX/t_linux_audio.txt" | tail -n 12; fail=1
fi
if [ "$tlr" -eq 0 ] && [ "$(tail -n 1 "$FIX/t_linux_core.txt")" = "PASS linux_core" ]; then
  echo "ok:   the app core on the Linux platform over a fake DRM device: MEASURE pictures on the flip grid, queue timing, pacing, preload, the native and flip cases (t_linux_core)"
else
  echo "FAIL: t_linux_core (exit $tlr):"; sed 's/^/      /' "$FIX/t_linux_core.txt" | grep -v '^      log: ' | tail -n 12; fail=1
fi
if [ "$tlp" -eq 0 ] && [ "$(tail -n 1 "$FIX/t_linux_core_pair.txt")" = "PASS linux_core" ]; then
  echo "ok:   the app core on the Linux platform at native 2 with the panels out of step and held flips together (t_linux_core 2 1 3900000 6)"
else
  echo "FAIL: t_linux_core 2 1 3900000 6 (exit $tlp):"; sed 's/^/      /' "$FIX/t_linux_core_pair.txt" | grep -v '^      log: ' | tail -n 12; fail=1
fi
if [ "$tl3" -eq 0 ] && [ "$(tail -n 1 "$FIX/t_linux_core_pace3.txt")" = "PASS linux_core" ]; then
  echo "ok:   the app core's queueing by guest VBlanks with held flips: pictures three VBlanks apart go three refreshes apart on time, a load pause counted apart (t_linux_core 2 1 3900000 6 3)"
else
  echo "FAIL: t_linux_core 2 1 3900000 6 3 (exit $tl3):"; sed 's/^/      /' "$FIX/t_linux_core_pace3.txt" | grep -v '^      log: ' | tail -n 12; fail=1
fi
if [ "$tll" -eq 0 ] && [ "$(tail -n 1 "$FIX/t_linux_core_limited.txt")" = "PASS linux_core" ]; then
  echo "ok:   limiting preload to recent pairs keeps older keys on disk (t_linux_core limited)"
else
  echo "FAIL: t_linux_core limited (exit $tll)"
  tail -n 12 "$FIX/t_linux_core_limited.txt"
  fail=1
fi
if [ "$tlu" -eq 0 ] && [ "$(tail -n 1 "$FIX/t_linux_core_unbounded.txt")" = "PASS linux_core" ]; then
  echo "ok:   a preload with a reserve of 0 asks no room, logs no reserve and loads every listed pair (t_linux_core unbounded)"
else
  echo "FAIL: t_linux_core unbounded (exit $tlu):"; sed 's/^/      /' "$FIX/t_linux_core_unbounded.txt" | grep -v '^      log: ' | tail -n 12; fail=1
fi
if [ "$tlc" -eq 0 ] && [ "$(tail -n 1 "$FIX/t_linux_cli.txt")" = "PASS linux_cli" ]; then
  echo "ok:   the Linux shell's command line: every option, default and refusal; a player's run start with sound, no gyro, the absolute RomFS seam and an in-files RomFS name (t_linux_cli)"
else
  echo "FAIL: t_linux_cli (exit $tlc):"; sed 's/^/      /' "$FIX/t_linux_cli.txt" | tail -n 12; fail=1
fi
if [ "$tlpl" -eq 0 ] && [ "$(tail -n 1 "$FIX/t_linux_prelink.txt")" = "PASS linux_prelink" ]; then
  echo "ok:   the Linux shell's first-start links without a device: RomFS spec, build identity hash, panel progress and outcome text (t_linux_prelink)"
else
  echo "FAIL: t_linux_prelink (exit $tlpl):"; sed 's/^/      /' "$FIX/t_linux_prelink.txt" | tail -n 12; fail=1
fi

# The touch mapping and circle pad (tests/app/t_touch.cpp over app/jni/input.h and app/jni/blit.h).
set +e
timeout -s KILL 60 "$BUILD/app/t_touch" >"$FIX/app/t_touch.txt" 2>&1; ttu=$?
set -e
if [ "$ttu" -eq 0 ] && [ "$(tail -n 1 "$FIX/app/t_touch.txt")" = "PASS touch" ]; then
  echo "ok:   the touch mapping and circle pad: every surface point of the bottom panel at 2.0x maps to its bottom-screen pixel, off-image and non-finite points and a zero-size image take no touch, other placements match the exact per-axis oracle at random points and every pixel edge; the stick is clamped by length to radius 156, keeps per-axis rounding inside the rim, and centres the dead zone and non-finite input (t_touch)"
else
  echo "FAIL: t_touch (exit $ttu):"; sed 's/^/      /' "$FIX/app/t_touch.txt"; fail=1
fi

# The first start's link pool and stamp without the run (tests/app/t_shader_prep.cpp over
# app/jni/shader_prep.h), in a scratch directory.
SP=$FIX/app/shader-prep; rm -rf "$SP"; mkdir -p "$SP"
set +e
timeout -s KILL 60 "$BUILD/app/t_shader_prep" "$SP" >"$FIX/app/t_shader_prep.txt" 2>&1; tsp=$?
set -e
if [ "$tsp" -eq 0 ] && [ "$(tail -n 1 "$FIX/app/t_shader_prep.txt")" = "PASS shader_prep" ]; then
  echo "ok:   the links before play: the stamp names versionCode, GL_RENDERER and GL_VERSION (any change relinks, a match makes no list and shows no screen), written only for a whole list whose every program linked (undecoded materials, a failed link, a stop, no driver or no list: none); four threads take each job once, job 0 first, a late stop for an older prepare does not stop the next one (t_shader_prep)"
else
  echo "FAIL: t_shader_prep (exit $tsp):"; sed 's/^/      /' "$FIX/app/t_shader_prep.txt"; fail=1
fi

# The links before play without Android (app/jni/shader_link.cpp): compiled on the host with
# only the core's include paths, no Android header.
if sh tests/app/check-core-portable.sh "$FIX/app-shader-link-portable" app/jni/shader_link.cpp >"$FIX/app-shader-link-portable.txt" 2>&1 &&
   grep -q '^CORE PORTABLE CHECK: PASS' "$FIX/app-shader-link-portable.txt"; then
  echo "ok:   the links before play without Android: shader_link.cpp compiles on the host with only the core's include paths, no Android header"
else
  echo "FAIL: the links before play without Android:"; sed 's/^/      /' "$FIX/app-shader-link-portable.txt"; fail=1
fi

# The links before play on a stand-in EGL (tests/app/t_shader_link.cpp over app/jni/shader_link.cpp,
# preload_keys.h and the real program list over a synthetic RomFS).
SHL=$FIX/app/shader-link; rm -rf "$SHL"; mkdir -p "$SHL"
set +e
timeout -s KILL 60 "$BUILD/app/t_shader_link" "$SHL" >"$FIX/app/t_shader_link.txt" 2>&1; tshl=$?
set -e
if [ "$tshl" -eq 0 ] && [ "$(tail -n 1 "$FIX/app/t_shader_link.txt")" = "PASS shader_link" ]; then
  echo "ok:   the links before play on a stand-in EGL: pbuffer and surfaceless contexts, every context and surface destroyed; stamp only for a whole list that all linked; key-file contents; an absent or stale seen table makes every instanced pair; refused RomFS specs; preload_keys read, write and room (t_shader_link)"
else
  echo "FAIL: t_shader_link (exit $tshl):"; sed 's/^/      /' "$FIX/app/t_shader_link.txt"; fail=1
fi

# The app's portable run core without Android (app/jni/app.cpp): compiled on the host with only
# the core's include paths, no Android header.
if sh tests/app/check-core-portable.sh "$FIX/app-core-portable" app/jni/app.cpp >"$FIX/app-core-portable.txt" 2>&1 &&
   grep -q '^CORE PORTABLE CHECK: PASS' "$FIX/app-core-portable.txt"; then
  echo "ok:   the run core without Android: app.cpp compiles on the host with only the core's include paths, no Android header"
else
  echo "FAIL: the run core without Android:"; sed 's/^/      /' "$FIX/app-core-portable.txt"; fail=1
fi

# The app's run seam on the host (tests/app/t_app.cpp over app/jni/app.cpp and the other app files
# with the stand-ins in tests/app/fake_*, tests/app/fake_guest.cpp): one process per case.
TA=$FIX/app/t-app; rm -rf "$TA"; mkdir -p "$TA"
TA_CASES="normal lever exit session-fails session-fault spawn-fails spawn-fault boundary-fails quiet quiet-stubborn slow restart activity-end pause pause-changed pause-quiet pause-stop pause-early takeover takeover-paused stop-in-startup no-surfaceless gles-lacking window-config-pick window-config-run window-config-rgba window-config-none window-config-first timer-fails present-newest present-cap present-all skip-rules skip-low skip-high skip-1 skip-2 skip-3 present-changed present-changed-behind present-interpolate present-reloads wake-audio wake-ring wake-held wake-held-late wake-held-lazy wake-held-screen wake-nice wake-nice-values place-nice place-cores place-both place-order place-mask ship-layout defaults panel-layout native-layout native-twice native-first-small native-small native-off gyro gyro-none gyro-options gyro-bounds gyro-stop-busy gyro-race touch-lift touch-placed touch-placed-panel touch-scaled end-text guest-stop end-log-text stop-frame language left-out pica-stop-frame end-log-refused end-log-file record record-prune record-scripted record-nolink save-repair save-symlink shader-repair shader-symlink state-save state-load state-refused state-renderer state-start state-start-bad state-load-busy state-load-input state-stale-chord state-load-exit3 state-load-bad-renderer state-load-after-stop state-load-after-end-none mark focus-lost counter counter-measure counter-scripted counter-restart counter-forced measure-present measure-pictures measure-display present-queue present-queue-run present-queue-early present-queue-late present-queue-no-timing present-queue-interval0 present-queue-vsync present-queue-vsync-resume present-queue-vsync-none present-queue-vsync-stops measure-gpu-margin measure-gpu-margin-1x measure-gpu-done late-cause measure-compositor measure-compositor-gpu measure-compositor-display measure-compositor-off queue-phase measure-phase measure-phase-off egl-ext-order refused-extra resume-unpaused measure-ontime measure-late measure-refresh late-unmeasured measure-partial shared-save imported import-stop"
TA_CASES=$(printf '%s\n' $TA_CASES | awk '!seen[$0]++' | tr '\n' ' ')
nat=0; bat=""
for c in $TA_CASES; do
  sh tests/app/run-case.sh "$c" "$TA"
  rac=$(cat "$TA/$c.rc" 2>/dev/null || echo 99)
  if [ "$rac" -eq 0 ] && [ "$(tail -n 1 "$TA/$c.txt" 2>/dev/null)" = "PASS $c" ]; then
    nat=$((nat + 1))
  else
    bat="$bat $c"
  fi
done
# The player-mode build of the same seam: left-out and pica-stop-frame play on END ok.
TAP=$FIX/app/t-app-player; rm -rf "$TAP"; mkdir -p "$TAP"
for c in left-out pica-stop-frame; do
  set +e
  timeout -s KILL 60 "$BUILD/app/t_app_player" "$c" "$TAP" "$BUILD/app/fake_guest" >"$TAP/$c.txt" 2>&1; rap=$?
  set -e
  if [ "$rap" -eq 0 ] && [ "$(tail -n 1 "$TAP/$c.txt")" = "PASS $c" ]; then
    nat=$((nat + 1))
  else
    bat="$bat player-$c"
  fi
done
if [ -z "$bat" ]; then
  echo "ok:   the app's run core on the host: options, EGL config/context and surfaces, boundary, audio, guest command line, replay loop, skip rules, presents and blit placement, display clock (queue, GPU timer, causes, WINDOW/MEASURE/LATE/phase), wake and scheduling, pause/resume/takeover, counter, end line and end logs; the recordings (save copy, play.input, guest.log with its link, pruning, scripted runs unrecorded), savestates (chords, menu slots, states/quick, load restarting the guest, boundary and session, refusals, --es state), the in-game menu and end line; the player build (MSR_PLAYER_MODE) leaves out a draw STOP ($nat cases, t_app/t_app_player)"
else
  echo "FAIL: t_app:$bat"; for c in $bat; do f="$TA/${c#player-}.txt"; [ "${c#player-}" = "$c" ] || f="$TAP/${c#player-}.txt"; sed 's/^/      /' "$f" 2>/dev/null | tail -n 12; done; fail=1
fi

# The app's blit on the host's GLES 3.2 (tests/app/g_blit.cpp over app/jni/blit.h).
set +e
timeout -s KILL 60 "$BUILD/app/g_blit" >"$FIX/app/g_blit.txt" 2>&1; tgb=$?
set -e
if [ "$tgb" -eq 0 ] && [ "$(tail -n 1 "$FIX/app/g_blit.txt")" = "PASS blit" ]; then
  echo "ok:   the app's blit on host GLES 3.2: placement on 640x480 and other surfaces, every pixel of the sharp 1.6x and 2.0x upscales, native 1:1, the fill lever, the smoothed upscale and the box-filtered 2x top including the 2.75 bound, with shaders that compile and run (g_blit)"
else
  echo "FAIL: g_blit (exit $tgb):"; sed 's/^/      /' "$FIX/app/g_blit.txt"; fail=1
fi

# The d-pad words on the host JVM (tests/app/PadTest.java over app/src/dev/msr/app/Pad.java).
JD=$FIX/app/java-pad; rm -rf "$JD"; mkdir -p "$JD"
set +e
{ javac -encoding UTF-8 -d "$JD" app/src/dev/msr/app/Pad.java tests/app/PadTest.java &&
  timeout -s KILL 60 java -cp "$JD" dev.msr.app.PadTest; } >"$JD/out.txt" 2>&1; tpad=$?
set -e
if [ "$tpad" -eq 0 ] && [ "$(tail -n 1 "$JD/out.txt")" = "PASS pad" ]; then
  echo "ok:   the d-pad hat samples, key OR, batched press/release order and focus release (PadTest)"
else
  echo "FAIL: PadTest (exit $tpad):"; sed 's/^/      /' "$JD/out.txt"; fail=1
fi

# Which run the shell starts on the host JVM (tests/app/StartTest.java over
# app/src/dev/msr/app/Start.java): synthetic with or without an imported game, imported game,
# import screen, developer image, and the refusal of synthetic with image or romfs.
JD=$FIX/app/java-start; rm -rf "$JD"; mkdir -p "$JD"
set +e
{ javac -encoding UTF-8 -d "$JD" app/src/dev/msr/app/Start.java tests/app/StartTest.java &&
  timeout -s KILL 60 java -cp "$JD" dev.msr.app.StartTest; } >"$JD/out.txt" 2>&1; tstart=$?
set -e
if [ "$tstart" -eq 0 ] && [ "$(tail -n 1 "$JD/out.txt")" = "PASS start" ]; then
  echo "ok:   the run a start asks for: synthetic whether a game is imported or not, imported game, import screen, developer image, synthetic with image or romfs refused by name (StartTest)"
else
  echo "FAIL: StartTest (exit $tstart):"; sed 's/^/      /' "$JD/out.txt"; fail=1
fi

# Volume keys on the host JVM (tests/app/VolumeTest.java over app/src/dev/msr/app/Volume.java).
JD=$FIX/app/java-volume; rm -rf "$JD"; mkdir -p "$JD"
set +e
{ javac -encoding UTF-8 -d "$JD" app/src/dev/msr/app/Volume.java tests/app/VolumeTest.java &&
  timeout -s KILL 60 java -cp "$JD" dev.msr.app.VolumeTest; } >"$JD/out.txt" 2>&1; tvol=$?
set -e
if [ "$tvol" -eq 0 ] && [ "$(tail -n 1 "$JD/out.txt")" = "PASS volume" ]; then
  echo "ok:   volume-key repeat pacing and the refused step's once-per-press panel (VolumeTest)"
else
  echo "FAIL: VolumeTest (exit $tvol):"; sed 's/^/      /' "$JD/out.txt"; fail=1
fi

# The settings on the host JVM (tests/app/SettingsTest.java over app/src/dev/msr/app/Settings.java).
JD=$FIX/app/java-settings; rm -rf "$JD"; mkdir -p "$JD"
set +e
{ javac -encoding UTF-8 -d "$JD" app/src/dev/msr/app/Settings.java tests/app/SettingsTest.java &&
  timeout -s KILL 60 java -cp "$JD" dev.msr.app.SettingsTest; } >"$JD/out.txt" 2>&1; tset=$?
set -e
if [ "$tset" -eq 0 ] && [ "$(tail -n 1 "$JD/out.txt")" = "PASS settings" ]; then
  echo "ok:   setting precedence, ranges, override handling, stamp check and title languages (SettingsTest)"
else
  echo "FAIL: SettingsTest (exit $tset):"; sed 's/^/      /' "$JD/out.txt"; fail=1
fi

# The settings screen's words on the host JVM (tests/app/SettingsTextTest.java over
# app/src/dev/msr/app/Settings.java and SettingsText.java).
JD=$FIX/app/java-settings-text; rm -rf "$JD"; mkdir -p "$JD"
set +e
{ javac -encoding UTF-8 -d "$JD" app/src/dev/msr/app/Settings.java app/src/dev/msr/app/SettingsText.java tests/app/SettingsTextTest.java &&
  timeout -s KILL 60 java -cp "$JD" dev.msr.app.SettingsTextTest; } >"$JD/out.txt" 2>&1; tstx=$?
set -e
if [ "$tstx" -eq 0 ] && [ "$(tail -n 1 "$JD/out.txt")" = "PASS settings-text" ]; then
  echo "ok:   the settings screen's words and language labels, including Dutch 8 (SettingsTextTest)"
else
  echo "FAIL: SettingsTextTest (exit $tstx):"; sed 's/^/      /' "$JD/out.txt"; fail=1
fi

# The import screen's logic on the host JVM (GameImport.java) and its words against the port's
# expected table.
GJ=$FIX/app-game-import; rm -rf "$GJ"; mkdir -p "$GJ"
if javac --release 11 -Xlint:-options -d "$GJ" app/src/dev/msr/app/GameImport.java app/src/dev/msr/app/SharedFolder.java tests/app/GameImportTest.java >"$GJ/javac.txt" 2>&1 &&
   java -cp "$GJ" dev.msr.app.GameImportTest >"$GJ/run.txt" 2>&1 && [ "$(tail -n 1 "$GJ/run.txt")" = "PASS game-import" ] &&
   java -cp "$GJ" dev.msr.app.GameImportTest dump >"$GJ/dump.txt" 2>&1 &&
   python3 -I tests/app/check-import-words.py <"$GJ/dump.txt" >"$GJ/words.txt" 2>&1; then
  echo "ok:   the import screen: .cci/.3ds in any case (no hidden or .part file) sorted, the stamp counting only for the files as they are, import.cpp's result parsed (no result is no ok), German for de; each refusal and the refusal title in this port's table, no other title's names or sizes ($(tail -n 1 "$GJ/words.txt")) (GameImportTest)"
else
  echo "FAIL: GameImportTest:"; cat "$GJ/javac.txt" "$GJ/run.txt" "$GJ/words.txt" 2>/dev/null | sed 's/^/      /' | tail -n 12; fail=1
fi

# The shared folder on real host directories (SharedFolder.java): made when missing, a real
# directory only, a file or symlink refused by name in both languages with nothing touched.
FJ=$FIX/app-shared-folder; rm -rf "$FJ"; mkdir -p "$FJ/classes" "$FJ/roots"
if javac --release 11 -Xlint:all -Xlint:-options -Werror -d "$FJ/classes" app/src/dev/msr/app/SharedFolder.java \
     app/src/dev/msr/app/GameImport.java tests/app/SharedFolderTest.java >"$FJ/javac.txt" 2>&1 &&
   java -cp "$FJ/classes" dev.msr.app.SharedFolderTest "$FJ/roots" >"$FJ/run.txt" 2>&1 &&
   [ "$(tail -n 1 "$FJ/run.txt")" = "PASS shared-folder" ]; then
  echo "ok:   the shared folder Samus-Returns/: made when missing, existing files kept, a file or symlink (dangling too) refused naming its path in English and German with nothing touched (SharedFolderTest)"
else
  echo "FAIL: SharedFolderTest:"; cat "$FJ/javac.txt" "$FJ/run.txt" 2>/dev/null | sed "s/^/      /" | tail -n 12; fail=1
fi

# The shader screen on the host JVM (tests/app/ShadersTest.java over app/src/dev/msr/app/Shaders.java).
JD=$FIX/app/java-shaders; rm -rf "$JD"; mkdir -p "$JD"
set +e
{ javac -encoding UTF-8 -d "$JD" app/src/dev/msr/app/Shaders.java tests/app/ShadersTest.java &&
  timeout -s KILL 60 java -cp "$JD" dev.msr.app.ShadersTest; } >"$JD/out.txt" 2>&1; tshad=$?
set -e
if [ "$tshad" -eq 0 ] && [ "$(tail -n 1 "$JD/out.txt")" = "PASS shaders" ]; then
  echo "ok:   shader phases, result parsing, per-mille and English/German words (ShadersTest)"
else
  echo "FAIL: ShadersTest (exit $tshad):"; sed 's/^/      /' "$JD/out.txt"; fail=1
fi

# The look on the host JVM (tests/app/LookTest.java over app/src/dev/msr/app/Look.java).
JD=$FIX/app/java-look; rm -rf "$JD"; mkdir -p "$JD"
set +e
{ javac -encoding UTF-8 -d "$JD" app/src/dev/msr/app/Look.java tests/app/LookTest.java &&
  timeout -s KILL 60 java -cp "$JD" dev.msr.app.LookTest; } >"$JD/out.txt" 2>&1; tlook=$?
set -e
if [ "$tlook" -eq 0 ] && [ "$(tail -n 1 "$JD/out.txt")" = "PASS look" ]; then
  echo "ok:   plain-colour panels' contrast for text, accent, refusal and focus ring (LookTest)"
else
  echo "FAIL: LookTest (exit $tlook):"; sed 's/^/      /' "$JD/out.txt"; fail=1
fi

# The shared folder Samus-Returns/ is settled before sharedSaveDir/importedRomfs/showImport and a
# refusal stops the start (source check; SharedFolderTest checks the rule itself).
set +e
python3 tests/app/check-shared-folder-order.py >"$FIX/app-shared-order.txt" 2>&1; tso=$?
set -e
if [ "$tso" -eq 0 ] && [ "$(tail -n 1 "$FIX/app-shared-order.txt")" = "SHARED FOLDER ORDER: PASS" ]; then
  echo "ok:   the shared folder settled first: Main.startRun settles (and returns on a refusal) before sharedSaveDir/importedRomfs/showImport, settleFolder refuses with the words (check-shared-folder-order.py)"
else
  echo "FAIL: check-shared-folder-order.py:"; sed 's/^/      /' "$FIX/app-shared-order.txt"; fail=1
fi

# Source and script checks of the Android shell:
# BACK moves the task to the back during a run and finishes only with no run (check-back.sh).
set +e
sh tests/app/check-back.sh >"$FIX/app/check-back.txt" 2>&1; tcb=$?
set -e
if [ "$tcb" -eq 0 ] && grep -qx 'BACK CHECK: PASS' "$FIX/app/check-back.txt"; then
  echo "ok:   BACK moves the task to the back during a run and finishes only with no run (check-back.sh)"
else
  echo "FAIL: check-back.sh (exit $tcb):"; sed 's/^/      /' "$FIX/app/check-back.txt"; fail=1
fi

# start()'s parameter list matches across Main.java, app_android.cpp and t_app.cpp (check-jni-start.py).
set +e
python3 tests/app/check-jni-start.py >"$FIX/app/check-jni-start.txt" 2>&1; tcj=$?
set -e
if [ "$tcj" -eq 0 ] && grep -q '^JNI START CHECK: PASS ' "$FIX/app/check-jni-start.txt"; then
  echo "ok:   start()'s parameters match across Main.java, app_android.cpp and t_app.cpp ($(tail -n 1 "$FIX/app/check-jni-start.txt"))"
else
  echo "FAIL: check-jni-start.py (exit $tcj):"; sed 's/^/      /' "$FIX/app/check-jni-start.txt"; fail=1
fi

# Main takes volume keys before Input.key/Android and steps on the volume thread with flags 0
# (check-volume-keys.sh).
set +e
sh tests/app/check-volume-keys.sh >"$FIX/app/check-volume-keys.txt" 2>&1; tcv=$?
set -e
if [ "$tcv" -eq 0 ] && grep -qx 'VOLUME KEYS CHECK: PASS' "$FIX/app/check-volume-keys.txt"; then
  echo "ok:   Main takes volume keys before Input.key/Android and steps on the volume thread with flags 0 (check-volume-keys.sh)"
else
  echo "FAIL: check-volume-keys.sh (exit $tcv):"; sed 's/^/      /' "$FIX/app/check-volume-keys.txt"; fail=1
fi

# push-game.sh copies code.elf, romfs.bin and input scripts, leaves equal copies, replaces stale
# ones, refuses damaged copies, missing sources, bad names and no adb (check-push-game.sh).
set +e
sh tests/app/check-push-game.sh "$FIX/app-push" >"$FIX/app/check-push-game.txt" 2>&1; tcp=$?
set -e
if [ "$tcp" -eq 0 ] && grep -qx 'PUSH-GAME CHECK: PASS' "$FIX/app/check-push-game.txt"; then
  echo "ok:   push-game.sh copies code.elf, romfs.bin and input scripts, leaves equal copies, replaces stale ones, refuses damaged copies, missing sources, bad names and no adb (check-push-game.sh)"
else
  echo "FAIL: check-push-game.sh (exit $tcp):"; sed 's/^/      /' "$FIX/app/check-push-game.txt"; fail=1
fi

# screen-check.py's --size scaling matches g_blit's sharp output and refuses wrong offsets/sizes
# (check-screen.sh).
set +e
sh tests/app/check-screen.sh "$BUILD/app/g_blit" "$FIX/app-screen" >"$FIX/app/check-screen.txt" 2>&1; tcs=$?
set -e
if [ "$tcs" -eq 0 ] && grep -qx 'SCREEN-CHECK CHECK: PASS' "$FIX/app/check-screen.txt"; then
  echo "ok:   screen-check.py --size scaling matches g_blit's sharp output and refuses wrong offsets/sizes (check-screen.sh)"
else
  echo "FAIL: check-screen.sh (exit $tcs):"; sed 's/^/      /' "$FIX/app/check-screen.txt"; fail=1
fi

# The APK: app/build.sh builds the NDK native library, the guest, the synthetic extra, the Java
# classes, dex, alignment and signing with the SDK's debug key into build/fixtures/app/apk. It
# runs in both preflight stages: the build measured 22 s on the host (2026-12-20), not the
# slowest case in this area, so the fast gate keeps it. A missing SDK or tool fails here by
# name with its path: it never skips.
AK=$FIX/app/apk
AK_LOG=$FIX/app/apk-build.txt
AK_LIST=$FIX/app/apk-list.txt
AK_SDK=${ANDROID_SDK:-$HOME/Tools/android-sdk}
AK_BT=$AK_SDK/build-tools/35.0.0
AK_JAR=$AK_SDK/platforms/android-34/android.jar
AK_NDK=$AK_SDK/ndk/27.2.12479018
AK_BIN=$AK_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
AK_MISSING=""
if [ ! -d "$AK_SDK" ]; then
  AK_MISSING=$AK_SDK
else
  for f in "$AK_BT/aapt2" "$AK_BT/d8" "$AK_BT/zipalign" "$AK_BT/apksigner" \
           "$AK_BIN/aarch64-linux-android34-clang++" "$AK_BIN/llvm-strip" \
           "$AK_BIN/armv7a-linux-androideabi34-clang++" "$AK_BIN/clang"; do
    [ -x "$f" ] || AK_MISSING="$AK_MISSING $f"
  done
  [ -f "$AK_JAR" ] || AK_MISSING="$AK_MISSING $AK_JAR"
fi
for t in javac keytool zip java python3 unzip find xargs nproc ls grep cp rm mkdir; do
  command -v "$t" >/dev/null 2>&1 || AK_MISSING="$AK_MISSING $t"
done
if [ -n "$AK_MISSING" ]; then
  echo "FAIL: the APK build is missing:$AK_MISSING"
  fail=1
else
  rm -rf "$AK"
  set +e
  timeout -s KILL 300 env ANDROID_SDK="$AK_SDK" ANDROID_NDK="$AK_NDK" \
    sh app/build.sh "$AK" >"$AK_LOG" 2>&1; akrc=$?
  set -e
  AK_ABS=$(cd "$AK" 2>/dev/null && pwd || true)
  if [ "$akrc" -ne 0 ] || [ ! -f "$AK/msr.apk" ] || [ -z "$AK_ABS" ] ||
     ! grep -qxF "APP BUILD: PASS $AK_ABS/msr.apk" "$AK_LOG"; then
    echo "FAIL: the APK build (exit $akrc):"
    sed 's/^/      /' "$AK_LOG" | tail -n 12
    [ -z "$AK_ABS" ] || [ -f "$AK/msr.apk" ] || echo "      missing $AK/msr.apk"
    fail=1
  else
    set +e
    if "$AK_BT/aapt2" dump badging "$AK/msr.apk" >"$FIX/app/badging.txt" &&
       [ "$(grep -c '^launchable-activity:' "$FIX/app/badging.txt")" -eq 1 ] &&
       grep -Fq "launchable-activity: name='dev.msr.app.Main'" "$FIX/app/badging.txt"; then
      echo "ok:   the launcher opens the main activity"
    else
      echo "FAIL: the APK does not launch dev.msr.app.Main from the app list"
      fail=1
    fi
    unzip -Z1 "$AK/msr.apk" >"$AK_LIST" 2>&1; akuc=$?
    set -e
    akl=""; bad=""
    if [ "$akuc" -eq 0 ]; then
      for e in AndroidManifest.xml classes.dex lib/arm64-v8a/libmsr.so \
               lib/arm64-v8a/libguest.so lib/arm64-v8a/libf_boundary_draw.so; do
        grep -qxF "$e" "$AK_LIST" || akl="$akl $e"
      done
      bad=$(grep -Ei '^assets/.*\.(cci|3ds|cxi)$|^assets/(.*/)?(romfs\.bin|code\.elf)$' "$AK_LIST" || true)
    fi
    if [ "$akuc" -eq 0 ] && [ -z "$akl" ] && [ -z "$bad" ]; then
      echo "ok:   the APK built by app/build.sh: the PASS line names msr.apk; the APK holds AndroidManifest.xml, classes.dex, lib/arm64-v8a/libmsr.so, libguest.so and libf_boundary_draw.so, and no game image under assets/"
    else
      echo "FAIL: the APK list (unzip exit $akuc):"
      [ "$akuc" -eq 0 ] || { echo "      unzip -Z1 failed:"; sed 's/^/      /' "$AK_LIST" | tail -n 5; }
      [ -z "$akl" ] || echo "      missing from the APK:$akl"
      [ -z "$bad" ] || { echo "      game image under assets/:"; printf '%s\n' "$bad" | sed 's/^/      /'; }
      fail=1
    fi

    # Simulate the same objects archived under another locale, without requiring that
    # locale on the host. A warm build must restore exactly the fresh library.
    if [ "${MSR_RENDERER:-vulkan}" = vulkan ]; then
      cache=$FIX/app/glslang-order
      lib=$cache/libglslang.a
      rm -rf "$cache"
      if cp -a "$AK/glslang" "$cache" &&
         first=$("$AK_BIN/llvm-ar" t "$lib" | sed -n '1p') &&
         "$AK_BIN/llvm-ar" m "$lib" "$first" &&
         ! cmp -s "$AK/glslang/libglslang.a" "$lib" &&
         LC_ALL=C ANDROID_NDK="$AK_NDK" sh tools/build-glslang.sh "$cache" >/dev/null &&
         cmp -s "$AK/glslang/libglslang.a" "$lib"; then
        echo "ok:   the glslang archive returns to the fresh build's link order"
      else
        echo "FAIL: the glslang archive order after a warm build"
        fail=1
      fi
    fi
  fi
fi

area_done app
