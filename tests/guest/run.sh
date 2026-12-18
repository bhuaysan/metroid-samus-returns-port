#!/bin/sh
# tests/guest: the guest process (runtime/guest, runtime/hle) on synthetic programs under
# qemu-arm. Run by tests/run.sh, or alone: sh tests/guest/run.sh
. "$(dirname "$0")/../lib.sh"

# The title table needs no guest: it is built for this host and asked directly.
if c++ -std=c++20 -Wall -Wextra -Werror tests/guest/title_table.cpp runtime/guest/title.cpp -o "$FIX/title_table" \
     >"$FIX/title_table.txt" 2>&1 && "$FIX/title_table" >"$FIX/title_table.txt" 2>&1 &&
   [ "$(cat "$FIX/title_table.txt")" = "PASS title_table" ]; then
  echo "ok:   the title table has the Samus Returns row, its languages and nothing else"
else
  echo "FAIL: tests/guest/title_table.cpp:"; cat "$FIX/title_table.txt"; fail=1
fi

GUEST_NDK=${ANDROID_NDK:-$HOME/Tools/android-sdk/ndk/27.2.12479018}
if [ -x "$GUEST_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/clang" ] &&
   command -v qemu-arm >/dev/null 2>&1 && unshare -Urpf true 2>/dev/null; then
  if sh tools/build-guest.sh "$FIX/guest" >"$FIX/guest-build.txt" 2>&1 &&
     sh tests/guest/build.sh "$FIX/guest" >>"$FIX/guest-build.txt" 2>&1; then
    echo "ok:   guest loader and its synthetic programs build"
    set +e
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" >"$FIX/guest-smoke.txt" 2>&1; g1=$?
    sh tools/run-guest.sh "$FIX/guest/stop.elf" 30 "$FIX/guest/guest" >"$FIX/guest-stop.txt" 2>&1; g2=$?
    sh tools/run-guest.sh "$FIX/guest/smoke-nostack.elf" 30 "$FIX/guest/guest" >"$FIX/guest-nostack.txt" 2>&1; g3=$?
    GUEST_TEST_THUMB_RANGES='0x00100048-0x00108d42,0x002fcee8-0x00308cde' \
      sh tools/run-guest.sh "$FIX/guest/thumb_ranges.elf" 30 "$FIX/guest/guest" >"$FIX/guest-thumb-ranges.txt" 2>&1; g4=$?
    sh tools/run-guest.sh "$FIX/guest/thumb_ranges.elf" 30 "$FIX/guest/guest" >"$FIX/guest-thumb-ranges-no-ranges.txt" 2>&1; g5=$?
    set -e
    # Every rewritten kind is counted, and the 0.5f literal is counted as left alone.
    if [ "$g1" -eq 0 ] &&
       grep -q '^guest: patch svc=7 tls=3 barrier=2 cond_svc_like=1 ' "$FIX/guest-smoke.txt" &&
       [ "$(grep -c '^debug: smoke: cond$' "$FIX/guest-smoke.txt")" -eq 1 ] &&
       grep -q '^debug: smoke: ok$' "$FIX/guest-smoke.txt" &&
       grep -q '^guest: EXIT ExitProcess$' "$FIX/guest-smoke.txt" &&
       ! grep -q 'FAIL' "$FIX/guest-smoke.txt"; then
      echo "ok:   guest runs the synthetic program: every rewritten kind behaves like the original"
    else
      echo "FAIL: guest smoke run (exit $g1):"; cat "$FIX/guest-smoke.txt"; fail=1
    fi
    # An image without a row runs without one, and the guest names its hash: the one computed from
    # the file alone.
    h1=$(python3 tests/guest/image-hash.py "$FIX/guest/smoke.elf"); h2=$(python3 tests/guest/image-hash.py "$FIX/guest/stop.elf")
    if [ "$h1" != "$h2" ] &&
       grep -qxF "guest: title none: image $h1 is not a known title (runtime/guest/title.cpp)" "$FIX/guest-smoke.txt" &&
       grep -qxF "guest: title none: image $h2 is not a known title (runtime/guest/title.cpp)" "$FIX/guest-stop.txt"; then
      echo "ok:   the guest names the hash of an image without a title row"
    else
      echo "FAIL: the guest's image hash (expected $h1 and $h2):"
      grep -h '^guest: title' "$FIX/guest-smoke.txt" "$FIX/guest-stop.txt"; fail=1
    fi
    if [ "$g2" -eq 3 ] &&
       grep -q '^guest: STOP unimplemented svc 0x04 GetProcessAffinityMask at site 0x00110000$' "$FIX/guest-stop.txt" &&
       ! grep -q 'EXIT' "$FIX/guest-stop.txt"; then
      echo "ok:   guest stops at a service call with no handler and names it"
    else
      echo "FAIL: guest did not stop at the unimplemented call (exit $g2):"; cat "$FIX/guest-stop.txt"; fail=1
    fi
    if [ "$g3" -eq 2 ] && grep -q '^guest: FAIL load: no usable PT_GNU_STACK' "$FIX/guest-nostack.txt" &&
       ! grep -q 'enter' "$FIX/guest-nostack.txt"; then
      echo "ok:   guest refuses an image that does not state its stack size"
    else
      echo "FAIL: guest accepted an image with no stack size (exit $g3):"; cat "$FIX/guest-nostack.txt"; fail=1
    fi
    # --romfs: every C test gets the synthetic RomFS file from tests/guest/build.sh. Without the
    # option the RomFS open stops by name, and a range that does not lie inside its file is
    # refused before the program starts.
    set +e
    sh tools/run-guest.sh "$FIX/guest/t_fs_open.elf" 30 "$FIX/guest/guest" >"$FIX/guest-noromfs.txt" 2>&1; g_no_romfs=$?
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x2001" >"$FIX/guest-badromfs.txt" 2>&1; g_bad_romfs=$?
    set -e
    if [ "$g_no_romfs" -eq 3 ] && grep -q '^guest: STOP OpenFileDirectly RomFS: no --romfs was given$' "$FIX/guest-noromfs.txt" &&
       ! grep -q '^debug: PASS' "$FIX/guest-noromfs.txt"; then
      echo "ok:   guest stops at the RomFS open when no --romfs was given"
    else
      echo "FAIL: guest without --romfs did not stop at the RomFS open (exit $g_no_romfs)"; tail -3 "$FIX/guest-noromfs.txt"; fail=1
    fi
    if [ "$g_bad_romfs" -eq 2 ] && grep -q '^guest: FAIL romfs: the range does not lie inside the file$' "$FIX/guest-badromfs.txt" &&
       ! grep -q '^guest: enter' "$FIX/guest-badromfs.txt"; then
      echo "ok:   guest refuses a --romfs range that is not inside its file"
    else
      echo "FAIL: guest accepted a --romfs range past the end of its file (exit $g_bad_romfs)"; tail -3 "$FIX/guest-badromfs.txt"; fail=1
    fi
    long_dir=$(python3 -c 'print("x" * 5000)')
    set +e
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --save-dir "" >"$FIX/guest-empty-savedir.txt" 2>&1; g_empty_save=$?
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --save-dir "$long_dir" >"$FIX/guest-long-savedir.txt" 2>&1; g_long_save=$?
    set -e
    if [ "$g_empty_save" -eq 2 ] &&
       grep -q '^guest: FAIL save-dir: the directory name is empty or too long$' "$FIX/guest-empty-savedir.txt" &&
       ! grep -q '^guest: enter' "$FIX/guest-empty-savedir.txt"; then
      echo "ok:   guest refuses an empty --save-dir"
    else
      echo "FAIL: guest accepted an empty --save-dir (exit $g_empty_save)"; tail -3 "$FIX/guest-empty-savedir.txt"; fail=1
    fi
    if [ "$g_long_save" -eq 2 ] &&
       grep -q '^guest: FAIL save-dir: the directory name is empty or too long$' "$FIX/guest-long-savedir.txt" &&
       ! grep -q '^guest: enter' "$FIX/guest-long-savedir.txt"; then
      echo "ok:   guest refuses a --save-dir name that is too long"
    else
      echo "FAIL: guest accepted a too-long --save-dir (exit $g_long_save)"; tail -3 "$FIX/guest-long-savedir.txt"; fail=1
    fi
    # --frames and --stop-at-frame: a bad value is refused with exit 2 before the guest starts;
    # a duplicate is refused; and smoke still exits 0 by ExitProcess when --frames is given.
    bad_frames_ok=1
    for bad in 0 12x "" 1000000000 -1; do
      set +e
      sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --frames "$bad" \
        >"$FIX/guest-bad-frames-$bad.txt" 2>&1; g_bad_frames=$?
      set -e
      if [ "$g_bad_frames" -ne 2 ] ||
         ! grep -q '^guest: FAIL frames: not a whole number from 1 to 999999999$' "$FIX/guest-bad-frames-$bad.txt" ||
         grep -q '^guest: enter' "$FIX/guest-bad-frames-$bad.txt"; then
        bad_frames_ok=0
      fi
    done
    if [ "$bad_frames_ok" -eq 1 ]; then
      echo "ok:   guest refuses a bad --frames value before entering the guest"
    else
      echo "FAIL: guest accepted or misreported a bad --frames value:"
      for bad in 0 12x "" 1000000000 -1; do tail -3 "$FIX/guest-bad-frames-$bad.txt"; done; fail=1
    fi
    set +e
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --frames 4 --frames 5 \
      >"$FIX/guest-dup-frames.txt" 2>&1; g_dup_frames=$?
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --stop-at-frame 0 \
      >"$FIX/guest-bad-stop-at.txt" 2>&1; g_bad_stop_at=$?
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" \
      --stop-at-frame 4 --stop-at-frame 5 >"$FIX/guest-dup-stop-at.txt" 2>&1; g_dup_stop_at=$?
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --frames 999999999 \
      >"$FIX/guest-frames-smoke.txt" 2>&1; g_frames_smoke=$?
    set -e
    if [ "$g_dup_frames" -eq 2 ] &&
       grep -q '^guest: FAIL frames: duplicate --frames$' "$FIX/guest-dup-frames.txt" &&
       ! grep -q '^guest: enter' "$FIX/guest-dup-frames.txt"; then
      echo "ok:   guest refuses a duplicate --frames"
    else
      echo "FAIL: guest accepted a duplicate --frames (exit $g_dup_frames):"; tail -3 "$FIX/guest-dup-frames.txt"; fail=1
    fi
    if [ "$g_bad_stop_at" -eq 2 ] &&
       grep -q '^guest: FAIL stop-at-frame: not a whole number from 1 to 999999999$' "$FIX/guest-bad-stop-at.txt" &&
       ! grep -q '^guest: enter' "$FIX/guest-bad-stop-at.txt"; then
      echo "ok:   guest refuses a bad --stop-at-frame value before entering the guest"
    else
      echo "FAIL: guest accepted or misreported a bad --stop-at-frame value (exit $g_bad_stop_at):"
      tail -3 "$FIX/guest-bad-stop-at.txt"; fail=1
    fi
    if [ "$g_dup_stop_at" -eq 2 ] &&
       grep -q '^guest: FAIL stop-at-frame: duplicate --stop-at-frame$' "$FIX/guest-dup-stop-at.txt" &&
       ! grep -q '^guest: enter' "$FIX/guest-dup-stop-at.txt"; then
      echo "ok:   guest refuses a duplicate --stop-at-frame"
    else
      echo "FAIL: guest accepted a duplicate --stop-at-frame (exit $g_dup_stop_at):"
      tail -3 "$FIX/guest-dup-stop-at.txt"; fail=1
    fi
    if [ "$g_frames_smoke" -eq 0 ] &&
       grep -q '^guest: EXIT ExitProcess$' "$FIX/guest-frames-smoke.txt" &&
       ! grep -q 'FAIL\|STOP\|^guest: END' "$FIX/guest-frames-smoke.txt"; then
      echo "ok:   guest still exits 0 by ExitProcess when --frames is given"
    else
      echo "FAIL: guest with --frames did not exit by ExitProcess (exit $g_frames_smoke):"
      tail -3 "$FIX/guest-frames-smoke.txt"; fail=1
    fi
    # --stop-at-frame stops at the same idle where --frames would end the run, naming the frame:
    # the log before STOP is the --frames log before its dsp/END lines, and with both at the same
    # frame the STOP comes first. --frames 1 on a stuck program ends in its STOP, not in END. When
    # no VBlank can be raised after the counted pair, the next idle still stops at that frame.
    set +e
    sh tools/run-guest.sh "$FIX/guest/f_clock_vblank_overdue.elf" 30 "$FIX/guest/guest" \
      --stop-at-frame 2 >"$FIX/guest-stop-at-frame.txt" 2>&1; g_stop_at_frame=$?
    sh tools/run-guest.sh "$FIX/guest/f_clock_vblank_overdue.elf" 30 "$FIX/guest/guest" \
      --frames 2 >"$FIX/guest-end-at-frame.txt" 2>&1; g_end_at_frame=$?
    sh tools/run-guest.sh "$FIX/guest/f_clock_vblank_overdue.elf" 30 "$FIX/guest/guest" \
      --frames 2 --stop-at-frame 2 >"$FIX/guest-both-at-frame.txt" 2>&1; g_both_at_frame=$?
    sh tools/run-guest.sh "$FIX/guest/s_gsp_vblank_no_waiter.elf" 30 "$FIX/guest/guest" \
      --frames 1 >"$FIX/guest-stuck-frames1.txt" 2>&1; g_stuck_frames1=$?
    sh tools/run-guest.sh "$FIX/guest/f_vblank_gone.elf" 30 "$FIX/guest/guest" \
      --stop-at-frame 1 >"$FIX/guest-stop-at-gone.txt" 2>&1; g_stop_at_gone=$?
    set -e
    grep -av '^guest: STOP' "$FIX/guest-stop-at-frame.txt" >"$FIX/guest-stop-at-frame-head.txt"
    grep -av '^dsp: \|^guest: END' "$FIX/guest-end-at-frame.txt" >"$FIX/guest-end-at-frame-head.txt"
    if [ "$g_stop_at_frame" -eq 3 ] &&
       grep -qx 'guest: STOP forced at frame 2 (test)' "$FIX/guest-stop-at-frame.txt" &&
       ! grep -q '^guest: END' "$FIX/guest-stop-at-frame.txt" &&
       [ "$g_end_at_frame" -eq 4 ] &&
       cmp -s "$FIX/guest-stop-at-frame-head.txt" "$FIX/guest-end-at-frame-head.txt" &&
       [ "$g_both_at_frame" -eq 3 ] &&
       grep -qx 'guest: STOP forced at frame 2 (test)' "$FIX/guest-both-at-frame.txt" &&
       [ "$g_stuck_frames1" -eq 3 ] &&
       grep -qx 'guest: STOP no guest thread can run: every one is waiting or has ended' "$FIX/guest-stuck-frames1.txt" &&
       ! grep -q '^guest: END' "$FIX/guest-stuck-frames1.txt" &&
       [ "$g_stop_at_gone" -eq 3 ] &&
       grep -qx 'guest: STOP forced at frame 1 (test)' "$FIX/guest-stop-at-gone.txt"; then
      echo "ok:   --stop-at-frame stops where --frames ends, and --frames 1 on a stuck program stops"
    else
      echo "FAIL: --stop-at-frame or --frames 1 on a stuck program (exit $g_stop_at_frame, $g_end_at_frame, $g_both_at_frame, $g_stuck_frames1, $g_stop_at_gone):"
      grep -v '^svc ' "$FIX/guest-stop-at-frame.txt" | tail -5
      grep -v '^svc ' "$FIX/guest-stuck-frames1.txt" | tail -3
      grep -v '^svc ' "$FIX/guest-stop-at-gone.txt" | tail -3; fail=1
    fi
    # Both Thumb-code ranges passed by the test keep every instruction-shaped word untouched
    # and uncounted; the normal ARM rewrite kinds outside them are still rewritten and counted.
    if [ "$g4" -eq 0 ] &&
       grep -q '^guest: patch svc=2 tls=1 barrier=1 cond_svc_like=1 ' "$FIX/guest-thumb-ranges.txt" &&
       grep -q '^debug: PASS thumb_ranges$' "$FIX/guest-thumb-ranges.txt" &&
       grep -q '^guest: EXIT ExitProcess$' "$FIX/guest-thumb-ranges.txt" &&
       ! grep -q 'FAIL\|STOP' "$FIX/guest-thumb-ranges.txt"; then
      echo "ok:   the supplied Thumb-code ranges are left untouched and uncounted; normal ARM rewrites still work"
    else
      echo "FAIL: guest Thumb-range patch check (exit $g4):"; cat "$FIX/guest-thumb-ranges.txt"; fail=1
    fi
    # The same program without ranges: every word in both former ranges is scanned and the
    # instruction-shaped ones are rewritten and counted (the program's range check now fails).
    if [ "$g5" -eq 0 ] &&
       grep -q '^guest: patch svc=10 tls=5 barrier=9 cond_svc_like=9 ' "$FIX/guest-thumb-ranges-no-ranges.txt" &&
       grep -q '^debug: FAIL thumb_ranges$' "$FIX/guest-thumb-ranges-no-ranges.txt" &&
       grep -q '^guest: EXIT ExitProcess$' "$FIX/guest-thumb-ranges-no-ranges.txt" &&
       ! grep -q 'PASS\|STOP' "$FIX/guest-thumb-ranges-no-ranges.txt"; then
      echo "ok:   without a title row the range words are rewritten and counted"
    else
      echo "FAIL: guest patch without title ranges (exit $g5):"; cat "$FIX/guest-thumb-ranges-no-ranges.txt"; fail=1
    fi
    # f_<name>.c: a C test run with --frames from its first line "// frames: <n>". It must end
    # with exit 4, last guest line "guest: END after <n> frames", PASS("<name>"), and no
    # FAIL/STOP or hand-over report.
    rm -f "$FIX"/guest-f_*.rc
    for src in tests/guest/f_*.c; do
      [ -e "$src" ] || continue
      tname=$(basename "$src" .c)
      sh tests/guest/run-one.sh "$tname" || { echo "FAIL: tests/guest/run-one.sh failed for $tname"; fail=1; }
      want=$(sed -n '1s|^// frames: ||p' "$src")
      short=${tname#f_}
      grc=$(cat "$FIX/guest-$tname.rc" 2>/dev/null || echo missing)
      lastguest=$(grep -a '^guest: ' "$FIX/guest-$tname.txt" | tail -n 1)
      if [ -n "$want" ] && [ "$grc" -eq 4 ] &&
         [ "$lastguest" = "guest: END after $want frames" ] &&
         grep -q "^debug: PASS $short\$" "$FIX/guest-$tname.txt" &&
         ! grep -q 'FAIL\|STOP\|^guest: hand-over:' "$FIX/guest-$tname.txt"; then
        echo "ok:   guest frames test $short"
      else
        echo "FAIL: guest frames test $short (exit $grc):"
        echo "      expected exit 4 with last guest line: guest: END after $want frames"
        grep -v '^svc ' "$FIX/guest-$tname.txt" | tail -8; fail=1
      fi
    done
    # The C tests (tests/guest/guest_test.h). Each must end with PASS("<name>"), print no
    # FAIL, reach no STOP and print no "guest: hand-over:" line (a hand-over must wake only
    # the new owner; a non-owner wake-up is reported but is not a FAIL inside the guest).
    rm -f "$FIX"/guest-t_*.rc
    export FIX
    for src in tests/guest/t_*.c; do
      [ -e "$src" ] || continue
      tname=$(basename "$src" .c)
      sh tests/guest/run-one.sh "$tname" || { echo "FAIL: tests/guest/run-one.sh failed for $tname"; fail=1; }
      short=${tname#t_}
      grc=$(cat "$FIX/guest-$tname.rc" 2>/dev/null || echo missing)
      if [ "$grc" -eq 0 ] && grep -q "^debug: PASS $short\$" "$FIX/guest-$tname.txt" &&
         ! grep -q 'FAIL\|STOP\|^guest: hand-over:' "$FIX/guest-$tname.txt"; then
        echo "ok:   guest test $short"
      else
        echo "FAIL: guest test $short (exit $grc):"; grep -v '^svc ' "$FIX/guest-$tname.txt" | tail -8; fail=1
      fi
      if [ "$tname" = t_fs_save_archive ]; then
        savedata=$FIX/guest-save-$tname/savedata
        if [ -d "$savedata" ] && [ -z "$(ls -A "$savedata")" ]; then
          echo "ok:   guest test fs_save_archive leaves savedata/ empty"
        else
          echo "FAIL: t_fs_save_archive did not leave an empty savedata/"
          ls -la "$FIX/guest-save-$tname" 2>&1 || true; fail=1
        fi
      fi
      if [ "$tname" = t_fs_save_write ]; then
        if python3 - "$FIX/guest-save-$tname/savedata/new.bin" <<'PY'
import os, sys
p = sys.argv[1]
if not os.path.isfile(p):
    sys.exit(1)
data = open(p, "rb").read()
want = bytearray((i * 7 + 3) & 0xFF for i in range(0x14DC))
for i in range(4):
    want[0x14D8 + i] = ((1 + i) * 7 + 3) & 0xFF
sys.exit(0 if data == bytes(want) else 1)
PY
        then
          echo "ok:   guest test fs_save_write leaves savedata/new.bin with the written bytes"
        else
          echo "FAIL: t_fs_save_write left no matching savedata/new.bin"
          ls -l "$FIX/guest-save-$tname/savedata" 2>&1 || true; fail=1
        fi
      fi
      if [ "$tname" = t_fs_save_delete ]; then
        savedata=$FIX/guest-save-$tname/savedata
        if [ -f "$savedata/kept.bin" ] && [ ! -e "$savedata/gone.bin" ]; then
          echo "ok:   guest test fs_save_delete leaves kept.bin and removes gone.bin"
        else
          echo "FAIL: t_fs_save_delete did not remove gone.bin and keep kept.bin"
          ls -la "$savedata" 2>&1 || true; fail=1
        fi
      fi
    done
    # s_<name>.c: a program that must be STOPPED - it asks for something that has no
    # implementation, and the only correct answer is exit 3 with a STOP line, before any PASS.
    rm -f "$FIX"/guest-s_*.rc
    for src in tests/guest/s_*.c; do
      [ -e "$src" ] || continue
      tname=$(basename "$src" .c)
      sh tests/guest/run-one.sh "$tname" || { echo "FAIL: tests/guest/run-one.sh failed for $tname"; fail=1; }
      # The first line, "// expect-stop: <text>", names the reason: <text> must be on the STOP line.
      want=$(sed -n '1s|^// expect-stop: ||p' "$src")
      if [ -z "$want" ]; then
        echo "FAIL: $src has no first-line '// expect-stop: <text>' comment"; fail=1; continue
      fi
      grc=$(cat "$FIX/guest-$tname.rc" 2>/dev/null || echo missing)
      stopline=$(grep -a '^guest: STOP ' "$FIX/guest-$tname.txt" | head -n 1)
      if [ "$grc" -eq 3 ] && printf '%s\n' "$stopline" | grep -aqF -- "$want" &&
         ! grep -q '^debug: PASS\|^debug: FAIL' "$FIX/guest-$tname.txt"; then
        echo "ok:   guest program $tname is stopped as it must be"
      else
        echo "FAIL: $tname was not stopped for the reason it names (exit $grc):"
        echo "      expected a STOP line containing: $want"
        echo "      actual STOP line:                ${stopline:-<none>}"
        grep -v '^svc ' "$FIX/guest-$tname.txt" | tail -5; fail=1
      fi
    done
  else
    echo "FAIL: guest loader or its synthetic programs do not build:"; cat "$FIX/guest-build.txt"; fail=1
  fi
else
  echo "FAIL: guest loader checks need the NDK, qemu-arm and unshare"
  fail=1
fi

area_done guest
