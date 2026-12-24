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

# tools/azahar-svctrace.py needs gdb and Azahar; tests/guest/svctrace-check.py drives it with a
# stand-in for gdb's module: the leaf SendSyncRequest wrapper (docs/titles/msr.md section 14)
# with the command buffer in a register and at [sp, #4], two threads at once, the ARM site + 8
# path, and a [sp, #4] that is not a command buffer stopped by name.
rm -rf "$FIX/svctrace"; mkdir -p "$FIX/svctrace"
if python3 tests/guest/svctrace-check.py "$FIX/svctrace" >"$FIX/svctrace.txt" 2>&1 &&
   [ "$(cat "$FIX/svctrace.txt")" = "SVCTRACE CHECK: PASS 2 cases" ]; then
  echo "ok:   azahar-svctrace reads the leaf wrapper's requests and replies, per thread, and stops by name without a buffer"
else
  echo "FAIL: tests/guest/svctrace-check.py:"; cat "$FIX/svctrace.txt"; fail=1
fi

# The tracked pages' own mappings (issue #331) on the host.
if c++ -std=c++20 -O1 -g -Wall -Wextra -Werror -Iruntime/hle \
     -o "$FIX/capture_pages" tests/capture_pages.cpp >"$FIX/capture_pages.txt" 2>&1 &&
   "$FIX/capture_pages" >"$FIX/capture_pages.txt" 2>&1 &&
   [ "$(cat "$FIX/capture_pages.txt")" = "PASS capture_pages" ]; then
  echo "ok:   a tracked page is a mapping of its own through every change of protection"
else
  echo "FAIL: tests/capture_pages.cpp:"; cat "$FIX/capture_pages.txt"; fail=1
fi

# The prediction of written pages (issue #309) on the host, with the sanitizers where they link.
PREDICT_SAN="-fsanitize=address,undefined -fno-sanitize-recover=all"
echo 'int main() { return 0; }' | c++ -x c++ $PREDICT_SAN - -o "$FIX/capture_predict" >/dev/null 2>&1 || PREDICT_SAN=
if c++ -std=c++20 -O1 -g -Wall -Wextra -Werror $PREDICT_SAN -Iruntime/hle \
     -o "$FIX/capture_predict" tests/capture_predict.cpp >"$FIX/capture_predict.txt" 2>&1 &&
   "$FIX/capture_predict" >"$FIX/capture_predict.txt" 2>&1 &&
   [ "$(cat "$FIX/capture_predict.txt")" = "PASS capture_predict" ]; then
  echo "ok:   the capture's prediction lists a frame of 33 compares and stays inside its caps${PREDICT_SAN:+ (ASan, UBSan)}"
else
  echo "FAIL: tests/capture_predict.cpp:"; cat "$FIX/capture_predict.txt"; fail=1
fi

GUEST_NDK=${ANDROID_NDK:-$HOME/Tools/android-sdk/ndk/27.2.12479018}
if [ -x "$GUEST_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/clang" ] &&
   command -v qemu-arm >/dev/null 2>&1 && unshare -Urpf true 2>/dev/null; then
  # The capture's NEON compare against its scalar reference; run-guest.sh only runs the program.
  if "$GUEST_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/armv7a-linux-androideabi34-clang++" \
       -std=c++20 -O2 -marm -static -fno-exceptions -fno-rtti -Wall -Wextra -Werror \
       -o "$FIX/capture_blocks" tests/guest/capture_blocks.cpp >"$FIX/capture_blocks.txt" 2>&1 &&
     sh tools/run-guest.sh none 60 "$FIX/capture_blocks" >"$FIX/capture_blocks.txt" 2>&1 &&
     [ "$(cat "$FIX/capture_blocks.txt")" = "PASS capture_blocks" ]; then
    echo "ok:   the capture's NEON page compare finds the blocks the block-by-block compare finds"
  else
    echo "FAIL: tests/guest/capture_blocks.cpp:"; cat "$FIX/capture_blocks.txt"; fail=1
  fi
  if sh tools/build-guest.sh "$FIX/guest" >"$FIX/guest-build.txt" 2>&1 &&
     sh tests/guest/build.sh "$FIX/guest" >>"$FIX/guest-build.txt" 2>&1; then
    echo "ok:   guest loader and its synthetic programs build"
    # The savestate scripts work only in their own STATE_DIR and only read $FIX/guest, which no
    # check of this area writes after the build above. They run here as background chains beside
    # the checks in between, and their section waits for the chains and reads their outputs.
    state_pid=""
    if [ -e "$FIX/guest/t_state_kinds.elf" ] && [ -e "$FIX/guest/t_state_memory.elf" ]; then
      st() {  # <output file> <STATE_DIR> <script> <args...>
        o=$1; d=$2; shift 2
        kill -0 $$ 2>/dev/null || return 0
        STATE_DIR="$d" sh "$@" >"$o" 2>&1 </dev/null || true
      }
      (
        st "$FIX/state.txt" "$FIX/state-test" tests/guest/state.sh "$FIX/guest/guest" 1 "$FIX/guest"
        st "$FIX/state-hostile.txt" "$FIX/state-hostile" tests/guest/state_hostile.sh "$FIX/guest/guest" "$FIX/guest"
      ) &
      state_pid=$!
      (
        st "$FIX/state-live.txt" "$FIX/state-live" tests/guest/state_live.sh "$FIX/guest/guest" "$FIX/guest"
        st "$FIX/state-fuse.txt" "$FIX/state-fuse" tests/guest/state_fuse.sh "$FIX/guest/guest" "$FIX/guest"
      ) &
      state_pid="$state_pid $!"
      (
        st "$FIX/state-services.txt" "$FIX/state-services" tests/guest/state_services.sh "$FIX/guest/guest" "$FIX/guest"
      ) &
      state_pid="$state_pid $!"
      (
        if [ -x "$BUILD/pica-live" ] && [ -x "$BUILD/pica-replay" ] && [ -e "$FIX/guest/f_boundary_draw.elf" ]; then
          st "$FIX/state-frames.txt" "$FIX/state-frames" tests/guest/state_frames.sh "$FIX/guest/guest" "$FIX/guest" "$BUILD"
        fi
      ) &
      state_pid="$state_pid $!"
    fi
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
    # --input-script: a file that cannot be read, a malformed line (frame 0, a frame that does not
    # rise, an unknown, repeated or missing button, no space), malformed GYRO/GRAV, a malformed
    # HOME/SLEEP line and a script without a line are refused before the game starts; a second
    # one prints the usage line.
    printf '2 A\n2 B\n' >"$FIX/in-norise.txt"; printf '0 A\n' >"$FIX/in-zero.txt"
    printf '3 Z\n' >"$FIX/in-button.txt"; printf '3 A+A\n' >"$FIX/in-twice.txt"
    printf '3 A+\n' >"$FIX/in-plus.txt"; printf '3A\n' >"$FIX/in-space.txt"
    printf '# nothing\n\n' >"$FIX/in-empty.txt"
    printf '1 none\n2 A CPAD 1 -1 TOUCH 0 0\n3 none TOUCH 319 239\n4 B CPAD 1 1 GYRO -2147483648 2147483647 0 TOUCH 1 1\n5 none GYRO 7 -7 0\n6 none GYRO 1 1 1 GRAV -32767 32767 0 TOUCH 2 2\n7 A GRAV 0 -512 5\n' >"$FIX/in-ok.txt"
    # The circle pad: a value past the page's 156, no y, a word other than CPAD, a second space, a
    # sign without digits.
    printf '3 none CPAD 157 0\n' >"$FIX/in-cpadbig.txt"; printf '3 A CPAD 10\n' >"$FIX/in-cpadone.txt"
    printf '3 A STICK 1 1\n' >"$FIX/in-cpadword.txt"; printf '3 A CPAD 1  1\n' >"$FIX/in-cpadspace.txt"
    printf '3 A CPAD - 1\n' >"$FIX/in-cpadsign.txt"
    # The touch screen: x past 319, y past 239, no y, TOUCH before CPAD, a sign, four digits, text
    # after it, and " TOUCH up" with text glued to it or after it.
    printf '3 none TOUCH 320 0\n' >"$FIX/in-touchx.txt"; printf '3 none TOUCH 0 240\n' >"$FIX/in-touchy.txt"
    printf '3 A TOUCH 10\n' >"$FIX/in-touchone.txt"; printf '3 A TOUCH 1 1 CPAD 1 1\n' >"$FIX/in-touchorder.txt"
    printf '3 A TOUCH -1 0\n' >"$FIX/in-touchneg.txt"; printf '3 A TOUCH 0001 0\n' >"$FIX/in-touchlong.txt"
    printf '3 A TOUCH 1 1 x\n' >"$FIX/in-touchtail.txt"; printf '3 A TOUCH upx\n' >"$FIX/in-touchup.txt"
    printf '3 A TOUCH up 1\n' >"$FIX/in-touchup2.txt"
    # HOME and SLEEP: nothing may follow the word, it is not a button, and it is written in
    # capitals. A HOME or SLEEP line may share the frame of the button line before it, but not of
    # another event or a later button line, and an event may not go back.
    printf '3 HOME A\n' >"$FIX/in-homebutton.txt"; printf '3 A+HOME\n' >"$FIX/in-homeplus.txt"
    printf '3 SLEEP TOUCH 1 1\n' >"$FIX/in-sleeptouch.txt"; printf '3 home\n' >"$FIX/in-homecase.txt"
    printf '3 A\n3 HOME\n3 SLEEP\n' >"$FIX/in-hometwo.txt"; printf '3 HOME\n3 A\n' >"$FIX/in-homeafter.txt"
    printf '3 A\n2 HOME\n' >"$FIX/in-homeback.txt"
    # The gyroscope's turn: past a signed 32-bit value either way, two axes, eleven digits, a sign
    # without digits, a '+', a second space, GYRO before CPAD or after TOUCH, after HOME, in small
    # letters.
    printf '3 A GYRO 2147483648 0 0\n' >"$FIX/in-gyrobig.txt"; printf '3 A GYRO 0 -2147483649 0\n' >"$FIX/in-gyrosmall.txt"
    printf '3 A GYRO 1 2\n' >"$FIX/in-gyrotwo.txt"; printf '3 A GYRO 0 0 00000000001\n' >"$FIX/in-gyrolong.txt"
    printf '3 A GYRO - 0 0\n' >"$FIX/in-gyrosign.txt"; printf '3 A GYRO +1 0 0\n' >"$FIX/in-gyroplus.txt"
    printf '3 A GYRO 1  1 1\n' >"$FIX/in-gyrospace.txt"; printf '3 A GYRO 1 1 1 CPAD 1 1\n' >"$FIX/in-gyroorder.txt"
    printf '3 A TOUCH 1 1 GYRO 1 1 1\n' >"$FIX/in-gyroafter.txt"; printf '3 HOME GYRO 1 1 1\n' >"$FIX/in-gyrohome.txt"
    printf '3 A gyro 1 1 1\n' >"$FIX/in-gyrocase.txt"
    # The gravity: past +-32767 either way, two axes, six digits, a sign without digits, a '+',
    # GRAV before GYRO or after TOUCH, after HOME, in small letters.
    printf '3 A GRAV 32768 0 0\n' >"$FIX/in-gravbig.txt"; printf '3 A GRAV 0 -32768 0\n' >"$FIX/in-gravsmall.txt"
    printf '3 A GRAV 1 2\n' >"$FIX/in-gravtwo.txt"; printf '3 A GRAV 0 0 000001\n' >"$FIX/in-gravlong.txt"
    printf '3 A GRAV - 0 0\n' >"$FIX/in-gravsign.txt"; printf '3 A GRAV +1 0 0\n' >"$FIX/in-gravplus.txt"
    printf '3 A GRAV 1 1 1 GYRO 1 1 1\n' >"$FIX/in-gravorder.txt"; printf '3 A TOUCH 1 1 GRAV 1 1 1\n' >"$FIX/in-gravafter.txt"
    printf '3 HOME GRAV 1 1 1\n' >"$FIX/in-gravhome.txt"; printf '3 A grav 1 1 1\n' >"$FIX/in-gravcase.txt"
    printf '1 A TOUCH up\n4 B TOUCH 1 2\n4 HOME\n6 none\n@ open /a\n+1 A\n+1 SLEEP\n+2 none\n' >"$FIX/in-rec.txt"
    # Anchors: a relative line before any anchor, an absolute one after one, "+0", an unknown
    # kind, a name without '/', a '/' in an open name, "//" in a RomFS path, a script that ends
    # with an anchor, and a RomFS anchor naming no file of --romfs's image (without --romfs it is
    # accepted: no RomFS read can come).
    printf '+3 A\n' >"$FIX/in-anrel.txt"; printf '@ open /a\n3 A\n' >"$FIX/in-anabs.txt"
    printf '@ open /a\n+0 A\n' >"$FIX/in-anzero.txt"; printf '@ file /a\n+1 A\n' >"$FIX/in-ankind.txt"
    printf '@ open a\n+1 A\n' >"$FIX/in-anslash.txt"; printf '@ open /a/b\n+1 A\n' >"$FIX/in-andir.txt"
    printf '@ romfs /a//b\n+1 A\n' >"$FIX/in-antwo.txt"; printf '1 A\n@ open /a\n' >"$FIX/in-anend.txt"
    printf '@ romfs /dir/four.bin\n+1 A\n' >"$FIX/in-annone.txt"
    # A zero-length file (/dir/empty.bin), a RomFS name that is a prefix of a file's (/dir/two of
    # two.bin) and one that a file's name is a prefix of, and "+" lines that do not rise within an
    # anchor.
    printf '@ romfs /dir/empty.bin\n+1 A\n' >"$FIX/in-anempty.txt"
    printf '@ romfs /dir/two\n+1 A\n' >"$FIX/in-anprefix.txt"
    printf '@ romfs /dir/two.bin.x\n+1 A\n' >"$FIX/in-anlong.txt"
    printf '@ open /a\n+5 A\n+3 none\n' >"$FIX/in-annorise.txt"
    # The lines are as many as the file holds; a file of 16 MiB or more is refused. in-long.txt
    # has 60000 lines in 1.3 MB, past every small line limit.
    awk 'BEGIN { for (i = 1; i <= 60000; ++i) printf "%d %s CPAD %d -1\n", i, (i % 2 ? "A+B" : "none"), i % 150 }' >"$FIX/in-long.txt"
    head -c 16777216 /dev/zero | tr '\0' '#' >"$FIX/in-huge.txt"
    rm -f "$FIX/in-missing.txt"
    in_ok=1
    for bad in missing norise zero button twice plus space empty cpadbig cpadone cpadword cpadspace cpadsign touchx touchy touchone touchorder touchneg touchlong touchtail touchup touchup2 homebutton homeplus sleeptouch homecase hometwo homeafter homeback gyrobig gyrosmall gyrotwo gyrolong gyrosign gyroplus gyrospace gyroorder gyroafter gyrohome gyrocase gravbig gravsmall gravtwo gravlong gravsign gravplus gravorder gravafter gravhome gravcase huge anrel anabs anzero ankind anslash andir antwo anend annone-tree anempty-tree anprefix-tree anlong-tree annorise; do
      romfs_arg=""
      case $bad in
        missing|huge) want='cannot read the file, or it is not smaller than 16777216 bytes' ;;
        empty|anend) want='the script has no line, or ends with an anchor' ;;
        ankind|anslash|andir|antwo) want='an anchor is not "@ open /<name>" or "@ romfs /<path>"' ;;
        anempty-tree|anprefix-tree|anlong-tree)
          case $bad in anempty-tree) f=/dir/empty.bin ;; anprefix-tree) f=/dir/two ;; *) f=/dir/two.bin.x ;; esac
          want="the RomFS has no file $f with data"
          romfs_arg="$FIX/guest/romfs-tree.bin:$(cat "$FIX/guest/romfs-tree.range")" ;;
        annone-tree) want='the RomFS has no file /dir/four.bin with data'
          romfs_arg="$FIX/guest/romfs-tree.bin:$(cat "$FIX/guest/romfs-tree.range")" ;;
        *) want='a line is not "<frame> <buttons>" with rising frames, or "+<frames> <buttons>" after an anchor' ;;
      esac
      set +e
      if [ -n "$romfs_arg" ]; then
        sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --input-script "$FIX/in-${bad%-tree}.txt" --romfs "$romfs_arg" >"$FIX/guest-badinput.txt" 2>&1; g11=$?
      else
        sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --input-script "$FIX/in-$bad.txt" >"$FIX/guest-badinput.txt" 2>&1; g11=$?
      fi
      set -e
      if [ "$g11" -ne 2 ] || [ "$(grep -a '^guest: FAIL' "$FIX/guest-badinput.txt")" != "guest: FAIL input-script: $want" ] ||
         grep -q '^guest: enter' "$FIX/guest-badinput.txt"; then
        echo "FAIL: guest accepted --input-script '$bad' (exit $g11)"; tail -2 "$FIX/guest-badinput.txt"; in_ok=0; fail=1
      fi
    done
    set +e
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --input-script "$FIX/in-ok.txt" --input-script "$FIX/in-ok.txt" >"$FIX/guest-twoinput.txt" 2>&1; g12=$?
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --input-script "$FIX/in-ok.txt" >"$FIX/guest-input-smoke.txt" 2>&1; g13=$?
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --input-script "$FIX/in-long.txt" >"$FIX/guest-input-long.txt" 2>&1; g13l=$?
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --input-script "$FIX/in-rec.txt" >"$FIX/guest-input-rec.txt" 2>&1; g13r=$?
    set -e
    if [ "$in_ok" -eq 1 ] && [ "$g12" -eq 2 ] && grep -q '^usage: guest <code.elf> \[--romfs' "$FIX/guest-twoinput.txt" &&
       ! grep -q '^guest: FAIL' "$FIX/guest-twoinput.txt" &&
       [ "$g13" -eq 0 ] && grep -q '^guest: EXIT ExitProcess$' "$FIX/guest-input-smoke.txt" &&
       [ "$g13l" -eq 0 ] && grep -q '^guest: EXIT ExitProcess$' "$FIX/guest-input-long.txt" &&
       [ "$g13r" -eq 0 ] && grep -q '^guest: EXIT ExitProcess$' "$FIX/guest-input-rec.txt"; then
      echo "ok:   guest refuses a bad or second --input-script (malformed GYRO/GRAV and HOME/SLEEP included) and runs with a good one, 60000 lines long, and one with TOUCH up, HOME/SLEEP and anchors"
    else
      echo "FAIL: guest --input-script option (exit $g12, $g13, $g13l, $g13r)"; tail -n 2 "$FIX/guest-twoinput.txt" "$FIX/guest-input-smoke.txt" "$FIX/guest-input-long.txt" "$FIX/guest-input-rec.txt"; fail=1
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
    # The audio frames on the virtual clock. The line before END counts them: those due before
    # the VBlank pair after the last frame (the formulas in f_dsp_frame.c): 207 for --frames 60,
    # 4094 for --frames 1200.
    for case in "f_dsp_frame|207" "f_dsp_frame_count|4094"; do
      tname=${case%%|*}; want=${case#*|}
      if [ "$(grep -a '^dsp: ' "$FIX/guest-$tname.txt")" = "dsp: $want audio frames" ]; then
        echo "ok:   guest program $tname raises $want audio frames on the virtual clock"
      else
        echo "FAIL: $tname: want 'dsp: $want audio frames', got '$(grep -a '^dsp: ' "$FIX/guest-$tname.txt")'"; fail=1
      fi
    done
    # The gyroscope and gravity logs name where a turn or gravity starts or stops, not every
    # change while it is held (f_hid_five_events holds its turn over a HOME, changes at 4 and
    # stops at 5).
    grav_log=$(grep -a '^guest: input frame [0-9]* gravity ' "$FIX/guest-f_hid_accel_gravity.txt" | tr '\n' '|')
    gyro_disable_log=$(grep -a '^guest: input frame [0-9]* gyro ' "$FIX/guest-f_hid_gyro_disable.txt" | tr '\n' '|')
    five_gyro_log=$(grep -a '^guest: input frame [0-9]* gyro ' "$FIX/guest-f_hid_five_events.txt" | tr '\n' '|')
    if [ "$grav_log" = "guest: input frame 1 gravity 100 -200 300|guest: input frame 5 gravity 0 0 0|guest: input frame 8 gravity -32767 32767 1|" ] &&
       [ "$gyro_disable_log" = "guest: input frame 1 gyro 327680 0 0|" ] &&
       [ "$five_gyro_log" = "guest: input frame 2 gyro 65536 -1 7|guest: input frame 5 gyro 0 0 0|" ] &&
       grep -aqx 'guest: input frame 10671 gyro 0 0 0' "$FIX/guest-f_hid_gyro_ring.txt" &&
       grep -aqx 'guest: input frame 10761 gyro 1441792 0 0' "$FIX/guest-f_hid_gyro_ring.txt"; then
      echo "ok:   gyroscope and gravity log lines name where the turn or gravity starts and stops"
    else
      echo "FAIL: gyroscope or gravity log lines:"
      grep -a '^guest: input frame [0-9]* \(gyro\|gravity\) ' "$FIX/guest-f_hid_accel_gravity.txt" "$FIX/guest-f_hid_gyro_disable.txt" "$FIX/guest-f_hid_five_events.txt" | head -8
      grep -a '^guest: input frame \(10671\|10761\) gyro ' "$FIX/guest-f_hid_gyro_ring.txt"; fail=1
    fi
    # The anchor log of f_input_anchor: its three anchors at the frames its own requests name,
    # once each; f_input_anchor_miss reports its unseen anchor before END, and no other f_
    # program prints an unseen-anchor line.
    if [ "$(grep -a '^guest: input anchor' "$FIX/guest-f_input_anchor.txt" | tr '\n' '|')" = "guest: input anchor 1 open /anchor.bin at frame 6|guest: input anchor 2 romfs /dir/three.bin at frame 14|guest: input anchor 3 romfs /one.bin at frame 22|" ]; then
      echo "ok:   guest program f_input_anchor names its three anchors at frames 6, 14 and 22"
    else
      echo "FAIL: f_input_anchor's anchor lines:"; grep -a '^guest: input anchor' "$FIX/guest-f_input_anchor.txt"; fail=1
    fi
    unseen_programs=$(for log in "$FIX"/guest-f_*.txt; do
      if grep -aq 'never seen' "$log"; then basename "$log"; fi
    done | tr '\n' ' ')
    if [ "$(grep -a '^guest: input anchor' "$FIX/guest-f_input_anchor_miss.txt")" = "guest: input anchor 1 open /never.bin never seen; 1 script lines not held" ] &&
       ! grep -aq 'never seen' "$FIX/guest-f_input_anchor.txt" &&
       [ "$unseen_programs" = "guest-f_input_anchor_miss.txt " ]; then
      echo "ok:   guest program f_input_anchor_miss names the anchor that never came, and only it does"
    else
      echo "FAIL: f_input_anchor_miss's anchor line or the unseen-anchor programs ($unseen_programs):"
      grep -a '^guest: input anchor' "$FIX/guest-f_input_anchor_miss.txt"; fail=1
    fi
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
      if [ "$tname" = t_fs_save_write_new ]; then
        if python3 - "$FIX/guest-save-$tname/savedata/new.bin" <<'PY'
import os, sys
p = sys.argv[1]
if not os.path.isfile(p):
    sys.exit(1)
sys.exit(0 if open(p, "rb").read() == bytes((1, 2, 3, 0x44)) else 1)
PY
        then
          echo "ok:   guest test fs_save_write_new leaves savedata/new.bin with the 4 written bytes"
        else
          echo "FAIL: t_fs_save_write_new left no matching savedata/new.bin"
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
      if [ "$tname" = t_fs_save_format ]; then
        savedata=$FIX/guest-save-$tname/savedata
        if [ "$(cd "$savedata" && find . | LC_ALL=C sort | tr '\n' ' ')" = ". ./last.bin " ]; then
          echo "ok:   guest test fs_save_format leaves only what was written after the formats"
        else
          echo "FAIL: t_fs_save_format left other files in savedata/"
          ls -laR "$savedata" 2>&1 || true; fail=1
        fi
      fi
      if [ "$tname" = t_fs_save_delete_dir ]; then
        savedata=$FIX/guest-save-$tname/savedata
        if [ "$(cd "$savedata" && find . | LC_ALL=C sort | tr '\n' ' ')" = ". ./other ./other/two.bin " ]; then
          echo "ok:   guest test fs_save_delete_dir leaves the other slot and nothing else"
        else
          echo "FAIL: t_fs_save_delete_dir left other files in savedata/"
          ls -laR "$savedata" 2>&1 || true; fail=1
        fi
      fi
      if [ "$tname" = t_fs_save_existing ]; then
        savedata=$FIX/guest-save-$tname/savedata
        if [ "$(cd "$savedata" && find . -type f | LC_ALL=C sort | xargs cat)" = "first planted file
the second
at the root" ] && [ "$(cd "$savedata" && find . | LC_ALL=C sort | tr '\n' ' ')" = ". ./kept ./kept/one.bin ./kept/two.bin ./root.bin " ]; then
          echo "ok:   guest test fs_save_existing leaves the planted save as it was"
        else
          echo "FAIL: t_fs_save_existing changed the planted save"
          ls -laR "$savedata" 2>&1 || true; fail=1
        fi
      fi
      if [ "$tname" = t_fs_save_dir ]; then
        savedata=$FIX/guest-save-$tname/savedata
        if [ -d "$savedata/sav" ] && [ -f "$savedata/sav/data.bin" ] &&
           [ "$(ls "$savedata" | tr '\n' ' ')" = "sav " ]; then
          echo "ok:   guest test fs_save_dir leaves savedata/sav/data.bin and no file beside it"
        else
          echo "FAIL: t_fs_save_dir left no savedata/sav/data.bin"
          ls -la "$savedata" "$savedata/sav" 2>&1 || true; fail=1
        fi
      fi
    done
    # The DSP's mixer. The tones in tests/guest/dsp_mix_tones.h are what tests/guest/dsp_mix.py
    # makes (our own encoder); each t_dsp_mix_* program runs again with --audio-out, its file
    # must be what dsp_mix.py's model of the same frames makes, and its log must be the one of
    # the run without the option. A file that cannot be made is refused.
    if python3 tests/guest/dsp_mix.py header - | cmp -s - tests/guest/dsp_mix_tones.h; then
      echo "ok:   tests/guest/dsp_mix_tones.h is what tests/guest/dsp_mix.py makes"
    else
      echo "FAIL: tests/guest/dsp_mix_tones.h differs from 'python3 tests/guest/dsp_mix.py header -'"; fail=1
    fi
    for tname in t_dsp_mix_pcm t_dsp_mix_adpcm t_dsp_mix_aux t_dsp_mix_aux_master t_dsp_mix_filter t_dsp_mix_filter_edge; do
      rm -f "$FIX/$tname.wav"
      set +e
      sh tools/run-guest.sh "$FIX/guest/$tname.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$FIX/guest-save-$tname" --audio-out "$FIX/$tname.wav" >"$FIX/guest-$tname-wav.txt" 2>&1; arc=$?
      python3 tests/guest/dsp_mix.py check "$tname" "$FIX/$tname.wav" >"$FIX/dsp-mix-$tname.txt" 2>&1; mrc=$?
      set -e
      if [ "$arc" -eq 0 ] && [ "$mrc" -eq 0 ] && cmp -s "$FIX/guest-$tname-wav.txt" "$FIX/guest-$tname.txt"; then
        echo "ok:   --audio-out of $tname is the model's mix, and the log is unchanged ($(cat "$FIX/dsp-mix-$tname.txt"))"
      else
        echo "FAIL: --audio-out of $tname (exit $arc, model $mrc):"; cat "$FIX/dsp-mix-$tname.txt"
        cmp "$FIX/guest-$tname-wav.txt" "$FIX/guest-$tname.txt" | head -2; fail=1
      fi
    done
    set +e
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --audio-out "$FIX/no-such-dir/a.wav" >"$FIX/guest-badwav.txt" 2>&1; g15=$?
    set -e
    if [ "$g15" -eq 2 ] && grep -q '^guest: FAIL audio-out: cannot create the file$' "$FIX/guest-badwav.txt" &&
       ! grep -q '^guest: enter' "$FIX/guest-badwav.txt"; then
      echo "ok:   guest refuses an --audio-out file it cannot create"
    else
      echo "FAIL: guest accepted an --audio-out file it cannot create (exit $g15)"; tail -2 "$FIX/guest-badwav.txt"; fail=1
    fi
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
    # A format stopped by a link out of the save directory deletes nothing, in it or outside.
    for tname in s_fs_format_link s_fs_format_sub_link; do
      d=$FIX/guest-save-$tname
      if [ "$(cat "$d/outside/kept.txt" 2>/dev/null)" = outside ] &&
         [ -f "$d/savedata/root.bin" ] && [ -f "$d/savedata/kept/one.bin" ]; then
        echo "ok:   guest program $tname left the saves and the directory outside as they were"
      else
        echo "FAIL: $tname deleted something:"; ls -laR "$d" 2>&1 || true; fail=1
      fi
    done
    # c_<name>.c: a program that writes memory the game may only read (VRAM) or a page the game
    # freed, or reads through null. The host must kill it (SIGSEGV: exit 139) after its line
    # "debug: VRAM read", before any PASS. The kill comes after exactly one named line,
    # "guest: STOP data abort at pc 0x<8 digits> (guest code), address 0x<8 digits>, ..."
    # (svc.cpp on_fatal); a first line "// expect-stop: <text>", if there is one, must be on it
    # too. tests/guest/c_<name>.input, if there is one, is passed as --input-script. No core file:
    # qemu would write one into the working directory.
    abort_re='^guest: STOP data abort at pc 0x[0-9a-f]\{8\} (guest code), address 0x[0-9a-f]\{8\}, lr 0x[0-9a-f]\{8\}, thread slot [0-9]* (SIGSEGV)$'
    rm -f "$FIX"/guest-c_*.rc
    for src in tests/guest/c_*.c; do
      [ -e "$src" ] || continue
      tname=$(basename "$src" .c)
      sh tests/guest/run-one.sh "$tname" || { echo "FAIL: tests/guest/run-one.sh failed for $tname"; fail=1; }
      want=$(sed -n '1s|^// expect-stop: ||p' "$src")
      grc=$(cat "$FIX/guest-$tname.rc" 2>/dev/null || echo missing)
      stopline=$(grep -a '^guest: STOP ' "$FIX/guest-$tname.txt" | head -n 1)
      # A line "// expect-pc-in: <function>" names the function the faulting instruction is in;
      # the line's pc must lie inside it (tests/guest/pc-in-symbol.py), so a pc that is lr or
      # another guest address is refused.
      pcin=$(sed -n 's|^// expect-pc-in: ||p' "$src" | head -n 1)
      linepc=$(printf '%s\n' "$stopline" | sed -n 's|^guest: STOP data abort at pc 0x\([0-9a-f]\{8\}\) .*|\1|p')
      if [ "$grc" -eq 139 ] && grep -aq '^debug: VRAM read$' "$FIX/guest-$tname.txt" &&
         [ "$(grep -ac '^guest: STOP ' "$FIX/guest-$tname.txt")" -eq 1 ] &&
         printf '%s\n' "$stopline" | grep -aq "$abort_re" &&
         { [ -z "$want" ] || printf '%s\n' "$stopline" | grep -aqF -- "$want"; } &&
         { [ -z "$pcin" ] || python3 -I tests/guest/pc-in-symbol.py "$FIX/guest/$tname.elf" "$pcin" "${linepc:-0}"; } &&
         ! grep -aq '^debug: PASS\|^debug: FAIL' "$FIX/guest-$tname.txt"; then
        echo "ok:   guest program $tname is killed as it must be, after its data abort line"
      else
        echo "FAIL: $tname was not killed by a named data abort (exit $grc):"
        echo "      expected a STOP line containing: ${want:-data abort ... (guest code)}"
        echo "      actual STOP line:                ${stopline:-<none>}"
        tail -5 "$FIX/guest-$tname.txt"; fail=1
      fi
    done
    # --capture, --measure and --title: bad values and duplicates are refused before the guest
    # starts; --title eur supplies the EUR row for an image without one, and no capture or measure
    # output appears without the matching option.
    rm -rf "$FIX/cap-bad" "$FIX/cap-bad2"
    set +e
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --capture "" >"$FIX/guest-cap-empty.txt" 2>&1; ce=$?
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --capture "$FIX/cap-bad" --capture "$FIX/cap-bad2" >"$FIX/guest-cap-two.txt" 2>&1; ct=$?
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --measure 0 >"$FIX/guest-measure-zero.txt" 2>&1; mz=$?
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --measure 100001 >"$FIX/guest-measure-big.txt" 2>&1; mb=$?
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --measure 1 --measure 2 >"$FIX/guest-measure-two.txt" 2>&1; mt=$?
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --measure 1 >"$FIX/guest-measure-smoke.txt" 2>&1; ms=$?
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --title aus >"$FIX/guest-title-bad.txt" 2>&1; tb=$?
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --title eur --title eur >"$FIX/guest-title-two.txt" 2>&1; tt=$?
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --title eur >"$FIX/guest-title-eur.txt" 2>&1; te=$?
    set -e
    if [ "$ce" -eq 2 ] && grep -aqx 'guest: FAIL capture: the directory name is empty' "$FIX/guest-cap-empty.txt" &&
       [ "$ct" -eq 2 ] && grep -q '^usage: guest <code.elf> \[--romfs' "$FIX/guest-cap-two.txt" &&
       ! grep -q '^guest: enter' "$FIX/guest-cap-empty.txt" "$FIX/guest-cap-two.txt" && [ ! -e "$FIX/cap-bad" ]; then
      echo "ok:   guest refuses an empty --capture and a second one"
    else
      echo "FAIL: guest accepted a bad --capture (exit $ce, $ct)"; tail -n 2 "$FIX/guest-cap-empty.txt" "$FIX/guest-cap-two.txt"; fail=1
    fi
    if [ "$mz" -eq 2 ] && grep -aqx 'guest: FAIL measure: not a number of frames from 1 to 100000' "$FIX/guest-measure-zero.txt" &&
       [ "$mb" -eq 2 ] && grep -aqx 'guest: FAIL measure: not a number of frames from 1 to 100000' "$FIX/guest-measure-big.txt" &&
       [ "$mt" -eq 2 ] && grep -q '^usage: guest <code.elf> \[--romfs' "$FIX/guest-measure-two.txt" &&
       ! grep -q '^guest: enter' "$FIX/guest-measure-zero.txt" "$FIX/guest-measure-big.txt" "$FIX/guest-measure-two.txt" &&
       [ "$ms" -eq 0 ] && grep -aqx 'guest: EXIT ExitProcess' "$FIX/guest-measure-smoke.txt" &&
       ! grep -aq 'MEASURE\|STALL' "$FIX/guest-measure-smoke.txt"; then
      echo "ok:   guest refuses a bad or second --measure, and --measure without --capture prints nothing"
    else
      echo "FAIL: guest --measure option (exit $mz, $mb, $mt, $ms)"; tail -n 2 "$FIX/guest-measure-zero.txt" "$FIX/guest-measure-big.txt" "$FIX/guest-measure-two.txt" "$FIX/guest-measure-smoke.txt"; fail=1
    fi
    if [ "$tb" -eq 2 ] && grep -aqx 'guest: FAIL title: no row is named aus (eur)' "$FIX/guest-title-bad.txt" &&
       [ "$tt" -eq 2 ] && grep -q '^usage: guest <code.elf> \[--romfs' "$FIX/guest-title-two.txt" &&
       ! grep -q '^guest: enter' "$FIX/guest-title-bad.txt" "$FIX/guest-title-two.txt" &&
       [ "$te" -eq 0 ] && grep -aqx 'guest: title Samus Returns EUR' "$FIX/guest-title-eur.txt" &&
       grep -aqx 'guest: EXIT ExitProcess' "$FIX/guest-title-eur.txt"; then
      echo "ok:   --title eur names the title row for an image without one; an unknown or second --title is refused"
    else
      echo "FAIL: guest --title option (exit $tb, $tt, $te)"; tail -n 2 "$FIX/guest-title-bad.txt" "$FIX/guest-title-two.txt" "$FIX/guest-title-eur.txt"; fail=1
    fi
    # --language: a valid code reaches cfg:u's language block (offered codes from the EUR row,
    # any other a-z code falls back to English); malformed codes and a duplicate are refused
    # before the guest starts. --lever: decimal masks with known bits only, once, and the two
    # levers are not implemented in this port, so they are refused by name before entering.
    lang_ok=1
    for bad in EN e "" fr-FR abcdefghi; do
      set +e
      sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --language "$bad" >"$FIX/guest-language-bad.txt" 2>&1; g21=$?
      set -e
      if [ "$g21" -ne 2 ] || grep -q '^guest: enter' "$FIX/guest-language-bad.txt" ||
         [ "$(grep -a '^guest: FAIL' "$FIX/guest-language-bad.txt")" != "guest: FAIL language: $bad is not a language code (2 to 8 letters a-z)" ]; then
        echo "FAIL: guest --language '$bad' (exit $g21)"; tail -n 1 "$FIX/guest-language-bad.txt"; lang_ok=0; fail=1
      fi
    done
    mkdir -p "$FIX/guest-save-t_cfg_language"
    for pair in en:1 de:3 nl:8 ja:1; do
      code=${pair%%:*} want=${pair#*:}
      set +e
      sh tools/run-guest.sh "$FIX/guest/t_cfg_language.elf" 30 "$FIX/guest/guest" --title eur --language "$code" --save-dir "$FIX/guest-save-t_cfg_language" >"$FIX/guest-language-$code.txt" 2>&1; gl=$?
      set -e
      if [ "$gl" -ne 0 ] || ! grep -aqx "debug: cfg_language $want" "$FIX/guest-language-$code.txt" ||
         ! grep -aqx 'debug: PASS cfg_language' "$FIX/guest-language-$code.txt"; then
        echo "FAIL: guest --language $code (exit $gl, expected $want)"; tail -n 3 "$FIX/guest-language-$code.txt"; lang_ok=0; fail=1
      fi
    done
    set +e
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --language abcdefgh >"$FIX/guest-language-8.txt" 2>&1; g22=$?
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --language en --language en >"$FIX/guest-language-two.txt" 2>&1; g23=$?
    set -e
    if [ "$g22" -ne 0 ] || [ "$g23" -ne 2 ] || ! grep -q '^usage: guest <code.elf>' "$FIX/guest-language-two.txt"; then
      echo "FAIL: guest --language abcdefgh / twice (exit $g22, $g23)"; tail -n 1 "$FIX/guest-language-8.txt" "$FIX/guest-language-two.txt"; lang_ok=0; fail=1
    fi
    [ "$lang_ok" -eq 1 ] && echo "ok:   --language reaches cfg:u (en 1, de 3, nl 8, ja falls back to 1); malformed or second --language refused"
    lv_ok=1
    for bad in 12x "" 1000000000 -1 536870912 4294967296; do
      set +e
      sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --lever "$bad" >"$FIX/guest-badlever.txt" 2>&1; g8=$?
      set -e
      case "$bad" in 536870912) want='a bit no lever has' ;; *) want='not a whole number from 0 to 999999999' ;; esac
      if [ "$g8" -ne 2 ] || [ "$(grep -a '^guest: FAIL' "$FIX/guest-badlever.txt")" != "guest: FAIL lever: $want" ] ||
         grep -q '^guest: enter' "$FIX/guest-badlever.txt"; then
        echo "FAIL: guest accepted --lever '$bad' (exit $g8)"; tail -n 2 "$FIX/guest-badlever.txt"; lv_ok=0; fail=1
      fi
    done
    set +e
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --lever 0 --lever 0 >"$FIX/guest-twolever.txt" 2>&1; g9=$?
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --lever 0 >"$FIX/guest-lever-smoke.txt" 2>&1; g10=$?
    set -e
    if [ "$lv_ok" -eq 1 ] && [ "$g9" -eq 2 ] && grep -q '^usage: guest <code.elf> \[--romfs' "$FIX/guest-twolever.txt" &&
       [ "$g10" -eq 0 ] && grep -aqx 'guest: EXIT ExitProcess' "$FIX/guest-lever-smoke.txt"; then
      echo "ok:   guest refuses a malformed, unnamed-bit or second --lever, and accepts 0"
    else
      echo "FAIL: guest --lever option (exit $g9, $g10)"; tail -n 2 "$FIX/guest-twolever.txt" "$FIX/guest-lever-smoke.txt"; fail=1
    fi
    lv_ok=1
    for lv in "4:divider 1" "8:panel"; do
      bit=${lv%%:*} what=${lv#*:}
      set +e
      sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --lever "$bit" >"$FIX/guest-lever-unknown.txt" 2>&1; ga=$?
      sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --lever "$bit" --title eur >"$FIX/guest-lever-words.txt" 2>&1; gb=$?
      set -e
      if [ "$ga" -ne 2 ] || grep -q '^guest: enter' "$FIX/guest-lever-unknown.txt" ||
         ! grep -a '^guest: FAIL' "$FIX/guest-lever-unknown.txt" |
           grep -Eqx "guest: FAIL lever: $what: image 0x[0-9a-f]{16} is not a known title \(runtime/guest/title.cpp\)" ||
         [ "$gb" -ne 2 ] || grep -q '^guest: enter' "$FIX/guest-lever-words.txt" ||
         [ "$(grep -a '^guest: FAIL' "$FIX/guest-lever-words.txt")" != "guest: FAIL lever: $what: not implemented for Samus Returns EUR (runtime/guest/title.cpp)" ]; then
        echo "FAIL: guest --lever $bit on smoke.elf (exit $ga without a row, $gb as eur)"
        tail -n 1 "$FIX/guest-lever-unknown.txt" "$FIX/guest-lever-words.txt"; lv_ok=0; fail=1
      fi
    done
    [ "$lv_ok" -eq 1 ] && echo "ok:   --lever divider 1 and panel are refused by name: an image without a row by its hash, and this port's unimplemented levers for this title's row"
    # --capture records what f_hid_no_input sent into five framebuffer-info frames, the same bytes
    # in two runs, and adds only its own log line.
    rm -rf "$FIX/cap-a" "$FIX/cap-b" "$FIX/cap-e" "$FIX/cap-f"
    set +e
    for c in a b; do
      sh tools/run-guest.sh "$FIX/guest/f_hid_no_input.elf" 30 "$FIX/guest/guest" --title eur --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 4 --capture "$FIX/cap-$c" >"$FIX/guest-cap-$c.txt" 2>&1
      echo $? >"$FIX/guest-cap-$c.code"
    done
    for c in e f; do
      sh tools/run-guest.sh "$FIX/guest/f_capture.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 3 --capture "$FIX/cap-$c" >"$FIX/guest-cap-$c.txt" 2>&1
      echo $? >"$FIX/guest-cap-$c.code"
    done
    set -e
    if [ "$(cat "$FIX/guest-cap-a.code")" -eq 4 ] && [ "$(grep -ac '^guest: capture ' "$FIX/guest-cap-a.txt")" -eq 1 ] &&
       grep -aqx "guest: capture $FIX/cap-a" "$FIX/guest-cap-a.txt" &&
       grep -av '^guest: capture ' "$FIX/guest-cap-a.txt" | cmp -s - "$FIX/guest-f_hid_no_input.txt"; then
      echo "ok:   guest --capture adds one line to the log and changes nothing else"
    else
      echo "FAIL: guest --capture changed the run (exit $(cat "$FIX/guest-cap-a.code")):"; tail -3 "$FIX/guest-cap-a.txt"; fail=1
    fi
    if [ "$(cat "$FIX/guest-cap-b.code")" -eq 4 ] && [ "$(head -c 7 "$FIX/cap-a/capture.bin")" = PICACAP ] &&
       [ "$(wc -c <"$FIX/cap-a/index.bin")" -eq 96 ] &&
       cmp -s "$FIX/cap-a/capture.bin" "$FIX/cap-b/capture.bin" && cmp -s "$FIX/cap-a/index.bin" "$FIX/cap-b/index.bin"; then
      echo "ok:   two captured runs write the same recording of frames 0-4"
    else
      echo "FAIL: the two captured runs of f_hid_no_input differ or are not frames 0-4"; fail=1
    fi
    python3 tests/capture-check.py "$FIX/cap-e" --synthetic >"$FIX/capture-check-e.txt" 2>&1
    python3 tests/capture-check.py "$FIX/cap-a" >"$FIX/capture-check-a.txt" 2>&1
    if [ "$(cat "$FIX/guest-cap-e.code")" -eq 4 ] && [ "$(cat "$FIX/guest-cap-f.code")" -eq 4 ] &&
       cmp -s "$FIX/cap-e/capture.bin" "$FIX/cap-f/capture.bin" && cmp -s "$FIX/cap-e/index.bin" "$FIX/cap-f/index.bin" &&
       grep -qx 'CAPTURE CHECK: PASS 4 frames, 24 records' "$FIX/capture-check-e.txt"; then
      echo "ok:   the capture holds what f_capture sent, field by field, the same in two runs"
    else
      echo "FAIL: the capture of f_capture (exit $(cat "$FIX/guest-cap-e.code")):"; cat "$FIX/capture-check-e.txt"; fail=1
    fi
    # GSP's load at a VBlank pair: FBLOAD before the frame's closing FBINFO, the flag cleared.
    rm -rf "$FIX/cap-l"
    set +e
    sh tools/run-guest.sh "$FIX/guest/f_capture_fbload.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 3 --capture "$FIX/cap-l" >"$FIX/guest-cap-l.txt" 2>&1
    echo $? >"$FIX/guest-cap-l.code"
    set -e
    python3 tests/capture-check.py "$FIX/cap-l" --fbload >"$FIX/capture-check-l.txt" 2>&1
    if [ "$(cat "$FIX/guest-cap-l.code")" -eq 4 ] &&
       grep -qx 'CAPTURE CHECK: PASS 4 frames, 6 records' "$FIX/capture-check-l.txt"; then
      echo "ok:   a VBlank pair records GSP's framebuffer info load (FBLOAD) and clears the flag"
    else
      echo "FAIL: the capture of f_capture_fbload (exit $(cat "$FIX/guest-cap-l.code")):"; cat "$FIX/capture-check-l.txt"; tail -3 "$FIX/guest-cap-l.txt"; fail=1
    fi
    if grep -qx 'CAPTURE CHECK: PASS 5 frames, 5 records' "$FIX/capture-check-a.txt"; then
      echo "ok:   the capture of a program that draws nothing is five framebuffer-info frames"
    else
      echo "FAIL: the capture of f_hid_no_input:"; cat "$FIX/capture-check-a.txt"; fail=1
    fi
    set +e
    "$BUILD/pica-replay" replay "$FIX/cap-e" >"$FIX/replay-cap-e.txt" 2>&1; rc=$?
    set -e
    # Its DisplayTransfer's FBINFO has both flags clear, so no screen is loaded there
    # (replay.cpp load_screens), and the replay goes on to frame 1's list.
    if [ "$rc" -eq 3 ] && [ "$(tail -n 1 "$FIX/replay-cap-e.txt")" = "pica: STOP list without FINALIZE frame 1" ]; then
      echo "ok:   pica-replay replays f_capture's recording through its DisplayTransfer"
    else
      echo "FAIL: pica-replay on f_capture's recording (exit $rc):"; sed 's/^/      /' "$FIX/replay-cap-e.txt"; fail=1
    fi
    # The capture rebuilds the guest's linear heap at each command (edge pages, blocks, halves).
    rm -rf "$FIX/cap-h" "$FIX/cap-he"
    set +e
    sh tools/run-guest.sh "$FIX/guest/f_capture_heap.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 3 --capture "$FIX/cap-h" >"$FIX/guest-cap-h.txt" 2>&1; ch=$?
    python3 tests/capture-heap-check.py heap "$FIX/cap-h" >"$FIX/capture-heap-h.txt" 2>&1
    sh tools/run-guest.sh "$FIX/guest/f_capture_heap_edge.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 3 --capture "$FIX/cap-he" >"$FIX/guest-cap-he.txt" 2>&1; che=$?
    python3 tests/capture-heap-edge-check.py "$FIX/cap-he" >"$FIX/capture-heap-edge.txt" 2>&1
    rm -rf "$FIX/cap-fl"
    sh tools/run-guest.sh "$FIX/guest/f_capture_flush.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 4 --capture "$FIX/cap-fl" >"$FIX/guest-cap-fl.txt" 2>&1; cfl=$?
    python3 tests/capture-flush-check.py "$FIX/cap-fl" >"$FIX/capture-flush.txt" 2>&1
    rm -rf "$FIX/cap-fs"
    sh tools/run-guest.sh "$FIX/guest/f_capture_flush_skip.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 3 --capture "$FIX/cap-fs" --measure 1 >"$FIX/guest-cap-fs.txt" 2>&1; cfs=$?
    python3 tests/capture-flush-skip-check.py "$FIX/cap-fs" "$FIX/guest-cap-fs.txt" >"$FIX/capture-flush-skip.txt" 2>&1
    set -e
    if [ "$ch" -eq 4 ] && grep -qx 'CAPTURE HEAP: PASS 4 frames, the model equals the guest heap at 3 commands' "$FIX/capture-heap-h.txt"; then
      echo "ok:   the capture rebuilds the guest's linear heap at each command (edge pages, blocks, halves)"
    else
      echo "FAIL: the capture of f_capture_heap (exit $ch):"; cat "$FIX/capture-heap-h.txt"; fail=1
    fi
    if [ "$che" -eq 4 ] && grep -qx 'CAPTURE HEAP EDGE: PASS 4 frames, the model equals the guest heap at 3 commands' "$FIX/capture-heap-edge.txt"; then
      echo "ok:   the capture records a change in the first or last byte of a page and of a block"
    else
      echo "FAIL: the capture of f_capture_heap_edge (exit $che):"; cat "$FIX/capture-heap-edge.txt"; fail=1
    fi
    if [ "$cfl" -eq 4 ] && grep -qx 'CAPTURE FLUSH: PASS 5 frames, 3 heap records, the model equals the guest heap at 2 commands' "$FIX/capture-flush.txt"; then
      echo "ok:   a flush outside a GX command records nothing itself: the next command or the frame's end does"
    else
      echo "FAIL: the capture of f_capture_flush (exit $cfl):"; cat "$FIX/capture-flush.txt"; fail=1
    fi
    if [ "$cfs" -eq 4 ] && grep -q '^CAPTURE FLUSH SKIP: PASS ' "$FIX/capture-flush-skip.txt"; then
      echo "ok:   flushes compare no page, and the commands' compares make a full compare's records"
    else
      echo "FAIL: the capture of f_capture_flush_skip (exit $cfs):"; cat "$FIX/capture-flush-skip.txt"; fail=1
    fi
    # A killed run leaves whole frames: both files are flushed at every frame's end.
    rm -rf "$FIX/cap-k"
    set +e
    (ulimit -c 0; sh tools/run-guest.sh "$FIX/guest/c_capture_kill.elf" 30 "$FIX/guest/guest" --save-dir "$(mktemp -d)" --capture "$FIX/cap-k" >"$FIX/guest-cap-k.txt" 2>&1); ck=$?
    python3 tests/capture-heap-check.py killed "$FIX/cap-k" >"$FIX/capture-killed-k.txt" 2>&1
    set -e
    if [ "$ck" -eq 139 ] && grep -aq '^debug: VRAM read$' "$FIX/guest-cap-k.txt" &&
       ! grep -aq '^debug: PASS\|^debug: FAIL' "$FIX/guest-cap-k.txt" &&
       grep -a '^guest: STOP ' "$FIX/guest-cap-k.txt" | head -n 1 | grep -aq "$abort_re" &&
       grep -q '^CAPTURE KILLED: PASS ' "$FIX/capture-killed-k.txt"; then
      echo "ok:   a killed captured run leaves its finished frames whole on disk"
    else
      echo "FAIL: the capture of c_capture_kill (exit $ck):"; cat "$FIX/capture-killed-k.txt"; tail -n 3 "$FIX/guest-cap-k.txt"; fail=1
    fi
    # --measure names the write-fault handler's faults and time (FPSCR and d0-d15 kept across the
    # fault), per frame and over the block; and the DSP's time inside the game's: f_dsp_frame_count
    # under --capture --measure 100 makes audio frames from its start, every line's dsp time above
    # 0 and within the game's figure.
    rm -rf "$FIX/cap-mf" "$FIX/cap-mf2" "$FIX/cap-md"
    set +e
    GUEST_TEST_CAPTURE_PREDICT=off sh tools/run-guest.sh "$FIX/guest/f_measure_fault.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 4 --capture "$FIX/cap-mf" --measure 1 >"$FIX/guest-measure-fault.txt" 2>&1; mfr=$?
    GUEST_TEST_CAPTURE_PREDICT=off sh tools/run-guest.sh "$FIX/guest/f_measure_fault.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 4 --capture "$FIX/cap-mf2" --measure 2 >"$FIX/guest-measure-fault2.txt" 2>&1; mfr2=$?
    sh tools/run-guest.sh "$FIX/guest/f_dsp_frame_count.elf" 60 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 400 --capture "$FIX/cap-md" --measure 100 >"$FIX/guest-measure-dsp.txt" 2>&1; mdr=$?
    set -e
    mf_ok=$(python3 - "$FIX/guest-measure-fault.txt" <<'PY'
import re, sys
lines = [l for l in open(sys.argv[1], errors="replace") if l.startswith("guest: MEASURE frames ")]
pat = re.compile(r"([0-9.]+) write faults, .* \| in the game: dsp ([0-9.]+) ms per frame, the write-fault handler over the block: ([0-9]+) faults, ([0-9]+) us$")
got = [pat.search(l.rstrip("\n")) for l in lines]
ok = len(lines) == 3 and all(got)
if ok:
    faults = [int(m.group(3)) for m in got]
    us = [int(m.group(4)) for m in got]
    ok = faults == [1, 0, 0] and us[0] >= 1 and us[1] == 0 and us[2] == 0 and \
         all(float(m.group(1)) == f for m, f in zip(got, faults))
print(1 if ok else 0)
PY
)
    mf2_ok=0
    if [ "$mfr2" -eq 4 ] && grep -aq '^guest: MEASURE frames 1-2, .* 0\.5 write faults, .* the write-fault handler over the block: 1 faults, [1-9][0-9]* us$' "$FIX/guest-measure-fault2.txt"; then mf2_ok=1; fi
    md_ok=$(python3 - "$FIX/guest-measure-dsp.txt" <<'PY'
import re, sys
lines = [l.rstrip("\n") for l in open(sys.argv[1], errors="replace") if l.startswith("guest: MEASURE frames ")]
pat = re.compile(r"\| game ([0-9.]+) \|.* \| in the game: dsp ([0-9.]+) ms per frame, the write-fault handler over the block: ([0-9]+) faults, ([0-9]+) us$")
got = [pat.search(l) for l in lines]
print(1 if len(lines) == 3 and all(got) and all(0 < float(m.group(2)) <= float(m.group(1)) for m in got) else 0)
PY
)
    if [ "$mfr" -eq 4 ] && grep -aqx 'debug: PASS measure_fault' "$FIX/guest-measure-fault.txt" && [ "$mf_ok" = 1 ] && [ "$mf2_ok" = 1 ] &&
       [ "$mdr" -eq 4 ] && [ "$md_ok" = 1 ]; then
      echo "ok:   --measure names the write-fault handler's faults and time (FPSCR and d0-d15 kept across the fault) and the DSP's time inside the game's"
    else
      echo "FAIL: --measure's dsp and fault times (exit $mfr, $mfr2, $mdr):"; grep -a '^guest: MEASURE\|^debug:' "$FIX/guest-measure-fault.txt" "$FIX/guest-measure-fault2.txt" "$FIX/guest-measure-dsp.txt" | tail -n 8; fail=1
    fi
    # --measure's second line counts the faults' shape and the re-guard; without --measure no
    # MEASURE line is printed at all.
    rm -rf "$FIX/cap-ms" "$FIX/cap-ms0"
    set +e
    GUEST_TEST_CAPTURE_PREDICT=off sh tools/run-guest.sh "$FIX/guest/f_measure_shape.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 4 --capture "$FIX/cap-ms" --measure 1 >"$FIX/guest-measure-shape.txt" 2>&1; msr=$?
    sh tools/run-guest.sh "$FIX/guest/f_measure_shape.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 4 --capture "$FIX/cap-ms0" >"$FIX/guest-measure-shape0.txt" 2>&1; ms0r=$?
    set -e
    ms_ok=$(python3 - "$FIX/guest-measure-shape.txt" <<'PY'
import re, sys
lines = [l.rstrip("\n") for l in open(sys.argv[1], errors="replace") if l.startswith("guest: MEASURE faults ")]
pat = re.compile(r"frames (\d+)-(\d+), per frame: ([0-9.]+) faults, ([0-9.]+) distinct pages, ([0-9.]+) re-faults, "
                 r"([0-9.]+) adjacent to an earlier page \| hot pages ([0-9.]+) of those ([0-9.]+) \(([0-9.]+)%\) \| "
                 r"re-guard per frame: ([0-9.]+) mprotect calls, ([0-9.]+) pages, ([0-9.]+) multi-page, "
                 r"([0-9.]+) bridgeable, ([0-9.]+) ms \(([0-9.]+) us a call\)$")
got = [pat.search(l) for l in lines]
want = [  # faults distinct refaults adjacent hot calls pages multi bridge
    (2, 1, 1, 0, 0, 1, 8, 1, 0),
    (2, 2, 0, 0, 1, 2, 16, 2, 0),
    (0, 0, 0, 0, 0, 0, 0, 0, 0)]
ok = len(lines) == 3 and all(got)
if ok:
    for m, w in zip(got, want):
        g = tuple(float(m.group(k)) for k in (3, 4, 5, 6, 7, 10, 11, 12, 13))
        ok = ok and g == tuple(float(x) for x in w)
    ok = ok and float(got[1].group(9)) == 50.0 and float(got[1].group(14)) > 0
print(1 if ok else 0)
PY
)
    if [ "$msr" -eq 4 ] && grep -aqx 'debug: PASS measure_shape' "$FIX/guest-measure-shape.txt" && [ "$ms_ok" = 1 ] &&
       [ "$ms0r" -eq 4 ] && ! grep -aq 'MEASURE' "$FIX/guest-measure-shape0.txt"; then
      echo "ok:   --measure counts the faults' shape (re-faults, distinct, adjacent, hot pages) and the re-guard's mprotect calls; nothing without --measure"
    else
      echo "FAIL: --measure's fault shape (exit $msr, $ms0r, counts $ms_ok):"; grep -a '^guest: MEASURE faults\|^debug:' "$FIX/guest-measure-shape.txt" | tail -n 5; fail=1
    fi
    # --lever 256, the write tracking's counters (capture_shape.h): a calibration line, the kernel
    # line and a report per 100 frames; the recording is that of the run without it.
    rm -rf "$FIX/cap-tr"
    set +e
    sh tools/run-guest.sh "$FIX/guest/f_dsp_frame_count.elf" 60 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 400 --capture "$FIX/cap-tr" --lever 256 >"$FIX/guest-track.txt" 2>&1; trr=$?
    set -e
    if [ "$trr" -eq 4 ] && grep -aq '^guest: TRACK calibration: ' "$FIX/guest-track.txt" &&
       grep -aq '^guest: TRACK kernel ' "$FIX/guest-track.txt" &&
       [ "$(grep -ac '^guest: TRACK frames [0-9]*-[0-9]*, per frame: ' "$FIX/guest-track.txt")" -ge 3 ] &&
       cmp -s "$FIX/cap-tr/capture.bin" "$FIX/cap-md/capture.bin"; then
      echo "ok:   --lever 256 counts the write tracking every 100 frames and changes no record"
    else
      echo "FAIL: --lever 256 (exit $trr):"; grep -a '^guest: ' "$FIX/guest-track.txt" | cut -c1-160 | tail -n 6; fail=1
    fi
    # The programs below that count faults and re-guard calls run with the prediction of written
    # pages off (GUEST_TEST_CAPTURE_PREDICT, capture.cpp): their counts are those of the fault
    # ahead and the re-guard alone.
    # A write fault unguards pages ahead of it, the re-guard is one call a run of compared pages
    # (none over the pages between), and neither goes over a freed or read-only page; every write
    # of f_bridge_limit is recorded.
    rm -rf "$FIX/cap-fa" "$FIX/cap-fbl" "$FIX/cap-fca" "$FIX/cap-fcb"
    set +e
    GUEST_TEST_CAPTURE_PREDICT=off sh tools/run-guest.sh "$FIX/guest/f_fault_ahead.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 5 --capture "$FIX/cap-fa" --measure 1 >"$FIX/guest-fa.txt" 2>&1; echo "$?" >"$FIX/guest-fa.rc"
    GUEST_TEST_CAPTURE_PREDICT=off sh tools/run-guest.sh "$FIX/guest/f_bridge_limit.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 4 --capture "$FIX/cap-fbl" --measure 1 >"$FIX/guest-fbl.txt" 2>&1; echo "$?" >"$FIX/guest-fbl.rc"
    (ulimit -c 0; sh tools/run-guest.sh "$FIX/guest/c_ahead_freed.elf" 30 "$FIX/guest/guest" --save-dir "$(mktemp -d)" --capture "$FIX/cap-fca" >"$FIX/guest-fa-a.txt" 2>&1); far=$?
    (ulimit -c 0; sh tools/run-guest.sh "$FIX/guest/c_bridge_freed.elf" 30 "$FIX/guest/guest" --save-dir "$(mktemp -d)" --capture "$FIX/cap-fcb" >"$FIX/guest-fa-b.txt" 2>&1); fbr=$?
    set -e
    python3 tests/capture-history-check.py "$FIX/cap-fbl" limit >"$FIX/capture-limit.txt" 2>&1
    fa_ok=$(python3 - "$FIX/guest-fa.txt" "$FIX/guest-fbl.txt" <<'PY'
import re, sys
pat = re.compile(r"per frame: ([0-9.]+) faults, .* re-guard per frame: ([0-9.]+) mprotect calls, ([0-9.]+) pages,")
want = {  # per frame 1..: faults, guard calls, guard pages
    0: [(1, 1, 20), (3, 3, 3), (1, 1, 20), (0, 0, 0)],
    1: [(3, 2, 43), (0, 0, 0), (0, 0, 0)]}
ok = True
for k, path in enumerate(sys.argv[1:3]):
    got = [pat.search(l) for l in open(path, errors="replace") if l.startswith("guest: MEASURE faults ")]
    ok = ok and len(got) == len(want[k]) and all(got) and \
        [tuple(float(m.group(j)) for j in (1, 2, 3)) for m in got] == [tuple(float(x) for x in w) for w in want[k]]
print(1 if ok else 0)
PY
)
    if [ "$(cat "$FIX/guest-fa.rc")" -eq 4 ] && [ "$(cat "$FIX/guest-fbl.rc")" -eq 4 ] &&
       grep -aqx 'debug: PASS fault_ahead' "$FIX/guest-fa.txt" && grep -aqx 'debug: PASS bridge_limit' "$FIX/guest-fbl.txt" &&
       [ "$fa_ok" = 1 ] && grep -qx 'CAPTURE HISTORY: PASS the model equals the guest heap at 4 commands' "$FIX/capture-limit.txt"; then
      echo "ok:   a write fault unguards pages ahead of it, the re-guard is one call a run of compared pages, neither goes over a freed or read-only page, and every write is recorded"
    else
      cat "$FIX/capture-limit.txt"
      echo "FAIL: the fault ahead and the re-guard (exit $(cat "$FIX/guest-fa.rc") $(cat "$FIX/guest-fbl.rc"), counts $fa_ok):"; grep -a '^guest: MEASURE faults\|^debug:' "$FIX/guest-fa.txt" "$FIX/guest-fbl.txt" | cut -c1-160 | tail -n 10; fail=1
    fi
    # The pages a fault opens ahead follow the last 8 compares (f_fault_history), and every write
    # is recorded.
    rm -rf "$FIX/cap-fhi"
    set +e
    GUEST_TEST_CAPTURE_PREDICT=off sh tools/run-guest.sh "$FIX/guest/f_fault_history.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 15 --capture "$FIX/cap-fhi" --measure 1 >"$FIX/guest-fhi.txt" 2>&1; fhr=$?
    set -e
    python3 tests/capture-history-check.py "$FIX/cap-fhi" >"$FIX/capture-history.txt" 2>&1
    fh_ok=$(python3 - "$FIX/guest-fhi.txt" <<'PY'
import re, sys
pat = re.compile(r"per frame: ([0-9.]+) faults, .* re-guard per frame: ([0-9.]+) mprotect calls, ([0-9.]+) pages,")
want = [(1, 1, 16)] * 8 + [(1, 1, 1), (2, 2, 2), (1, 1, 6), (1, 1, 6), (1, 1, 1), (1, 1, 5)]
got = [pat.search(l) for l in open(sys.argv[1], errors="replace") if l.startswith("guest: MEASURE faults ")]
ok = len(got) >= len(want) and all(got) and \
    [tuple(float(m.group(j)) for j in (1, 2, 3)) for m in got[:len(want)]] == [tuple(float(x) for x in w) for w in want]
print(1 if ok else 0)
PY
)
    if [ "$fhr" -eq 4 ] && grep -aqx 'debug: PASS fault_history' "$FIX/guest-fhi.txt" && [ "$fh_ok" = 1 ] &&
       grep -qx 'CAPTURE HISTORY: PASS the model equals the guest heap at 15 commands' "$FIX/capture-history.txt"; then
      echo "ok:   a write fault opens ahead the pages written at their last 8 compares, and every write is recorded"
    else
      echo "FAIL: the fault history (exit $fhr, counts $fh_ok):"; cat "$FIX/capture-history.txt"; grep -a '^guest: MEASURE faults\|^debug:' "$FIX/guest-fhi.txt" | cut -c1-200 | tail -n 16; fail=1
    fi
    for c in a b; do
      eval "rc=\$f${c}r"
      if [ "$rc" -eq 139 ] && grep -aq '^debug: VRAM read$' "$FIX/guest-fa-$c.txt" &&
         ! grep -aq '^debug: PASS\|^debug: FAIL' "$FIX/guest-fa-$c.txt" &&
         grep -a '^guest: STOP ' "$FIX/guest-fa-$c.txt" | head -n 1 | grep -aq "$abort_re"; then
        echo "ok:   under --capture the access to a freed linear page still kills the process ($c)"
      else
        echo "FAIL: c_ahead_freed / c_bridge_freed ($c) under --capture was not killed (exit $rc):"; tail -n 3 "$FIX/guest-fa-$c.txt"; fail=1
      fi
    done
    # The prediction (f_fault_predict): every write is recorded, a page of a list is open before
    # its write (frames 4 to 18: no fault), a page written at 7 of its last 8 compares is left
    # open and guarded again when it rests (frame 19 faults), and a freed page on a list is not
    # opened.
    rm -rf "$FIX/cap-fp" "$FIX/cap-fpf"
    set +e
    sh tools/run-guest.sh "$FIX/guest/f_fault_predict.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 20 --capture "$FIX/cap-fp" --measure 1 >"$FIX/guest-fp.txt" 2>&1; fpr=$?
    (ulimit -c 0; sh tools/run-guest.sh "$FIX/guest/c_predict_freed.elf" 30 "$FIX/guest/guest" --save-dir "$(mktemp -d)" --capture "$FIX/cap-fpf" >"$FIX/guest-fpf.txt" 2>&1); fpf=$?
    set -e
    python3 tests/capture-history-check.py "$FIX/cap-fp" predict >"$FIX/capture-predict.txt" 2>&1
    fp_ok=$(python3 - "$FIX/guest-fp.txt" <<'PY'
import re, sys
pat = re.compile(r"per frame: ([0-9.]+) faults, ")
got = [pat.search(l) for l in open(sys.argv[1], errors="replace") if l.startswith("guest: MEASURE faults ")]
want = [1, 2] + [0] * 16 + [1]
print(1 if len(got) >= len(want) and all(got) and [float(m.group(1)) for m in got[:len(want)]] == want else 0)
PY
)
    if [ "$fpr" -eq 4 ] && grep -aqx 'debug: PASS fault_predict' "$FIX/guest-fp.txt" && [ "$fp_ok" = 1 ] &&
       grep -qx 'CAPTURE HISTORY: PASS the model equals the guest heap at 20 commands' "$FIX/capture-predict.txt"; then
      echo "ok:   predicted pages are open before their write, and every write is recorded"
    else
      echo "FAIL: the prediction (exit $fpr, counts $fp_ok):"; cat "$FIX/capture-predict.txt"; grep -a '^guest: MEASURE faults\|^debug:' "$FIX/guest-fp.txt" | cut -c1-200 | tail -n 22; fail=1
    fi
    if [ "$fpf" -eq 139 ] && grep -aq '^debug: VRAM read$' "$FIX/guest-fpf.txt" &&
       ! grep -aq '^debug: PASS\|^debug: FAIL' "$FIX/guest-fpf.txt" &&
       grep -a '^guest: STOP ' "$FIX/guest-fpf.txt" | head -n 1 | grep -aq "$abort_re"; then
      echo "ok:   under --capture a predicted page that was freed still kills the process"
    else
      echo "FAIL: c_predict_freed under --capture was not killed (exit $fpf):"; tail -n 3 "$FIX/guest-fpf.txt"; fail=1
    fi
    # Past the prediction's caps (f_predict_caps: 70 compares a frame, 600 pages written in an
    # interval) every write is recorded all the same.
    rm -rf "$FIX/cap-pc"
    set +e
    sh tools/run-guest.sh "$FIX/guest/f_predict_caps.elf" 60 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 5 --capture "$FIX/cap-pc" >"$FIX/guest-pc.txt" 2>&1; pcr=$?
    set -e
    python3 tests/capture-history-check.py "$FIX/cap-pc" caps >"$FIX/capture-caps.txt" 2>&1
    if [ "$pcr" -eq 4 ] && grep -aqx 'debug: PASS predict_caps' "$FIX/guest-pc.txt" &&
       grep -qx 'CAPTURE HISTORY: PASS the model equals the guest heap at 281 commands' "$FIX/capture-caps.txt"; then
      echo "ok:   past the prediction's caps every write is recorded"
    else
      echo "FAIL: the prediction's caps (exit $pcr):"; cat "$FIX/capture-caps.txt"; grep -a '^debug:\|^guest: STOP' "$FIX/guest-pc.txt" | cut -c1-200 | tail -n 5; fail=1
    fi
    # Every writer of the linear heap reaches the recording: the program's own store, FSFile
    # Read's pread, a service's memcpy, a page committed after the tracking began, and a second
    # store after the page was protected again.
    rm -rf "$FIX/cap-tr" "$FIX/cap-fr"
    set +e
    sh tools/run-guest.sh "$FIX/guest/f_capture_track.elf" 30 "$FIX/guest/guest" --title eur --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 4 --capture "$FIX/cap-tr" >"$FIX/guest-cap-tr.txt" 2>&1; ctr=$?
    python3 tests/capture-track-check.py "$FIX/cap-tr" >"$FIX/capture-track.txt" 2>&1
    (ulimit -c 0; sh tools/run-guest.sh "$FIX/guest/c_capture_freed.elf" 30 "$FIX/guest/guest" --save-dir "$(mktemp -d)" --capture "$FIX/cap-fr" >"$FIX/guest-cap-fr.txt" 2>&1); cfr=$?
    set -e
    if [ "$ctr" -eq 4 ] && grep -aqx 'debug: PASS capture_track' "$FIX/guest-cap-tr.txt" &&
       grep -qx 'CAPTURE TRACK: PASS 5 frames, the model equals the guest heap at 4 commands' "$FIX/capture-track.txt"; then
      echo "ok:   the capture's write tracking records every writer of the linear heap (store, pread, service, new page)"
    else
      echo "FAIL: the capture of f_capture_track (exit $ctr):"; cat "$FIX/capture-track.txt"; tail -n 3 "$FIX/guest-cap-tr.txt"; fail=1
    fi
    if [ "$cfr" -eq 139 ] && grep -aq '^debug: VRAM read$' "$FIX/guest-cap-fr.txt" &&
       ! grep -aq '^debug: PASS\|^debug: FAIL' "$FIX/guest-cap-fr.txt" &&
       grep -a '^guest: STOP ' "$FIX/guest-cap-fr.txt" | head -n 1 | grep -aq "$abort_re"; then
      echo "ok:   under --capture a write to a freed linear page still kills the process"
    else
      echo "FAIL: c_capture_freed under --capture was not killed (exit $cfr):"; tail -n 3 "$FIX/guest-cap-fr.txt"; fail=1
    fi
    # --- the boundary between the guest and the app: the frame queue -----------------------------
    # (1) runtime/shared/boundary.h compiles for the three builds that share it, the guest's
    # (NDK armv7a), the app's (NDK aarch64) and the host's: its static_asserts pin the layout.
    NDKBIN="$GUEST_NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
    nhb=0
    for hb_cxx in "$NDKBIN/armv7a-linux-androideabi34-clang++" "$NDKBIN/aarch64-linux-android34-clang++" c++; do
      printf '#include "boundary.h"\nint main() { return boundary::kFileBytes == 0; }\n' |
        "$hb_cxx" -std=c++20 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -I runtime/shared -x c++ - -c -o /dev/null >/dev/null 2>&1 &&
        nhb=$((nhb + 1))
    done
    if [ "$nhb" -eq 3 ]; then
      echo "ok:   the boundary header compiles for the guest, the app and the host"
    else
      echo "FAIL: the boundary header does not compile for all three builds ($nhb of 3)"; fail=1
    fi
    # (2) f_boundary_draw runs with --capture and --boundary at once under pica-live, the 64-bit
    # reader: every frame the guest publishes is read once, in order, with the bytes the capture
    # recorded for it (live-check.py); no wait on either side ended by its timeout (wait 2000 ms:
    # a lost wake-up would); the guest's END wakes the waiting reader; the reader's images of
    # frames 0, 3 and 6 equal pica-replay's of the capture at tolerance 0 (one renderer, one
    # host), and consecutive frames differ on both screens.
    LV=$FIX/live; rm -rf "$LV"; mkdir -p "$LV"
    set +e
    "$BUILD/pica-live" "$LV/b.bin" "$LV/out" 2000 -- sh tools/run-guest.sh "$FIX/guest/f_boundary_draw.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 6 --capture "$LV/cap" --boundary "$LV/b.bin" >"$LV/run.txt" 2>&1; lrc=$?
    python3 tests/boundary/live-check.py "$LV/cap" "$LV/out/frames.txt" >"$LV/check.txt" 2>&1
    nli=0
    for k in 0 3 6; do
      "$BUILD/pica-replay" replay "$LV/cap" "$k" "$LV/want-top-$k.png" "$LV/want-bottom-$k.png" >/dev/null 2>&1 &&
        "$BUILD/pica-replay" compare "$LV/want-top-$k.png" "$LV/out/top-$k.png" 0 >/dev/null 2>&1 &&
        "$BUILD/pica-replay" compare "$LV/want-bottom-$k.png" "$LV/out/bottom-$k.png" 0 >/dev/null 2>&1 && nli=$((nli + 1))
    done
    "$BUILD/pica-replay" compare "$LV/out/top-2.png" "$LV/out/top-3.png" 0 >/dev/null 2>&1; d1=$?
    "$BUILD/pica-replay" compare "$LV/out/bottom-2.png" "$LV/out/bottom-3.png" 0 >/dev/null 2>&1; d2=$?
    set -e
    if [ "$lrc" -eq 0 ] && grep -qx 'LIVE CHECK: PASS 7 frames' "$LV/check.txt" &&
       grep -qx 'pica-live: 7 frames, timeouts guest 0 app 0, audio timeouts 0 dropped 0, run_state 2 exit_code 4' "$LV/run.txt" &&
       grep -qx 'pica-live: command exit 4' "$LV/run.txt" &&
       [ "$(grep -a '^guest: ' "$LV/run.txt" | tail -n 1)" = "guest: END after 6 frames" ] &&
       [ "$nli" -eq 3 ] && [ "$d1" -eq 1 ] && [ "$d2" -eq 1 ]; then
      echo "ok:   every frame crosses the boundary once, in order, and renders as pica-replay renders it"
    else
      echo "FAIL: f_boundary_draw through the boundary (exit $lrc, $nli of 3 images, differ $d1 $d2):"
      cat "$LV/check.txt"; grep -a '^pica-live\|^guest: ' "$LV/run.txt" | tail -n 4; fail=1
    fi
    # The kept service-call ring: with --boundary the per-call svc lines are kept in memory
    # (runtime/hle/svc.cpp) and only the last 64 are written, after the END line, under their
    # header. Host runs, without --boundary, still print each call.
    ROMFS="$FIX/guest/romfs.bin:0x1000:0x1800"
    svc_before=$(sed -n '/^guest: END after 6 frames$/q;p' "$LV/run.txt" | grep -ac '^svc 0x' || true)
    svc_after=$(sed -n '/^svc: the last 64 of [0-9]* calls (kept in memory with --boundary):$/,$p' "$LV/run.txt" | grep -ac '^svc 0x' || true)
    if [ "$svc_before" -eq 0 ] && [ "$svc_after" -eq 64 ]; then
      echo "ok:   with --boundary no svc line is written per call; the last 64 follow the END line"
    else
      echo "FAIL: --boundary's svc lines: $svc_before before the END line (want 0), $svc_after under the header (want 64)"; fail=1
    fi
    # The 64 kept are the last 64, in order: the same lines a host run of the same program
    # writes last before its END. A STOP with --boundary is followed by the ring too, whose
    # last line is the call that stopped.
    rm -rf "$LV/h"; mkdir -p "$LV/h"
    set +e
    sh tools/run-guest.sh "$FIX/guest/f_boundary_draw.elf" 30 "$FIX/guest/guest" --romfs "$ROMFS" --save-dir "$LV/h" --frames 6 >"$LV/host.txt" 2>&1; hrc=$?
    "$BUILD/pica-live" "$LV/s.bin" "$LV/sout" 2000 -- sh tools/run-guest.sh "$FIX/guest/stop.elf" 30 "$FIX/guest/guest" --boundary "$LV/s.bin" >"$LV/stop.txt" 2>&1; src=$?
    set -e
    grep -a '^svc 0x' "$LV/host.txt" | tail -n 64 >"$LV/host64.txt"
    sed -n '/^svc: the last 64 of [0-9]* calls (kept in memory with --boundary):$/,$p' "$LV/run.txt" | grep -a '^svc 0x' >"$LV/ring64.txt"
    if [ "$hrc" -eq 4 ] && [ "$(wc -l <"$LV/host64.txt")" -eq 64 ] && cmp -s "$LV/host64.txt" "$LV/ring64.txt"; then
      echo "ok:   --boundary's 64 kept svc lines are the host run's last 64, in order"
    else
      echo "FAIL: --boundary's kept svc lines are not the host run's last 64 (host exit $hrc)"; diff "$LV/host64.txt" "$LV/ring64.txt" | head -4; fail=1
    fi
    if [ "$src" -eq 0 ] && grep -qx 'pica-live: command exit 3' "$LV/stop.txt" &&
       [ "$(grep -a '^guest: STOP\|^svc' "$LV/stop.txt" | tr '\n' '|')" = "guest: STOP unimplemented svc 0x04 GetProcessAffinityMask at site 0x00110000|svc: the last 1 of 1 calls (kept in memory with --boundary):|svc 0x04 GetProcessAffinityMask r0=00000000 r1=00000000 r2=00000000 r3=00000000 r4=00000000 lr=01000000 site=00110000|" ]; then
      echo "ok:   a STOP with --boundary is followed by the kept svc lines, the stopping call last"
    else
      echo "FAIL: a STOP with --boundary did not write its kept svc lines after the STOP line (exit $src)"; grep -a '^guest: STOP\|^svc\|^pica-live' "$LV/stop.txt" | head -5; fail=1
    fi
    # The kept lines also reach the log when no atexit handler runs (svc.cpp on_fatal and
    # svc_kept_flush). ring <log>: the svc lines under the header.
    ring() { sed -n '/^svc: the last [0-9]* of [0-9]* calls (kept in memory with --boundary):$/,$p' "$1" | grep -a '^svc 0x' || true; }
    # (a) A fault: c_vram_write's write to VRAM under --boundary (and so under the capture's
    # write tracking, which hands the fault on) still ends with SIGSEGV (139), and after its
    # last line the ring holds its one call, the same line as the host run without --boundary
    # printed. The data abort line comes first, then the kept svc lines.
    set +e
    "$BUILD/pica-live" "$LV/f.bin" "$LV/fault" 300 -- sh tools/run-guest.sh "$FIX/guest/c_vram_write.elf" 30 "$FIX/guest/guest" --boundary "$LV/f.bin" >"$LV/fault.txt" 2>&1
    set -e
    if grep -qx 'pica-live: command exit 139' "$LV/fault.txt" &&
       [ "$(grep -a '^debug: \|^svc' "$LV/fault.txt" | sed 's/^\(svc 0x..\) .*/\1/' | tr '\n' '|')" = "debug: VRAM read|svc: the last 1 of 1 calls (kept in memory with --boundary):|svc 0x3d|" ] &&
       [ "$(ring "$LV/fault.txt")" = "$(grep -a '^svc 0x' "$FIX/guest-c_vram_write.txt")" ] &&
       grep -a '^guest: STOP \|^svc: the last ' "$LV/fault.txt" | head -n 1 |
         grep -aq '^guest: STOP data abort at pc 0x[0-9a-f]\{8\} (guest code), address 0x1f000400, '; then
      echo "ok:   a guest that dies by SIGSEGV with --boundary writes its kept svc lines first (exit 139 kept)"
    else
      echo "FAIL: a SIGSEGV with --boundary did not write the kept svc lines:"; grep -a '^debug\|^svc\|^pica-live\|^guest' "$LV/fault.txt" | tail -5; fail=1
    fi
    # (b) The _exit path: the recording cannot be written (a file-size limit, SIGXFSZ ignored, so
    # the write fails with EFBIG; the log goes through a pipe outside the limit), the capture's
    # fail() ends with _exit(2), and the ring follows its FAIL line: the host run's calls at the
    # positions the header names.
    rm -rf "$LV/x" "$LV/xcap" "$LV/x.rc"; mkdir -p "$LV/xs"
    set +e
    "$BUILD/pica-live" "$LV/x.bin" "$LV/x" 300 -- sh -c '(trap "" XFSZ; ulimit -f 8; sh tools/run-guest.sh "$@"; echo $? >"$0") 2>&1 | cat' "$LV/x.rc" "$FIX/guest/f_boundary_draw.elf" 30 "$FIX/guest/guest" --romfs "$ROMFS" --save-dir "$LV/xs" --frames 6 --capture "$LV/xcap" --boundary "$LV/x.bin" >"$LV/x.txt" 2>&1
    set -e
    xh=$(grep -a -A1 '^guest: FAIL capture: cannot write the recording$' "$LV/x.txt" | sed -n 2p)
    xn=$(echo "$xh" | sed -n 's/^svc: the last \([0-9]*\) of \([0-9]*\) calls (kept in memory with --boundary):$/\1/p')
    xm=$(echo "$xh" | sed -n 's/^svc: the last \([0-9]*\) of \([0-9]*\) calls (kept in memory with --boundary):$/\2/p')
    if [ "$(cat "$LV/x.rc" 2>/dev/null)" = 2 ] && [ -n "$xn" ] && [ "$xn" -ge 1 ] &&
       [ "$(ring "$LV/x.txt")" = "$(grep -a '^svc 0x' "$LV/host.txt" | sed -n "$((xm - xn + 1)),${xm}p")" ]; then
      echo "ok:   the capture's _exit(2) with --boundary writes the kept svc lines after its FAIL line"
    else
      echo "FAIL: the capture's _exit with --boundary (exit $(cat "$LV/x.rc" 2>/dev/null), header '$xh'):"; grep -a '^guest\|^svc:\|^pica-live' "$LV/x.txt" | tail -4; fail=1
    fi
    # (c) A sent signal: SIGTERM to a guest running without end ends it with 143, after the ring:
    # a full one, 64 under its header. The reader runs in the background; t.done marks its end,
    # which is waited for too, so that nothing still holds the boundary file's lock when the next
    # test starts. The boundary file is named by its absolute path, which pkill below matches, so
    # the signal reaches only this tree's guest, never a concurrent run's in another worktree.
    rm -rf "$LV/t" "$LV/t.rc" "$LV/t.txt" "$LV/t.done"; mkdir -p "$LV/ts"
    ALV=$(pwd)/$LV
    # live_ready <tag>: waits until pica-live has drawn frame 9 of <tag>'s run (or the run has
    # ended), at most 30 s. f_boundary_draw makes 76 service calls by the end of its frame 5
    # (host run, --frames 6), so by frame 9 the ring holds 64 whatever the load.
    live_ready() {
      i=0; while [ ! -e "$LV/$1/bottom-9.png" ] && [ ! -s "$LV/$1.done" ] && [ "$i" -lt 300 ]; do
        sleep 0.1; i=$((i + 1)); done
    }
    ("$BUILD/pica-live" "$ALV/t.bin" "$LV/t" 2000 -- sh -c 'sh tools/run-guest.sh "$@"; echo $? >"$0"' "$LV/t.rc" "$FIX/guest/f_boundary_draw.elf" 30 "$FIX/guest/guest" --romfs "$ROMFS" --save-dir "$LV/ts" --frames 999999 --boundary "$ALV/t.bin" >"$LV/t.txt" 2>&1; echo end >"$LV/t.done") &
    live_ready t
    pkill -TERM -f "^qemu-arm .*--boundary $ALV/t.bin" || true
    i=0; while [ ! -s "$LV/t.done" ] && [ "$i" -lt 200 ]; do sleep 0.2; i=$((i + 1)); done
    if [ "$(cat "$LV/t.rc" 2>/dev/null)" = 143 ] &&
       grep -aqx 'svc: the last 64 of [0-9]* calls (kept in memory with --boundary):' "$LV/t.txt" &&
       [ "$(ring "$LV/t.txt" | wc -l)" -eq 64 ]; then
      echo "ok:   a guest ended by SIGTERM with --boundary writes its 64 kept svc lines (exit 143 kept)"
    else
      echo "FAIL: a SIGTERM with --boundary (exit $(cat "$LV/t.rc" 2>/dev/null)):"; grep -a '^guest\|^svc:\|^pica-live' "$LV/t.txt" | tail -4; fail=1
    fi
    # endless <tag> [signal to start ignored]: f_boundary_draw under --boundary without end, as
    # in (c); sets epid to its qemu-arm process once its ring is full (live_ready). endless_end
    # <tag>: waits for its reader to end. <tag>.rc is the guest's exit.
    endless() {
      rm -rf "$LV/$1" "$LV/$1.rc" "$LV/$1.txt" "$LV/$1.done"; mkdir -p "$LV/$1s"
      # env --default-signal: SIGINT and SIGQUIT at their default, as in a run from a terminal
      # (a background job of sh starts with them ignored, which svc.cpp keeps; (e)).
      (if [ -n "${2:-}" ]; then trap '' "$2"; fi
       env --default-signal=INT,QUIT "$BUILD/pica-live" "$ALV/$1.bin" "$LV/$1" 2000 -- sh -c 'sh tools/run-guest.sh "$@"; echo $? >"$0"' "$LV/$1.rc" "$FIX/guest/f_boundary_draw.elf" 30 "$FIX/guest/guest" --romfs "$ROMFS" --save-dir "$LV/$1s" --frames 999999 --boundary "$ALV/$1.bin" >"$LV/$1.txt" 2>&1; echo end >"$LV/$1.done") &
      live_ready "$1"
      epid=$(pgrep -f "^qemu-arm .*--boundary $ALV/$1.bin" | head -n 1 || true)
    }
    endless_end() { i=0; while [ ! -s "$LV/$1.done" ] && [ "$i" -lt 200 ]; do sleep 0.2; i=$((i + 1)); done; }
    # (d) Each fatal signal the handler names that a run can be sent here ends the guest with
    # its own status (128 + n), after the 64 kept lines. SIGINT is in (g); SIGQUIT is not here.
    # SIGABRT is not here: the host's qemu-arm ends by a SIGABRT sent to it without passing it to
    # the program. SIGILL, SIGFPE and SIGSEGV are sent to the guest's main thread (tgkill; its
    # tid is epid) so that qemu-arm's own helper thread does not receive them; the others go to
    # the process (kill). The guest's handler treats SI_TKILL as it treats SI_USER (si_code <= 0:
    # raised again).
    for sg in HUP:129 BUS:135 ILL:132 TRAP:133 FPE:136 SEGV:139; do
      s=${sg%:*} want=${sg#*:}
      endless "d$s"
      case $s in
        ILL|FPE|SEGV)
          [ -n "$epid" ] && python3 -I -c 'import ctypes, os, signal, sys
nr = {"x86_64": 234, "aarch64": 131}[os.uname().machine]
sys.exit(ctypes.CDLL(None, use_errno=True).syscall(nr, int(sys.argv[1]), int(sys.argv[1]), signal.Signals["SIG" + sys.argv[2]].value) != 0)' "$epid" "$s" || true ;;
        *) [ -n "$epid" ] && kill -s "$s" "$epid" 2>/dev/null || true ;;
      esac
      endless_end "d$s"
      # A sent signal (si_code <= 0) is no data abort and has no such line.
      if [ "$(cat "$LV/d$s.rc" 2>/dev/null)" = "$want" ] &&
         ! grep -aq '^guest: STOP data abort' "$LV/d$s.txt" &&
         grep -aqx 'svc: the last 64 of [0-9]* calls (kept in memory with --boundary):' "$LV/d$s.txt" &&
         [ "$(ring "$LV/d$s.txt" | wc -l)" -eq 64 ]; then
        echo "ok:   a guest sent SIG$s with --boundary writes its 64 kept svc lines (exit $want kept)"
      else
        echo "FAIL: a SIG$s with --boundary (exit $(cat "$LV/d$s.rc" 2>/dev/null), want $want):"; grep -a '^guest\|^svc:\|^pica-live' "$LV/d$s.txt" | tail -4; fail=1
      fi
    done
    # (e) A signal the guest started with ignored stays ignored (svc.cpp installs only over a
    # default action): SIGHUP to it neither ends it nor writes the ring; only the SIGKILL does (137).
    endless eHUP HUP
    [ -n "$epid" ] && kill -s HUP "$epid" 2>/dev/null
    sleep 1.5
    ealive=no; [ -n "$epid" ] && kill -0 "$epid" 2>/dev/null && ealive=yes
    [ -n "$epid" ] && kill -s KILL "$epid" 2>/dev/null
    endless_end eHUP
    if [ "$ealive" = yes ] && [ "$(cat "$LV/eHUP.rc" 2>/dev/null)" = 137 ] &&
       ! grep -aq '^svc: the last' "$LV/eHUP.txt"; then
      echo "ok:   a signal the guest started with ignored stays ignored with --boundary, and writes no kept svc lines"
    else
      echo "FAIL: an ignored SIGHUP with --boundary (alive after it: $ealive, exit $(cat "$LV/eHUP.rc" 2>/dev/null), ring headers $(grep -ac '^svc: the last' "$LV/eHUP.txt"))"; fail=1
    fi
    # (f) SIGTERM to the guest's own second thread (f_boundary_draw's reader, the newest thread
    # of the process; tgkill) ends the run as one to the process does: 143, after the 64 lines.
    endless fT
    ftid=$(ls "/proc/${epid:-none}/task" 2>/dev/null | sort -n | tail -n 1 || true)
    fn=$(ls "/proc/${epid:-none}/task" 2>/dev/null | wc -l || true)
    [ -n "$ftid" ] && python3 -c 'import ctypes, os, sys
nr = {"x86_64": 234, "aarch64": 131}[os.uname().machine]
sys.exit(ctypes.CDLL(None, use_errno=True).syscall(nr, int(sys.argv[1]), int(sys.argv[2]), 15) != 0)' "$epid" "$ftid" || true
    endless_end fT
    if [ "$fn" -ge 3 ] && [ "$ftid" != "$epid" ] && [ "$(cat "$LV/fT.rc" 2>/dev/null)" = 143 ] &&
       [ "$(ring "$LV/fT.txt" | wc -l)" -eq 64 ]; then
      echo "ok:   a SIGTERM to a guest thread other than the main one writes the 64 kept svc lines (exit 143 kept)"
    else
      echo "FAIL: a SIGTERM to the guest's second thread ($fn threads, exit $(cat "$LV/fT.rc" 2>/dev/null)):"; grep -a '^guest\|^svc:\|^pica-live' "$LV/fT.txt" | tail -4; fail=1
    fi
    # (g) A signal the kernel sends with a positive si_code (tests/guest/sigio-send.py, which
    # checks the code on itself first) is no fault: SIGINT, SIGHUP and SIGTERM end the guest
    # within 1 s with their own status (128 + n), after the 64 kept lines.
    for sg in INT:130 HUP:129 TERM:143; do
      s=${sg%:*} want=${sg#*:}
      endless "g$s"
      galive=none gsent=no
      if [ -n "$epid" ] && python3 -I tests/guest/sigio-send.py "$epid" "$s" >"$LV/g$s.send" 2>&1; then
        gsent=yes; sleep 1
        galive=no; kill -0 "$epid" 2>/dev/null && galive=yes
      fi
      [ "$galive" = yes ] && kill -s KILL "$epid" 2>/dev/null
      endless_end "g$s"
      if [ "$gsent" = yes ] && [ "$galive" = no ] && [ "$(cat "$LV/g$s.rc" 2>/dev/null)" = "$want" ] &&
         [ "$(ring "$LV/g$s.txt" | wc -l)" -eq 64 ]; then
        echo "ok:   a kernel-sent SIG$s (si_code > 0) with --boundary ends the guest within 1 s (exit $want, 64 kept svc lines)"
      else
        echo "FAIL: a kernel-sent SIG$s with --boundary (sent: $gsent, alive 1 s after: $galive, exit $(cat "$LV/g$s.rc" 2>/dev/null), want $want):"; cat "$LV/g$s.send"; grep -a '^guest\|^svc:\|^pica-live' "$LV/g$s.txt" | tail -4; fail=1
      fi
    done
    # (h) A real SIGBUS, in host code. The boundary file shrunk to 0 bytes under a running guest:
    # its next access to the mapping faults (man7.org mmap(2),
    # https://man7.org/linux/man-pages/man2/mmap.2.html: SIGBUS on a page beyond the end of the
    # mapped file), and on_fatal names it "(host code) ... (SIGBUS)" before the signal ends the
    # guest (135). pica-live maps the same file and dies by its own SIGBUS first (no core file:
    # ulimit -c 0); so the guest's exit is waited for, not the reader's.
    rm -rf "$LV/hB" "$LV/hB.rc" "$LV/hB.txt" "$LV/hB.done"; mkdir -p "$LV/hBs"
    (ulimit -c 0; "$BUILD/pica-live" "$ALV/hB.bin" "$LV/hB" 2000 -- sh -c 'sh tools/run-guest.sh "$@"; echo $? >"$0"' "$LV/hB.rc" "$FIX/guest/f_boundary_draw.elf" 30 "$FIX/guest/guest" --romfs "$ROMFS" --save-dir "$LV/hBs" --frames 999999 --boundary "$ALV/hB.bin" >"$LV/hB.txt" 2>&1; echo end >"$LV/hB.done") 2>/dev/null &
    live_ready hB
    truncate -s 0 "$ALV/hB.bin"
    i=0; while [ ! -s "$LV/hB.rc" ] && [ "$i" -lt 200 ]; do sleep 0.2; i=$((i + 1)); done
    if [ "$(cat "$LV/hB.rc" 2>/dev/null)" = 135 ] &&
       [ "$(grep -ac '^guest: STOP ' "$LV/hB.txt")" -eq 1 ] &&
       grep -aq '^guest: STOP data abort at pc 0x[0-9a-f]\{8\} (host code), address 0x[0-9a-f]\{8\}, lr 0x[0-9a-f]\{8\}, thread slot -\{0,1\}[0-9]* (SIGBUS)$' "$LV/hB.txt"; then
      echo "ok:   a SIGBUS in host code (the boundary file shrunk under the guest) is named as a data abort (exit 135 kept)"
    else
      echo "FAIL: a SIGBUS from the shrunk boundary file (exit $(cat "$LV/hB.rc" 2>/dev/null), want 135 and one '(host code) ... (SIGBUS)' data abort line):"; grep -a '^guest: STOP\|^pica-live' "$LV/hB.txt" | tail -3; fail=1
      pkill -KILL -f "^qemu-arm .*--boundary $ALV/hB.bin" || true
    fi
    # (3) The app's stop request wakes the guest waiting on a full ring: after 2 frames the reader
    # waits until the guest has published 5 (the ring is full) and waits, then asks; the guest
    # ends with exit 5 and its line, and no wait on either side timed out. Its --capture of the
    # same run replays: frames 0-5 once each.
    set +e
    "$BUILD/pica-live" "$LV/s.bin" "$LV/stop" 2000 --stop-after 2 -- sh tools/run-guest.sh "$FIX/guest/f_boundary_draw.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 100 --capture "$LV/stopcap" --boundary "$LV/s.bin" >"$LV/stop.txt" 2>&1; src=$?
    "$BUILD/pica-replay" replay "$LV/stopcap" >"$LV/stopcap.txt" 2>&1
    set -e
    if [ "$src" -eq 0 ] && grep -aq '^pica-live: stop answered after [0-9][0-9]* us$' "$LV/stop.txt" &&
       grep -aqx 'guest: END the app asked to stop after 5 frames' "$LV/stop.txt" &&
       grep -qx 'pica-live: 2 frames, timeouts guest 0 app 0, audio timeouts 0 dropped 0, run_state 2 exit_code 5' "$LV/stop.txt" &&
       grep -qx 'pica-live: command exit 5' "$LV/stop.txt" &&
       [ "$(tail -n 1 "$LV/stopcap.txt")" = "pica: END after 6 frames" ]; then
      echo "ok:   the app's stop wakes the guest waiting on a full ring, which ends with exit 5"
    else
      echo "FAIL: the stop request through the boundary (exit $src):"; grep -a '^pica-live\|^guest: ' "$LV/stop.txt" | tail -n 4; fail=1
    fi
    # (4) The app dies: the reader exits after 2 frames without a word. The guest fills the ring,
    # its wait times out (300 ms), it finds the app's lock released and ends with exit 6 and its
    # line (boundary.h, "Liveness") instead of waiting for ever.
    rm -f "$LV/gone.rc"
    set +e
    "$BUILD/pica-live" "$LV/g.bin" "$LV/gone" 300 --die-after 2 -- sh -c 'sh tools/run-guest.sh "$@"; echo $? >"$0"' "$LV/gone.rc" "$FIX/guest/f_boundary_draw.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 100 --boundary "$LV/g.bin" >"$LV/gone.txt" 2>&1; grc=$?
    i=0; while [ ! -s "$LV/gone.rc" ] && [ "$i" -lt 150 ]; do sleep 0.2; i=$((i + 1)); done
    set -e
    if [ "$grc" -eq 0 ] && [ "$(cat "$LV/gone.rc" 2>/dev/null)" = 6 ] &&
       grep -aqx 'pica-live: dying after 2 frames' "$LV/gone.txt" &&
       grep -aqx 'guest: END the app is gone after 5 frames' "$LV/gone.txt"; then
      echo "ok:   a guest whose app died ends at its next wait's timeout with exit 6"
    else
      echo "FAIL: the guest after the app died (reader exit $grc, guest exit $(cat "$LV/gone.rc" 2>/dev/null)):"; grep -a '^pica-live\|^guest: ' "$LV/gone.txt" | tail -n 4; fail=1
    fi
    # (5) A boundary file the guest cannot use is refused before the program starts.
    set +e
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --boundary "$LV/none.bin" >"$LV/refuse.txt" 2>&1; rrc=$?
    set -e
    if [ "$rrc" -eq 2 ] && grep -aqx 'guest: FAIL boundary: cannot open the boundary file' "$LV/refuse.txt" &&
       ! grep -aq '^guest: enter' "$LV/refuse.txt"; then
      echo "ok:   guest refuses a boundary file it cannot open"
    else
      echo "FAIL: guest accepted a missing boundary file (exit $rrc)"; tail -n 2 "$LV/refuse.txt"; fail=1
    fi
    # --- the app's input sample, system events, --record-input and --gx-hash -------------------
    # tests/boundary/t_input live plays the app's side: it creates the boundary file, writes
    # samples and events, and reads every frame the guest publishes. The b_ programs run only
    # here. save_dir plants a fresh save folder for one test through tests/guest/save_dir.sh.
    ROMFS="$FIX/guest/romfs.bin:0x1000:0x1800"
    save_dir() {  # <program> <tag>
      d="$FIX/guest-save-$1-$2"
      sh tests/guest/save_dir.sh "tests/guest/$1.c" "$d"
      printf '%s\n' "$d"
    }
    # b_hid_boundary with samples A-D: the app's sample reaches HID's PAD and touch sections; the
    # script wins; a bad sample stops by name; the circle pad reaches the PAD entries; a press
    # released before a frame is seen once.
    printf '1 SELECT+START\n' >"$LV/ss.input"
    in_ok=1
    for c in a b c d; do
      case $c in
        a) smp="0x009 0x00C9007B 1"; extra="" ;;
        b) smp="0x0A0 0 0"; extra="" ;;
        c) smp="0x009 0x00C9007B 1"; extra="--input-script $LV/ss.input" ;;
        d) smp="0x009 0x00C90140 1"; extra="" ;;
      esac
      set +e
      # shellcheck disable=SC2086
      timeout -s KILL 120 "$BUILD/boundary/t_input" live "$LV/in-$c.bin" $smp -- sh tools/run-guest.sh "$FIX/guest/b_hid_boundary.elf" 30 "$FIX/guest/guest" --save-dir "$(save_dir b_hid_boundary "in-$c")" --frames 10 --boundary "$LV/in-$c.bin" $extra >"$LV/in-$c.txt" 2>&1; irc=$?
      set -e
      inputs=$(grep -a '^guest: input ' "$LV/in-$c.txt" | tr '\n' '|')
      case $c in
        a) want_exit=4; want_in="guest: input frame 1 pad 0x009 touch down 123 201|" ;;
        b) want_exit=4; want_in="guest: input frame 1 pad 0x0a0 touch up 0 0|" ;;
        c) want_exit=4; want_in="" ;;
        d) want_exit=3; want_in="" ;;
      esac
      if [ "$irc" -ne 0 ] || [ "$inputs" != "$want_in" ] ||
         ! grep -aqx "t_input: command exit $want_exit" "$LV/in-$c.txt"; then
        echo "FAIL: b_hid_boundary sample $c (exit $irc):"; grep -a '^guest: \|^t_input\|^debug' "$LV/in-$c.txt" | tail -n 4; in_ok=0; fail=1
      elif [ "$c" = d ]; then
        [ "$(grep -a '^guest: STOP' "$LV/in-d.txt")" = "guest: STOP boundary input: pad 0x00000009 touch 1 at (320, 201) is not a sample the app writes" ] ||
          { echo "FAIL: b_hid_boundary sample d did not stop by name"; in_ok=0; fail=1; }
      elif ! grep -aqx 'debug: PASS hid_boundary' "$LV/in-$c.txt" || grep -aq 'FAIL\|STOP' "$LV/in-$c.txt" ||
           [ "$(grep -a '^guest: ' "$LV/in-$c.txt" | tail -n 1)" != "guest: END after 10 frames" ]; then
        echo "FAIL: b_hid_boundary sample $c:"; grep -a '^guest: \|^debug' "$LV/in-$c.txt" | tail -n 4; in_ok=0; fail=1
      fi
    done
    if [ "$in_ok" -eq 1 ]; then
      echo "ok:   the app's input sample reaches HID's PAD and touch sections; the script wins; a bad sample stops"
    fi
    # Each malformed sample breaks one rule of the boundary's input block and nothing else:
    # touch y 240, not down with a position, pad bit 12, touch_down 2, gravity past +32767 and
    # past -32767.
    in88_ok=1
    for c in e f g h k l; do
      case $c in
        e) smp="0x009 0x00F00010 1"; want_exit=3; want_stop="guest: STOP boundary input: pad 0x00000009 touch 1 at (16, 240) is not a sample the app writes"; want_in="" ;;
        f) smp="0x009 0x00C9007B 0"; want_exit=3; want_stop="guest: STOP boundary input: pad 0x00000009 touch 0 at (123, 201) is not a sample the app writes"; want_in="" ;;
        g) smp="0x1000 0 0"; want_exit=3; want_stop="guest: STOP boundary input: pad 0x00001000 touch 0 at (0, 0) is not a sample the app writes"; want_in="" ;;
        h) smp="0x009 0x00C9007B 2"; want_exit=3; want_stop="guest: STOP boundary input: pad 0x00000009 touch 2 at (123, 201) is not a sample the app writes"; want_in="" ;;
        k) smp="0x009 0 0 grav=0,32768,0"; want_exit=3; want_stop="guest: STOP boundary input: gravity 0 32768 0 is not a sample the app writes"; want_in="" ;;
        l) smp="0x009 0 0 grav=1,2,-32768"; want_exit=3; want_stop="guest: STOP boundary input: gravity 1 2 -32768 is not a sample the app writes"; want_in="" ;;
      esac
      set +e
      # shellcheck disable=SC2086
      timeout -s KILL 120 "$BUILD/boundary/t_input" live "$LV/in-$c.bin" $smp -- sh tools/run-guest.sh "$FIX/guest/b_hid_boundary.elf" 30 "$FIX/guest/guest" --save-dir "$(save_dir b_hid_boundary "in-$c")" --frames 10 --boundary "$LV/in-$c.bin" >"$LV/in-$c.txt" 2>&1; irc=$?
      set -e
      inputs=$(grep -a '^guest: input ' "$LV/in-$c.txt" | tr '\n' '|')
      if [ "$irc" -ne 0 ] || [ "$inputs" != "$want_in" ] || ! grep -aqx "t_input: command exit $want_exit" "$LV/in-$c.txt"; then
        echo "FAIL: b_hid_boundary sample $c (exit $irc):"; grep -a '^guest: \|^t_input\|^debug' "$LV/in-$c.txt" | tail -n 4; in88_ok=0; fail=1
      elif [ "$want_exit" -eq 3 ]; then
        [ "$(grep -a '^guest: STOP' "$LV/in-$c.txt")" = "$want_stop" ] ||
          { echo "FAIL: b_hid_boundary sample $c did not stop by name:"; grep -a '^guest: STOP' "$LV/in-$c.txt"; in88_ok=0; fail=1; }
      elif ! grep -aqx 'debug: PASS hid_boundary' "$LV/in-$c.txt" || grep -aq 'FAIL\|STOP' "$LV/in-$c.txt"; then
        echo "FAIL: b_hid_boundary sample $c:"; grep -a '^guest: \|^debug' "$LV/in-$c.txt" | tail -n 4; in88_ok=0; fail=1
      fi
    done
    if [ "$in88_ok" -eq 1 ]; then
      echo "ok:   each rule of a bad input sample stops by name (y 240, a position while up, pad bit 12, touch_down 2, a gravity word past +-32767)"
    fi
    # The app's circle pad and the latch of short presses: B held with circle pad (-100, 120);
    # A written and released before the first read (pressed at frame 1, released at 2); a circle
    # pad at X 157 stops by name.
    in96_ok=1
    for c in i j k; do
      case $c in
        i) smp="0x002 0 0 cpad=-100,120"; want_exit=4; want_stop=""; want_in="guest: input frame 1 pad 0x002 touch up 0 0|guest: input frame 1 cpad -100 120|" ;;
        j) smp="0x001 0 0 then=0"; want_exit=4; want_stop=""; want_in="guest: input frame 1 pad 0x001 touch up 0 0|guest: input frame 2 pad 0x000 touch up 0 0|" ;;
        k) smp="0x000 0 0 cpad=157,0"; want_exit=3; want_stop="guest: STOP boundary input: circle pad (157, 0) is not a sample the app writes"; want_in="" ;;
      esac
      set +e
      # shellcheck disable=SC2086
      timeout -s KILL 120 "$BUILD/boundary/t_input" live "$LV/in-$c.bin" $smp -- sh tools/run-guest.sh "$FIX/guest/b_hid_boundary.elf" 30 "$FIX/guest/guest" --save-dir "$(save_dir b_hid_boundary "in-$c")" --frames 10 --boundary "$LV/in-$c.bin" >"$LV/in-$c.txt" 2>&1; irc=$?
      set -e
      inputs=$(grep -a '^guest: input ' "$LV/in-$c.txt" | tr '\n' '|')
      if [ "$irc" -ne 0 ] || [ "$inputs" != "$want_in" ] || ! grep -aqx "t_input: command exit $want_exit" "$LV/in-$c.txt"; then
        echo "FAIL: b_hid_boundary sample $c (exit $irc):"; grep -a '^guest: \|^t_input\|^debug' "$LV/in-$c.txt" | tail -n 4; in96_ok=0; fail=1
      elif [ "$want_exit" -eq 3 ]; then
        [ "$(grep -a '^guest: STOP' "$LV/in-$c.txt")" = "$want_stop" ] ||
          { echo "FAIL: b_hid_boundary sample $c did not stop by name:"; grep -a '^guest: STOP' "$LV/in-$c.txt"; in96_ok=0; fail=1; }
      elif ! grep -aqx 'debug: PASS hid_boundary' "$LV/in-$c.txt" || grep -aq 'FAIL\|STOP' "$LV/in-$c.txt" ||
           [ "$(grep -a '^guest: ' "$LV/in-$c.txt" | tail -n 1)" != "guest: END after 10 frames" ]; then
        echo "FAIL: b_hid_boundary sample $c:"; grep -a '^guest: \|^debug' "$LV/in-$c.txt" | tail -n 4; in96_ok=0; fail=1
      fi
    done
    if [ "$in96_ok" -eq 1 ]; then
      echo "ok:   the app's circle pad reaches the PAD entries; a press released before a frame is seen in it; a pad past the range stops"
    fi
    # b_apt_boundary: (home) HOME before the start is held until APT is initialized and its start
    # parameter received, then notified, and the way through the Home Menu ends with wake-up 11;
    # (sleep) SLEEP gives 3, 5, 6; (both) HOME then SLEEP before the start takes only SLEEP;
    # (again) a second HOME after the app read frame 6 is held until the first wake-up.
    in138_ok=1
    for c in home sleep both again; do
      case $c in
        home) ev="event=home"; want_seq="1 11"
              want_log="app HOME held|app HOME queued|APT notification 1|APT JumpToHomeMenu|" ;;
        sleep) ev="event=sleep"; want_seq="3 5 6"
               want_log="app SLEEP held|app SLEEP queued|APT notification 3|APT the shell opens|" ;;
        both) ev="event=home event=sleep"; want_seq="3 5 6"
              want_log="app SLEEP held|app SLEEP queued|APT notification 3|APT the shell opens|" ;;
        again) ev="event=home later=6:home"; want_seq="1 11 1 11"
               want_log="app HOME held|app HOME queued|APT notification 1|app HOME held|APT JumpToHomeMenu|app HOME queued|APT notification 1|APT JumpToHomeMenu|" ;;
      esac
      set +e
      # shellcheck disable=SC2086
      timeout -s KILL 120 "$BUILD/boundary/t_input" live "$LV/ev-$c.bin" 0 0 0 $ev -- sh tools/run-guest.sh "$FIX/guest/b_apt_boundary.elf" 30 "$FIX/guest/guest" --save-dir "$(save_dir b_apt_boundary "ev-$c")" --frames 30 --boundary "$LV/ev-$c.bin" >"$LV/ev-$c.txt" 2>&1; erc=$?
      set -e
      seq=$(sed -n 's/^debug: apt_boundary //p' "$LV/ev-$c.txt")
      log=$(grep -a '^guest: app \|^guest: APT ' "$LV/ev-$c.txt" |
            sed -e 's/^guest: \(app [A-Z]*\) at frame [0-9]* \(held\|queued\).*/\1 \2/' \
                -e 's/^guest: \(APT notification [0-9]*\).*/\1/' -e 's/^guest: \(APT JumpToHomeMenu\).*/\1/' \
                -e 's/^guest: \(APT the shell opens\).*/\1/' | tr '\n' '|')
      if [ "$erc" -ne 0 ] || ! grep -aqx "t_input: command exit 4" "$LV/ev-$c.txt" ||
         ! grep -aqx 'debug: PASS apt_boundary' "$LV/ev-$c.txt" || grep -aq 'FAIL\|STOP' "$LV/ev-$c.txt" ||
         [ "$(grep -a '^guest: ' "$LV/ev-$c.txt" | tail -n 1)" != "guest: END after 30 frames" ] ||
         [ "$seq" != "$want_seq" ] || [ "$log" != "$want_log" ]; then
        echo "FAIL: b_apt_boundary case $c (exit $erc): notifications '$seq' (want '$want_seq'), log '$log' (want '$want_log')"
        grep -a '^guest: STOP\|^debug: FAIL\|^t_input' "$LV/ev-$c.txt" | tail -n 3; in138_ok=0; fail=1
      fi
    done
    if [ "$in138_ok" -eq 1 ]; then
      echo "ok:   the app's HOME and SLEEP reach APT through app_event: held until APT can take them, the newest of several, a second HOME after the first wake-up"
    fi
    # --record-input: under t_input live the guest records what HID took; the record given back
    # as --input-script without the boundary makes the program print the same lines. Cases:
    # touch (touch, circle pad and buttons, anchors, TOUCH up, end comment), plain (no touch,
    # marks), home (HOME line replay), gyro (accumulated angles to turns), grav (gravity).
    rec_ok=1
    RC=$LV/rec; rm -rf "$RC"; mkdir -p "$RC"
    for c in touch plain home gyro grav; do
      case $c in
        touch) prog=b_hid_record; n=40; smp="0x001 0 0 at=2:0x003:0x00640032:1:0,0 at=7:0x003:0x00780032:1:0,0 at=12:0x002:0:0:-100,120 at=17:0x002:0:0:50,-60 at=22:0:0:0:0,0" ;;
        plain) prog=b_hid_record; n=40; smp="0x001 0 0 at=5:0x002:0:0:-100,120 at=11:0x002:0:0:156,-156 at=16:0:0:0:0,0 mark=8 mark=14" ;;
        home) prog=b_apt_boundary; n=30; smp="0 0 0 event=home" ;;
        gyro) prog=b_hid_record; n=40; smp="0x001 0 0 gyro=-256,5,0 at=5:0x001:0:0:0,0:256,5,0 at=11:0x001:0:0:0,0:256,-65531,90 at=16:0:0:0:0,0:256,-65531,90" ;;
        grav) prog=b_hid_record; n=40; smp="0x001 0 0 grav=0,0,512 at=5:0x001:0:0:0,0:0,0,0:0,356,368 at=11:0x001:0:0:0,0:0,0,0:0,0,0 at=16:0:0:0:0,0:0,0,0:-5,-512,7" ;;
      esac
      set +e
      # shellcheck disable=SC2086
      timeout -s KILL 120 "$BUILD/boundary/t_input" live "$RC/$c.bin" $smp -- sh tools/run-guest.sh "$FIX/guest/$prog.elf" 30 "$FIX/guest/guest" --save-dir "$(save_dir "$prog" "rec-$c")" --frames "$n" --boundary "$RC/$c.bin" --record-input "$RC/$c.input" >"$RC/$c-app.txt" 2>&1; arc=$?
      sh tools/run-guest.sh "$FIX/guest/$prog.elf" 30 "$FIX/guest/guest" --save-dir "$(save_dir "$prog" "rec-$c")" --frames "$n" --input-script "$RC/$c.input" >"$RC/$c-rep.txt" 2>&1; rrc=$?
      set -e
      dbg_a=$(grep -a '^debug: ' "$RC/$c-app.txt" | tr '\n' '|'); dbg_r=$(grep -a '^debug: ' "$RC/$c-rep.txt" | tr '\n' '|')
      apt_a=$(grep -a '^guest: APT \|^guest: input frame [0-9]* gyro \|^guest: input frame [0-9]* gravity ' "$RC/$c-app.txt" | tr '\n' '|')
      apt_r=$(grep -a '^guest: APT \|^guest: input frame [0-9]* gyro \|^guest: input frame [0-9]* gravity ' "$RC/$c-rep.txt" | tr '\n' '|')
      form=1
      case $c in
        touch) [ "$(sed -n 2p "$RC/$c.input")" = "1 A TOUCH up" ] || form=0
               [ "$(stat -c %a "$RC/$c.input")" = 600 ] || form=0
               [ "$(grep -c '^@ open /rec.bin$' "$RC/$c.input")" -eq 2 ] && grep -q '^+[0-9]* none$' "$RC/$c.input" &&
               grep -q ' A+B TOUCH 50 100$' "$RC/$c.input" && grep -q ' A+B TOUCH 50 120$' "$RC/$c.input" &&
               grep -q ' B CPAD -100 120$' "$RC/$c.input" && grep -q ' B CPAD 50 -60$' "$RC/$c.input" &&
               [ "$(grep -a '^guest: input anchor' "$RC/$c-rep.txt" | tr '\n' '|')" = "guest: input anchor 1 open /rec.bin at frame 6|guest: input anchor 2 open /rec.bin at frame 6|" ] || form=0 ;;
        plain) [ "$(sed -n 2p "$RC/$c.input")" = "1 A TOUCH up" ] && ! grep -q ' TOUCH [0-9]' "$RC/$c.input" || form=0
               marks_log=$(sed -n 's/^guest: input mark \([0-9]*\) at frame \([0-9]*\)$/\1 \2/p' "$RC/$c-app.txt" | tr '\n' '|')
               marks_rec=$(sed -n 's/^# mark \([0-9]*\) at frame \([0-9]*\)$/\1 \2/p' "$RC/$c.input" | tr '\n' '|')
               case $marks_log in "1 "*"|2 "*"|") ;; *) form=0 ;; esac
               [ "$marks_log" = "$marks_rec" ] && ! grep -aq '^guest: input mark' "$RC/$c-rep.txt" || form=0 ;;
        home) grep -q '^[0-9]* HOME$' "$RC/$c.input" && [ "$dbg_a" = "debug: apt_boundary 1 11|debug: PASS apt_boundary|" ] || form=0 ;;
        gyro) turns=$(sed -n 's/^guest: input frame [0-9]* gyro //p' "$RC/$c-app.txt" | tr '\n' '|')
              [ "$turns" = "512 0 0|0 0 0|0 -65536 90|0 0 0|" ] &&
              [ "$(grep -c ' GYRO ' "$RC/$c.input")" -eq 2 ] && grep -q '^+\?[0-9]* A GYRO 512 0 0$' "$RC/$c.input" &&
              grep -q '^+\?[0-9]* A GYRO 0 -65536 90$' "$RC/$c.input" || form=0 ;;
        grav) gravs=$(sed -n 's/^guest: input frame [0-9]* gravity //p' "$RC/$c-app.txt" | tr '\n' '|')
              [ "$gravs" = "0 0 512|0 0 0|-5 -512 7|" ] && [ "$(grep -c ' GRAV ' "$RC/$c.input")" -eq 3 ] &&
              grep -q '^1 A GRAV 0 0 512 TOUCH up$' "$RC/$c.input" && grep -q '^+\?[0-9]* A GRAV 0 356 368$' "$RC/$c.input" &&
              grep -q '^+\?[0-9]* none GRAV -5 -512 7$' "$RC/$c.input" || form=0 ;;
      esac
      if [ "$arc" -ne 0 ] || ! grep -aqx "t_input: command exit 4" "$RC/$c-app.txt" || [ "$rrc" -ne 4 ] ||
         [ "$(tail -n 1 "$RC/$c.input")" != "# end at frame $n" ] || [ "$form" -ne 1 ] ||
         [ -z "$dbg_a" ] || [ "$dbg_a" != "$dbg_r" ] || [ "$apt_a" != "$apt_r" ] ||
         grep -aq 'FAIL\|STOP' "$RC/$c-app.txt" "$RC/$c-rep.txt"; then
        echo "FAIL: --record-input case $c (exit $arc, replay $rrc, form $form):"; sed 's/^/      /' "$RC/$c.input" | head -n 12
        diff "$RC/$c-app.txt" "$RC/$c-rep.txt" | grep -a '^[<>] \(debug\|guest: APT\)' | head -n 4; rec_ok=0; fail=1
      fi
    done
    set +e
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --input-script "$FIX/in-ok.txt" --record-input "$RC/both.input" >"$RC/both.txt" 2>&1; brc=$?
    set -e
    if [ "$brc" -ne 2 ] || [ "$(grep -a '^guest: FAIL' "$RC/both.txt")" != "guest: FAIL record-input: with --input-script the script is the record" ]; then
      echo "FAIL: --record-input with --input-script was not refused (exit $brc)"; rec_ok=0; fail=1
    fi
    # --gx-hash: f_boundary_draw hands one command list a frame to the GPU, so --gx-hash 2 over 6
    # frames prints frames 2, 4, 6 with 2, 4, 6 lists, three different hashes, the same lines in a
    # second run; a bad interval is refused.
    gx1=$(sh tools/run-guest.sh "$FIX/guest/f_boundary_draw.elf" 30 "$FIX/guest/guest" --romfs "$ROMFS" --save-dir "$(save_dir f_boundary_draw gx)" --frames 6 --gx-hash 2 2>&1 | grep -a '^guest: gx ' | tr '\n' '|' || true)
    gx2=$(sh tools/run-guest.sh "$FIX/guest/f_boundary_draw.elf" 30 "$FIX/guest/guest" --romfs "$ROMFS" --save-dir "$(save_dir f_boundary_draw gx)" --frames 6 --gx-hash 2 2>&1 | grep -a '^guest: gx ' | tr '\n' '|' || true)
    gxform=$(echo "$gx1" | sed 's/ hash [0-9a-f]\{16\}|/|/g')
    gxdist=$(echo "$gx1" | tr '|' '\n' | sed -n 's/.* hash //p' | sort -u | wc -l)
    if [ "$gxform" != "guest: gx frame 2 lists 2|guest: gx frame 4 lists 4|guest: gx frame 6 lists 6|" ] || [ "$gxdist" -ne 3 ] || [ "$gx1" != "$gx2" ]; then
      echo "FAIL: --gx-hash: '$gx1' then '$gx2'"; rec_ok=0; fail=1
    fi
    for v in 0 1000001 -1 x 2x; do
      set +e
      sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --gx-hash "$v" >"$RC/gx-bad.txt" 2>&1; grc=$?
      set -e
      [ "$grc" -eq 2 ] && [ "$(grep -a '^guest: FAIL' "$RC/gx-bad.txt")" = "guest: FAIL gx-hash: not a number of frames from 1 to 1000000" ] ||
        { echo "FAIL: --gx-hash $v was not refused (exit $grc)"; rec_ok=0; fail=1; }
    done
    if [ "$rec_ok" -eq 1 ]; then
      echo "ok:   --record-input writes what HID took from the app (buttons, circle pad, touch, HOME, save opens as anchors, marks as comments, the gyroscope's turns, the gravity) and replays to the same HID bytes, APT notifications and turns; refused with --input-script; --gx-hash prints the command lists' fingerprint, the same in two runs"
    fi
    # Record edge cases: a line after several pending anchors counts from the last; a Y-only
    # stick; a stale record file is made anew; SLEEP and held HOMEs replay; one line per mark; a
    # record path that is a symbolic link is refused and its target untouched; the GX fingerprint
    # equals FNV-1a 64 over every 32-bit word of every LIST record of the capture before the
    # frame, in order, and the count equals theirs.
    r150f_ok=1
    RF=$LV/rec150f; rm -rf "$RF"; mkdir -p "$RF"
    for c in gap sleep again; do
      case $c in
        gap) prog=b_hid_record; n=40; smp="0x001 0 0 cpad=0,80 at=31:0x001:0:1:0,80"
             awk 'BEGIN { for (i = 1; i <= 2000; ++i) print "9 none" }' >"$RF/$c.input" ;;
        sleep) prog=b_apt_boundary_sleep; n=50; smp="0 0 0 event=sleep later=15:home" ;;
        again) prog=b_apt_boundary; n=30; smp="0 0 0 event=home later=6:home" ;;
      esac
      set +e
      # shellcheck disable=SC2086
      timeout -s KILL 120 "$BUILD/boundary/t_input" live "$RF/$c.bin" $smp -- sh tools/run-guest.sh "$FIX/guest/$prog.elf" 30 "$FIX/guest/guest" --save-dir "$(save_dir "$prog" "rec150-$c")" --frames "$n" --boundary "$RF/$c.bin" --record-input "$RF/$c.input" >"$RF/$c-app.txt" 2>&1; arc=$?
      sh tools/run-guest.sh "$FIX/guest/$prog.elf" 30 "$FIX/guest/guest" --save-dir "$(save_dir "$prog" "rec150-$c")" --frames "$n" --input-script "$RF/$c.input" >"$RF/$c-rep.txt" 2>&1; rrc=$?
      set -e
      dbg_a=$(grep -a '^debug: ' "$RF/$c-app.txt" | tr '\n' '|'); dbg_r=$(grep -a '^debug: ' "$RF/$c-rep.txt" | tr '\n' '|')
      apt_a=$(grep -a '^guest: APT ' "$RF/$c-app.txt" | tr '\n' '|'); apt_r=$(grep -a '^guest: APT ' "$RF/$c-rep.txt" | tr '\n' '|')
      form=1
      case $c in
        gap) [ "$(sed -n 2p "$RF/$c.input")" = "1 A CPAD 0 80 TOUCH up" ] && ! grep -q '^9 none$' "$RF/$c.input" &&
             [ "$(grep -c '^# --record-input' "$RF/$c.input")" -eq 1 ] &&
             [ "$(sed -n '3,5p' "$RF/$c.input" | tr '\n' '|')" = "@ open /rec.bin|@ open /rec.bin|@ open /rec.bin|" ] &&
             [ "$(sed -n 6p "$RF/$c.input" | sed 's/^+[0-9]* //')" = "A CPAD 0 80 TOUCH 0 0" ] &&
             [ "$(grep -a '^guest: input anchor' "$RF/$c-rep.txt" | sed 's/^guest: input anchor \([0-9]\) open \/rec.bin at frame /\1 /' | tr '\n' '|')" = "1 6|2 6|3 30|" ] || form=0 ;;
        sleep) [ "$(grep -c '^[0-9]* SLEEP$' "$RF/$c.input")" -eq 1 ] && [ "$(grep -c '^[0-9]* HOME$' "$RF/$c.input")" -eq 1 ] &&
               [ "$dbg_a" = "debug: apt_boundary 3 5 6 1 11|debug: PASS apt_boundary|" ] || form=0 ;;
        again) [ "$(grep -c '^[0-9]* HOME$' "$RF/$c.input")" -eq 2 ] &&
               [ "$dbg_a" = "debug: apt_boundary 1 11 1 11|debug: PASS apt_boundary|" ] || form=0 ;;
      esac
      if [ "$arc" -ne 0 ] || ! grep -aqx "t_input: command exit 4" "$RF/$c-app.txt" || [ "$rrc" -ne 4 ] ||
         [ "$(tail -n 1 "$RF/$c.input")" != "# end at frame $n" ] || [ "$form" -ne 1 ] ||
         [ -z "$dbg_a" ] || [ "$dbg_a" != "$dbg_r" ] || [ "$apt_a" != "$apt_r" ] ||
         grep -aq 'FAIL\|STOP' "$RF/$c-app.txt" "$RF/$c-rep.txt"; then
        echo "FAIL: --record-input edge case $c (exit $arc, replay $rrc, form $form):"; sed 's/^/      /' "$RF/$c.input" | head -n 8
        diff "$RF/$c-app.txt" "$RF/$c-rep.txt" | grep -a '^[<>] \(debug\|guest: APT\)' | head -n 4; r150f_ok=0; fail=1
      fi
    done
    if [ "$(grep -ac '^guest: input mark ' "$RC/plain-app.txt")" -ne 2 ] || [ "$(grep -c '^# mark ' "$RC/plain.input")" -ne 2 ]; then
      echo "FAIL: --record-input marks: $(grep -ac '^guest: input mark ' "$RC/plain-app.txt") log lines, $(grep -c '^# mark ' "$RC/plain.input") record lines (want 2 and 2)"; r150f_ok=0; fail=1
    fi
    printf 'keep\n' >"$RF/target.txt"; ln -s target.txt "$RF/link.input"
    set +e
    sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --record-input "$RF/link.input" >"$RF/link.txt" 2>&1; lrc=$?
    set -e
    if [ "$lrc" -ne 2 ] || [ "$(grep -a '^guest: FAIL' "$RF/link.txt")" != "guest: FAIL record-input: cannot create the file" ] ||
       [ "$(cat "$RF/target.txt")" != "keep" ]; then
      echo "FAIL: --record-input through a symbolic link was not refused (exit $lrc)"; r150f_ok=0; fail=1
    fi
    set +e
    sh tools/run-guest.sh "$FIX/guest/f_boundary_draw.elf" 30 "$FIX/guest/guest" --romfs "$ROMFS" --save-dir "$(save_dir f_boundary_draw gxcap)" --frames 6 --gx-hash 3 --capture "$RF/gxcap" >"$RF/gx.txt" 2>&1
    set -e
    gx_log=$(sed -n 's/^guest: gx frame \([0-9]*\) lists \([0-9]*\) hash \([0-9a-f]*\)$/\1 \2 \3/p' "$RF/gx.txt" | tr '\n' '|')
    gx_cap=$(python3 - "$RF/gxcap/capture.bin" 3 6 <<'EOF'
import struct, sys
data = open(sys.argv[1], "rb").read()
at, lists, h, out = 16, 0, 14695981039346656037, {}
want = [int(a) for a in sys.argv[2:]]
while at + 16 <= len(data):
    magic, frame, size, count = struct.unpack_from("<4I", data, at)
    if magic != 0x4D415246 or size < 16:
        break
    for f in want:
        if f == frame:
            out[f] = (lists, h)
    p = at + 16
    for _ in range(count):
        kind, rsize = struct.unpack_from("<2I", data, p)
        if kind == 2:  # LIST: address, size, the list's bytes
            n = struct.unpack_from("<I", data, p + 12)[0]
            for (w,) in struct.iter_unpack("<I", data[p + 16:p + 16 + n]):
                h = ((h ^ w) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
            lists += 1
        p += rsize
    at += size
for f in want:
    if f not in out:
        out[f] = (lists, h)
print("".join("%d %d %016x|" % (f, out[f][0], out[f][1]) for f in want))
EOF
)
    if [ -z "$gx_log" ] || [ "$gx_log" != "$gx_cap" ]; then
      echo "FAIL: --gx-hash '$gx_log', the capture's lists '$gx_cap'"; r150f_ok=0; fail=1
    fi
    if [ "$r150f_ok" -eq 1 ]; then
      echo "ok:   --record-input edge cases: pending anchors count from the last; a Y-only stick; a stale record file is made anew; SLEEP and held HOMEs replay; one line per mark; no record through a link; the GX fingerprint is every list's words"
    fi
    # b_apt_boundary_sleep: the notification thread stays 8 pairs in each stretch of a sleep; the
    # app writes SLEEP before the start and HOME once it read frame 7 (query: SLEEP_QUERY taken,
    # no reply yet), 15 (accepted) or 23 (awake: SLEEP_AWAKE still queued). HOME is held until the
    # sleep is over, then taken (3 5 6 1 11). With --input-script ("10 SLEEP") and HOME before
    # the start, the app's event is not read: 3 5 6, no app line.
    in138f_ok=1
    printf '10 SLEEP\n' >"$LV/ev138-sleep.input"
    for c in query accepted awake script; do
      ev="event=sleep"; scr=""
      want_seq="3 5 6 1 11"
      want_log="app SLEEP held|app SLEEP queued|APT notification 3|app HOME held|APT the shell opens|app HOME queued|APT notification 1|APT JumpToHomeMenu|"
      case $c in
        query) ev="$ev later=7:home" ;;
        accepted) ev="$ev later=15:home" ;;
        awake) ev="$ev later=23:home"
               want_log="app SLEEP held|app SLEEP queued|APT notification 3|APT the shell opens|app HOME held|app HOME queued|APT notification 1|APT JumpToHomeMenu|" ;;
        script) ev="event=home"; scr="--input-script $LV/ev138-sleep.input"; want_seq="3 5 6"
                want_log="APT notification 3|APT the shell opens|" ;;
      esac
      set +e
      # shellcheck disable=SC2086
      timeout -s KILL 120 "$BUILD/boundary/t_input" live "$LV/ev138-$c.bin" 0 0 0 $ev -- sh tools/run-guest.sh "$FIX/guest/b_apt_boundary_sleep.elf" 50 "$FIX/guest/guest" --save-dir "$(save_dir b_apt_boundary_sleep "ev138-$c")" --frames 50 --boundary "$LV/ev138-$c.bin" $scr >"$LV/ev138-$c.txt" 2>&1; erc=$?
      set -e
      seq=$(sed -n 's/^debug: apt_boundary //p' "$LV/ev138-$c.txt")
      log=$(grep -a '^guest: app \|^guest: APT ' "$LV/ev138-$c.txt" |
            sed -e 's/^guest: \(app [A-Z]*\) at frame [0-9]* \(held\|queued\).*/\1 \2/' \
                -e 's/^guest: \(APT notification [0-9]*\).*/\1/' -e 's/^guest: \(APT JumpToHomeMenu\).*/\1/' \
                -e 's/^guest: \(APT the shell opens\).*/\1/' | tr '\n' '|')
      if [ "$erc" -ne 0 ] || ! grep -aqx "t_input: command exit 4" "$LV/ev138-$c.txt" ||
         ! grep -aqx 'debug: PASS apt_boundary' "$LV/ev138-$c.txt" || grep -aq 'FAIL\|STOP' "$LV/ev138-$c.txt" ||
         [ "$(grep -a '^guest: ' "$LV/ev138-$c.txt" | tail -n 1)" != "guest: END after 50 frames" ] ||
         [ "$seq" != "$want_seq" ] || [ "$log" != "$want_log" ]; then
        echo "FAIL: b_apt_boundary_sleep case $c (exit $erc): notifications '$seq' (want '$want_seq'), log '$log' (want '$want_log')"
        grep -a '^guest: STOP\|^debug: FAIL\|^t_input' "$LV/ev138-$c.txt" | tail -n 3; in138f_ok=0; fail=1
      fi
    done
    if [ "$in138f_ok" -eq 1 ]; then
      echo "ok:   an app event during each stretch of a sleep is held until the sleep is over; with a script the app's event is not read"
    fi
    # The guest's audio frames into the boundary's audio ring. Under tests/boundary/t_audio live
    # (a consumer reading the ring on its own thread, and every frame), the guest with --boundary
    # and --audio-out: the ring carries exactly the bytes of the WAV's data, every audio frame
    # once, no wait timed out, none dropped. f_dsp_frame_count makes 4094 frames (the ring wraps;
    # the guest waits at the high-water mark), t_dsp_mix_pcm 8 frames of the mixer's tones.
    au_ok=1
    for c in "f_dsp_frame_count|--frames 1200|4|4094" "t_dsp_mix_pcm||0|8"; do
      an=${c%%|*}; r=${c#*|}; aargs=${r%%|*}; r=${r#*|}; aexit=${r%%|*}; afr=${r#*|}
      rm -f "$LV/au-$an.bin" "$LV/au-$an.wav" "$LV/au-$an.raw"
      set +e
      # shellcheck disable=SC2086
      timeout -s KILL 120 "$BUILD/boundary/t_audio" live "$LV/au-$an.bin" "$LV/au-$an.raw" -- sh tools/run-guest.sh "$FIX/guest/$an.elf" 60 "$FIX/guest/guest" --romfs "$ROMFS" --save-dir "$(save_dir "$an" "au-$an")" $aargs --boundary "$LV/au-$an.bin" --audio-out "$LV/au-$an.wav" >"$LV/au-$an.txt" 2>&1; arc=$?
      set -e
      if [ "$arc" -ne 0 ] || ! grep -aqx "t_audio: command exit $aexit" "$LV/au-$an.txt" ||
         ! grep -aq "^t_audio: [0-9]* frames, $afr audio frames, timeouts guest 0 audio 0, dropped 0\$" "$LV/au-$an.txt" ||
         ! tail -c +45 "$LV/au-$an.wav" | cmp -s - "$LV/au-$an.raw"; then
        echo "FAIL: the audio ring under $an (exit $arc):"; grep -a '^t_audio\|^guest: \|^dsp:' "$LV/au-$an.txt" | tail -n 4; au_ok=0; fail=1
      fi
    done
    if [ "$au_ok" -eq 1 ]; then
      echo "ok:   the guest's audio frames cross the boundary's audio ring as --audio-out writes them (4094 and 8 frames)"
    fi
    # Without a consumer (audio_consumer 0) the same program, which makes 4094 audio frames,
    # writes nothing into the ring: audio_written 0, nothing read, no timeout.
    rm -f "$LV/au-nc.bin" "$LV/au-nc.raw" "$LV/au-nc.wav"
    set +e
    timeout -s KILL 120 "$BUILD/boundary/t_audio" live-noconsumer "$LV/au-nc.bin" "$LV/au-nc.raw" -- sh tools/run-guest.sh "$FIX/guest/f_dsp_frame_count.elf" 60 "$FIX/guest/guest" --romfs "$ROMFS" --save-dir "$(save_dir f_dsp_frame_count au-nc)" --frames 1200 --boundary "$LV/au-nc.bin" --audio-out "$LV/au-nc.wav" >"$LV/au-nc.txt" 2>&1; ncrc=$?
    set -e
    if [ "$ncrc" -eq 0 ] && grep -aqx 't_audio: audio_written 0' "$LV/au-nc.txt" &&
       grep -aqx 't_audio: command exit 4' "$LV/au-nc.txt" &&
       grep -aq '^t_audio: [0-9]* frames, 0 audio frames, timeouts guest 0 audio 0, dropped 0$' "$LV/au-nc.txt" &&
       [ "$(grep -a '^dsp: ' "$LV/au-nc.txt")" = "dsp: 4094 audio frames" ]; then
      echo "ok:   with no consumer the guest's 4094 audio frames never touch the audio ring (audio_written 0)"
    else
      echo "FAIL: the audio ring without a consumer (exit $ncrc):"; grep -a '^t_audio\|^guest: \|^dsp:' "$LV/au-nc.txt" | tail -n 5; fail=1
    fi
    # The guest's three audio-ring end paths in capture_boundary_audio. With a consumer that
    # reads nothing and a high-water mark of 1, the guest writes its first audio frame and waits
    # at the next inside its audio frame. Asking it to stop ends it with exit 5 and its line.
    # The guest has no GSP session or VBlank relay, so no frame publish can take the stop at
    # the frame queue while it runs; if the audio path ignored kStop, the program would wake
    # for its three audio frames and exit 0 by ExitProcess instead (with its PASS line, though
    # at_exit's publish may print the same END line).
    rm -f "$LV/au-stop.bin" "$LV/au-stop.raw"
    set +e
    timeout -s KILL 120 "$BUILD/boundary/t_audio" live "$LV/au-stop.bin" "$LV/au-stop.raw" --stop-at-wait 0 --high-water 1 --wait-ms 2000 -- sh tools/run-guest.sh "$FIX/guest/b_dsp_audio_stop.elf" 60 "$FIX/guest/guest" --romfs "$ROMFS" --save-dir "$(save_dir b_dsp_audio_stop au-stop)" --boundary "$LV/au-stop.bin" >"$LV/au-stop.txt" 2>&1; stprc=$?
    set -e
    if [ "$stprc" -eq 0 ] && grep -aqx 't_audio: command exit 5' "$LV/au-stop.txt" &&
       grep -aqx 't_audio: audio_written 1' "$LV/au-stop.txt" &&
       grep -aqx 'guest: END the app asked to stop after 0 frames' "$LV/au-stop.txt" &&
       grep -aq '^t_audio: 0 frames, 0 audio frames, timeouts guest 0 audio 0, dropped 0$' "$LV/au-stop.txt" &&
       ! grep -aqx 'debug: PASS dsp_audio_stop' "$LV/au-stop.txt" &&
       ! grep -aqx 'guest: EXIT ExitProcess' "$LV/au-stop.txt"; then
      echo "ok:   the app's stop request while the guest waits at the audio ring ends it with exit 5"
    else
      echo "FAIL: the app's stop at the audio ring (exit $stprc):"; grep -a '^t_audio\|^guest: END\|^guest: STOP\|^debug: PASS' "$LV/au-stop.txt" | tail -n 4; fail=1
    fi
    # The app dies while the guest waits at the ring: it exits at once, releasing its lock, and
    # the guest's wait times out, counts one audio timeout and ends with exit 6 and its line.
    rm -f "$LV/au-gone.bin" "$LV/au-gone.raw" "$LV/au-gone.rc"
    set +e
    timeout -s KILL 120 "$BUILD/boundary/t_audio" live "$LV/au-gone.bin" "$LV/au-gone.raw" --gone-at-wait 0 --high-water 1 --wait-ms 1000 -- sh -c 'sh tools/run-guest.sh "$@"; echo $? >"$0"' "$LV/au-gone.rc" "$FIX/guest/f_dsp_frame_count.elf" 60 "$FIX/guest/guest" --romfs "$ROMFS" --save-dir "$(save_dir f_dsp_frame_count au-gone)" --frames 100 --boundary "$LV/au-gone.bin" >"$LV/au-gone.txt" 2>&1; gonerc=$?
    i=0; while [ ! -s "$LV/au-gone.rc" ] && [ "$i" -lt 150 ]; do sleep 0.2; i=$((i + 1)); done
    set -e
    if [ "$gonerc" -eq 0 ] && [ "$(cat "$LV/au-gone.rc" 2>/dev/null)" = 6 ] &&
       grep -aqx 't_audio: dying at the audio ring wait' "$LV/au-gone.txt" &&
       grep -aqx 'guest: END the app is gone after 0 frames' "$LV/au-gone.txt"; then
      echo "ok:   a guest whose app died while waiting at the audio ring ends with exit 6"
    else
      echo "FAIL: the app's death at the audio ring (t_audio exit $gonerc, guest exit $(cat "$LV/au-gone.rc" 2>/dev/null)):"; grep -a '^t_audio\|^guest: END\|^guest: STOP' "$LV/au-gone.txt" | tail -n 4; fail=1
    fi
    # A ring index ahead of audio_written stops the guest by name (exit 3).
    rm -f "$LV/au-bad.bin" "$LV/au-bad.raw"
    set +e
    timeout -s KILL 120 "$BUILD/boundary/t_audio" live "$LV/au-bad.bin" "$LV/au-bad.raw" --bad-read 1 -- sh tools/run-guest.sh "$FIX/guest/f_dsp_frame_count.elf" 60 "$FIX/guest/guest" --romfs "$ROMFS" --save-dir "$(save_dir f_dsp_frame_count au-bad)" --frames 100 --boundary "$LV/au-bad.bin" >"$LV/au-bad.txt" 2>&1; badrc=$?
    set -e
    if [ "$badrc" -eq 0 ] && grep -aqx 't_audio: command exit 3' "$LV/au-bad.txt" &&
       grep -aqx 'guest: STOP boundary: audio_read 1 is not within the ring behind audio_written 0' "$LV/au-bad.txt"; then
      echo "ok:   an audio_read ahead of audio_written stops the guest at the audio ring with exit 3"
    else
      echo "FAIL: the broken audio ring index (exit $badrc):"; grep -a '^t_audio\|^guest: END\|^guest: STOP' "$LV/au-bad.txt" | tail -n 4; fail=1
    fi
    # --measure's dsp time with the audio ring in use. The same program, capture and block size
    # run twice: without a consumer (live-noconsumer: no ring wait) and under t_audio live with
    # a consumer that reads one frame every 1000 us, so the guest waits at the ring's high-water
    # mark on every audio frame (the MEASURE lines show about 3.4 ms of wait per game frame
    # against 0.08 ms of dsp in this run). The ring wait is the wait stage, excluded from the
    # game's figure and from dsp:
    # the paced dsp stays at the baseline and inside the game's figure, while a ring wait left
    # in dsp would exceed both, and omitting the wait stage would leave wait near the baseline's
    # zero. Every paced line: 0 < dsp <= game and wait > 1 ms per frame; the paced dsp median
    # at most 3 times the baseline's; the last 5 blocks' median dsp at most twice the first 5
    # blocks' (a dsp time not reset at each block's start would grow block by block).
    rm -rf "$LV/fm-cap" "$LV/fm0-cap" "$LV/fm.bin" "$LV/fm.raw" "$LV/fm0.bin" "$LV/fm0.raw"
    set +e
    timeout -s KILL 120 "$BUILD/boundary/t_audio" live-noconsumer "$LV/fm0.bin" "$LV/fm0.raw" -- sh tools/run-guest.sh "$FIX/guest/f_dsp_frame_count.elf" 60 "$FIX/guest/guest" --romfs "$ROMFS" --save-dir "$(save_dir f_dsp_frame_count fm0)" --frames 400 --capture "$LV/fm0-cap" --measure 25 --boundary "$LV/fm0.bin" >"$LV/fm0.txt" 2>&1; fm0rc=$?
    timeout -s KILL 120 "$BUILD/boundary/t_audio" live "$LV/fm.bin" "$LV/fm.raw" --read-max 1 --read-pause-us 1000 -- sh tools/run-guest.sh "$FIX/guest/f_dsp_frame_count.elf" 60 "$FIX/guest/guest" --romfs "$ROMFS" --save-dir "$(save_dir f_dsp_frame_count fm)" --frames 400 --capture "$LV/fm-cap" --measure 25 --boundary "$LV/fm.bin" >"$LV/fm.txt" 2>&1; fmrc=$?
    set -e
    fm_ok=$(python3 - "$LV/fm0.txt" "$LV/fm.txt" <<'PY'
import re, sys
pat = re.compile(r"\| game ([0-9.]+) \|.* \| wait ([0-9.]+) .* \| in the game: dsp ([0-9.]+) ms per frame")
def read(path):
    lines = [l.rstrip("\n") for l in open(path, errors="replace") if l.startswith("guest: MEASURE frames ")]
    got = [pat.search(l) for l in lines]
    if len(lines) != 15 or not all(got):
        return None
    return [(float(m.group(1)), float(m.group(2)), float(m.group(3))) for m in got]
base = read(sys.argv[1])
paced = read(sys.argv[2])
ok = base is not None and paced is not None
if ok:
    med = lambda v: sorted(v)[len(v) // 2]
    base_game = [g for g, w, d in base]
    base_dsp = [d for g, w, d in base]
    game = [g for g, w, d in paced]
    wait = [w for g, w, d in paced]
    dsp = [d for g, w, d in paced]
    ok = all(0 < d <= g for g, d in zip(base_game, base_dsp)) and \
         all(0 < d <= g for g, d in zip(game, dsp)) and \
         all(w > 1.0 for w in wait) and \
         med(dsp) <= 3 * med(base_dsp) and \
         med(dsp[-5:]) <= 2 * med(dsp[:5])
print(1 if ok else 0)
PY
)
    if [ "$fm0rc" -eq 0 ] && [ "$fmrc" -eq 0 ] && grep -aqx 't_audio: command exit 4' "$LV/fm0.txt" &&
       grep -aqx 't_audio: audio_written 0' "$LV/fm0.txt" && grep -aqx 't_audio: command exit 4' "$LV/fm.txt" &&
       grep -aq '^t_audio: [0-9]* frames, [1-9][0-9]* audio frames, timeouts guest 0 audio 0, dropped 0$' "$LV/fm.txt" &&
       [ "$fm_ok" = 1 ]; then
      echo "ok:   --measure's dsp time with the audio ring in use: inside the game's figure in each of 15 blocks, without the ring's wait, reset per block"
    else
      echo "FAIL: --measure's dsp time with the audio ring (exit $fm0rc, $fmrc, check $fm_ok):"; grep -a '^t_audio\|^guest: MEASURE' "$LV/fm0.txt" "$LV/fm.txt" | tail -n 5; fail=1
    fi
    # --svc-trace and tools/trace-diff.py.
    # (1) --svc-trace writes each call with the thread slot plus one, and at SendSyncRequest the
    # request's first four words and a ret line with the reply's; the stderr svc lines stay as
    # they were; a file that cannot be made is refused before the game starts. This title asks
    # for APT:A, whose request words are 3a545041, 00000041, 5.
    if [ -x "$FIX/guest/guest" ] && [ -e "$FIX/guest/s_apt_no_commands.elf" ]; then
      TD="$FIX/trace-diff"; rm -rf "$TD"; mkdir -p "$TD"
      ROMFS="$FIX/guest/romfs.bin:0x1000:0x1800"
      set +e
      sh tools/run-guest.sh "$FIX/guest/s_apt_no_commands.elf" 30 "$FIX/guest/guest" --romfs "$ROMFS" --save-dir "$TD/save-trace" --svc-trace "$TD/t.txt" >"$TD/log.txt" 2>&1; trc=$?
      sh tools/run-guest.sh "$FIX/guest/s_apt_no_commands.elf" 30 "$FIX/guest/guest" --romfs "$ROMFS" --save-dir "$TD/save-plain" >"$TD/plain.txt" 2>&1
      sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --svc-trace "$TD/no-such-dir/t.txt" >"$TD/bad.txt" 2>&1; brc=$?
      sh tools/run-guest.sh "$FIX/guest/smoke.elf" 30 "$FIX/guest/guest" --svc-trace "$TD/dup1.txt" --svc-trace "$TD/dup2.txt" >"$TD/dup.txt" 2>&1; drc=$?
      set -e
      got=$(grep -a '^svc 0x32\|^ret' "$TD/t.txt" | sed 's/ r0=.* site=/ site=/' | sed 's/^\(ret th=1\) site=[0-9a-f]* /\1 /' | tr '\n' '|')
      want='svc 0x32 th=1 site=*cmd=00050100,3a545041,00000041,00000005|ret th=1 r0=00000000 reply=00050042,00000000,*|svc 0x32 th=1 site=*cmd=002d0000,*|'
      # shellcheck disable=SC2254
      case "$got" in
        $want) shape=1 ;;
        *) shape=0 ;;
      esac
      if [ "$trc" -eq 3 ] && [ "$shape" -eq 1 ] && [ "$(grep -c '^svc 0x2d th=1 ' "$TD/t.txt")" -eq 1 ] &&
         [ "$(grep -a '^svc ' "$TD/log.txt")" = "$(grep -a '^svc ' "$TD/plain.txt")" ] &&
         [ "$brc" -eq 2 ] && grep -q '^guest: FAIL svc-trace: cannot create the file$' "$TD/bad.txt" &&
         ! grep -q '^guest: enter' "$TD/bad.txt" &&
         [ "$drc" -eq 2 ] && grep -q '^guest: FAIL svc-trace: duplicate --svc-trace$' "$TD/dup.txt" &&
         ! grep -q '^guest: enter' "$TD/dup.txt"; then
        echo "ok:   --svc-trace writes the thread, the request's and the reply's words, keeps the log, and refuses a bad or duplicate file"
      else
        echo "FAIL: --svc-trace (exit $trc, bad file exit $brc, duplicate exit $drc): $got"; fail=1
      fi
    fi
    # (2) tools/trace-diff.py on synthetic traces: other handle values, thread numbers and
    # interleaving are no difference; a changed result is, with both values; a request one side
    # makes more is an "only in" run and does not shift the later replies.
    e() { printf 'svc 0x32 th=%s r0=%s r1=00000000 r2=00000000 r3=00000000 r4=1ff82080 lr=00000000 site=%s cmd=%s\n' "$@"; }
    r() { printf 'ret th=%s site=%s r0=00000000 reply=%s\n' "$@"; }
    TS="$FIX/trace-diff-syn"; rm -rf "$TS"; mkdir -p "$TS"
    { e 1 00010003 00100010 00010002,00000020,00000000,00000000; r 1 00100010 00010040,00000000,00000000,00000000
      e 1 00010003 00100020 00050100,3a545041,00000041,00000005; r 1 00100020 00050042,00000000,04000000,00010005
      echo 'svc 0x08 th=1 r0=00000018 r1=00180020 r2=00180028 r3=00180028 r4=fffffffe lr=00100050 site=00100070'
      e 2 00010005 00100030 00010040,00000000,00000000,00000000; r 2 00100030 00010080,00000000,00000000,00000000
      e 1 00010005 00100040 00020080,00000000,00000000,00000000; r 1 00100040 00020040,00000000,00000000,00000000
      e 1 00010005 00100060 00030000,00000000,00000000,00000000; r 1 00100060 00030040,00000000,00000000,00000000
    } >"$TS/ours.txt"
    azahar() {  # <th=1's 2nd APT result> <1: a poll more before it>
      e 1 00020004 00100010 00010002,00000020,00000000,00000000; r 1 00100010 00010040,00000000,00000000,00000000
      e 1 00020004 00100020 00050100,3a545041,00000041,00000005; r 1 00100020 00050042,00000000,04000000,00030009
      e 1 00030009 00100040 00020080,00000000,00000000,00000000; r 1 00100040 00020040,00000000,00000000,00000000
      if [ "$2" -eq 1 ]; then e 1 00030009 00100050 00040000,00000000,00000000,00000000; r 1 00100050 00040040,00000000,00000000,00000000; fi
      e 3 00030009 00100030 00010040,00000000,00000000,00000000; r 3 00100030 00010080,00000000,00000000,00000000
      e 1 00030009 00100060 00030000,00000000,00000000,00000000; r 1 00100060 00030040,"$1",00000000,00000000
    }
    azahar 00000000 0 >"$TS/same.txt"; azahar c8a0cc02 0 >"$TS/result.txt"; azahar 00000000 1 >"$TS/poll.txt"
    set +e
    python3 tools/trace-diff.py "$TS/ours.txt" "$TS/same.txt" >"$TS/same.out" 2>&1; d1=$?
    python3 tools/trace-diff.py "$TS/ours.txt" "$TS/result.txt" >"$TS/result.out" 2>&1; d2=$?
    python3 tools/trace-diff.py "$TS/ours.txt" "$TS/poll.txt" >"$TS/poll.out" 2>&1; d3=$?
    python3 tools/trace-diff.py sites "$TS/ours.txt" >"$TS/sites.out" 2>&1; d4=$?
    set -e
    if [ "$d1" -eq 0 ] && grep -qx 'trace-diff: no difference' "$TS/same.out" &&
       [ "$d2" -eq 1 ] && grep -qx '  ours:   site 00100060 APT:A cmd 00030000 -> r0 00000000 reply 00030040 result 00000000' "$TS/result.out" &&
       grep -qx '  azahar: site 00100060 APT:A cmd 00030000 -> r0 00000000 reply 00030040 result c8a0cc02' "$TS/result.out" &&
       [ "$d3" -eq 1 ] && grep -qx '  only in azahar: APT:A cmd 00040000 (request): 1, first at our request 4' "$TS/poll.out" &&
       ! grep -q '^  reply:' "$TS/poll.out" &&
       [ "$d4" -eq 0 ] && [ "$(tr '\n' '|' <"$TS/sites.out")" = "100010 32|100020 32|100030 32|100040 32|100060 32|100070 8|" ]; then
      echo "ok:   trace-diff names handles by service and threads by first request, reports a changed result and a request more"
    else
      echo "FAIL: trace-diff (exits $d1 $d2 $d3 $d4)"; cat "$TS/same.out" "$TS/result.out" "$TS/poll.out" | head -20; fail=1
    fi
  else
    echo "FAIL: guest loader or its synthetic programs do not build:"; cat "$FIX/guest-build.txt"; fail=1
  fi
else
  echo "FAIL: guest loader checks need the NDK, qemu-arm and unshare"
  fail=1
fi

# --- savestates -------------------------------------------------------------------------------
# tests/guest/state.sh: t_state_kinds, t_state_memory and c_state_ro_heap saved at every frame
# and loaded in a new process print the uninterrupted run's lines, byte for byte (and one
# chained save and load); a state from another image, cut short, of another version or with a
# record of the wrong size is refused by name; a save under --measure is refused and changes
# nothing else.
if [ -x "$FIX/guest/guest" ] && [ -e "$FIX/guest/t_state_kinds.elf" ] && [ -e "$FIX/guest/t_state_memory.elf" ]; then
  # The scripts ran as the background chains started after the build (top of this file).
  set +e
  # shellcheck disable=SC2086
  [ -z "${state_pid:-}" ] || wait $state_pid
  set -e
  if grep -q '^STATE: PASS' "$FIX/state.txt"; then
    echo "ok:   savestates: $(sed -n 's/^STATE: PASS //p' "$FIX/state.txt") (tests/guest/state.sh)"
  else
    echo "FAIL: savestates (tests/guest/state.sh):"; cat "$FIX/state.txt"; fail=1
  fi
  # tests/guest/state_hostile.sh: a state whose records are well formed but one of whose stored
  # addresses no run could have stored ends by name before guest memory is touched.
  if grep -q '^STATE-HOSTILE: PASS' "$FIX/state-hostile.txt"; then
    echo "ok:   savestates: a stored address no run could have stored is refused by name, $(sed -n 's/^STATE-HOSTILE: PASS //p' "$FIX/state-hostile.txt") (tests/guest/state_hostile.sh)"
  else
    echo "FAIL: savestates (tests/guest/state_hostile.sh):"; cat "$FIX/state-hostile.txt"; fail=1
  fi
  # tests/guest/state_live.sh: --state-saves live leaves the player's save files byte for byte;
  # copy (the host's, the default) refuses a --save-dir with any.
  if grep -q '^STATE-LIVE: PASS' "$FIX/state-live.txt"; then
    echo "ok:   savestates and the player's saves: a live load leaves --save-dir's files byte for byte and brings none of the state's, a copy load refuses a --save-dir with files, $(sed -n 's/^STATE-LIVE: PASS //p' "$FIX/state-live.txt") (tests/guest/state_live.sh)"
  else
    echo "FAIL: savestates and the player's saves (tests/guest/state_live.sh):"; cat "$FIX/state-live.txt"; fail=1
  fi
  # tests/guest/state_fuse.sh: a state replaced without RENAME_EXCHANGE, as on Android's shared
  # storage (FUSE answers EINVAL), and a save killed between its two renames.
  if grep -q '^STATE-FUSE: PASS' "$FIX/state-fuse.txt"; then
    echo "ok:   savestates without RENAME_EXCHANGE (FUSE): a second save replaces the first through <dir>.old, a save killed between its renames put back at the next load or save, a foreign <dir>.old refused by name and kept, $(sed -n 's/^STATE-FUSE: PASS //p' "$FIX/state-fuse.txt") (tests/guest/state_fuse.sh)"
  else
    echo "FAIL: savestates without RENAME_EXCHANGE (tests/guest/state_fuse.sh):"; cat "$FIX/state-fuse.txt"; fail=1
  fi
  # tests/guest/state_services.sh: the service programs saved at their frames and loaded in a
  # new process print the uninterrupted run's lines, sound tail and save directory.
  if grep -q '^STATE-SERVICES: PASS' "$FIX/state-services.txt"; then
    echo "ok:   savestates of the services: $(sed -n 's/^STATE-SERVICES: PASS //p' "$FIX/state-services.txt") (tests/guest/state_services.sh)"
  else
    echo "FAIL: savestates of the services (tests/guest/state_services.sh):"; cat "$FIX/state-services.txt"; fail=1
  fi
  # tests/guest/state_frames.sh: f_boundary_draw saved and loaded with --capture and with
  # --boundary under pica-live, and through the app's requests, shows the pictures of the run
  # that was never stopped; a damaged renderer.bin is refused by name.
  if [ -x "$BUILD/pica-live" ] && [ -x "$BUILD/pica-replay" ] && [ -e "$FIX/guest/f_boundary_draw.elf" ]; then
    if grep -q '^STATE-FRAMES: PASS' "$FIX/state-frames.txt"; then
      echo "ok:   savestates with frame records (--capture, --boundary, the app's requests): $(sed -n 's/^STATE-FRAMES: PASS //p' "$FIX/state-frames.txt") (tests/guest/state_frames.sh)"
    else
      echo "FAIL: savestates with frame records (tests/guest/state_frames.sh):"; cat "$FIX/state-frames.txt"; fail=1
    fi
  fi
fi

area_done guest
