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
    # The gyroscope and gravity logs name where a turn or gravity starts or stops, not every
    # change while it is held.
    grav_log=$(grep -a '^guest: input frame [0-9]* gravity ' "$FIX/guest-f_hid_accel_gravity.txt" | tr '\n' '|')
    gyro_disable_log=$(grep -a '^guest: input frame [0-9]* gyro ' "$FIX/guest-f_hid_gyro_disable.txt" | tr '\n' '|')
    if [ "$grav_log" = "guest: input frame 1 gravity 100 -200 300|guest: input frame 5 gravity 0 0 0|guest: input frame 8 gravity -32767 32767 1|" ] &&
       [ "$gyro_disable_log" = "guest: input frame 1 gyro 327680 0 0|" ] &&
       grep -aqx 'guest: input frame 10671 gyro 0 0 0' "$FIX/guest-f_hid_gyro_ring.txt" &&
       grep -aqx 'guest: input frame 10761 gyro 1441792 0 0' "$FIX/guest-f_hid_gyro_ring.txt"; then
      echo "ok:   gyroscope and gravity log lines name where the turn or gravity starts and stops"
    else
      echo "FAIL: gyroscope or gravity log lines:"
      grep -a '^guest: input frame [0-9]* \(gyro\|gravity\) ' "$FIX/guest-f_hid_accel_gravity.txt" "$FIX/guest-f_hid_gyro_disable.txt" | head -8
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
    # c_<name>.c: a program that writes memory the game may only read (VRAM) or a page the game
    # freed. The host must kill it (SIGSEGV, exit 139) after its line "debug: VRAM read", before
    # any PASS. tests/guest/c_<name>.input, if there is one, is passed as --input-script. No core
    # file: qemu would write one into the working directory.
    rm -f "$FIX"/guest-c_*.rc
    for src in tests/guest/c_*.c; do
      [ -e "$src" ] || continue
      tname=$(basename "$src" .c)
      sh tests/guest/run-one.sh "$tname" || { echo "FAIL: tests/guest/run-one.sh failed for $tname"; fail=1; }
      grc=$(cat "$FIX/guest-$tname.rc" 2>/dev/null || echo missing)
      if [ "$grc" -eq 139 ] && grep -aq '^debug: VRAM read$' "$FIX/guest-$tname.txt" &&
         ! grep -aq '^debug: PASS\|^debug: FAIL' "$FIX/guest-$tname.txt"; then
        echo "ok:   guest program $tname is killed as it must be, after its VRAM read"
      else
        echo "FAIL: $tname was not killed by SIGSEGV after its VRAM read (exit $grc):"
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
       grep -qx 'CAPTURE CHECK: PASS 4 frames, 25 records' "$FIX/capture-check-e.txt"; then
      echo "ok:   the capture holds what f_capture sent, field by field, the same in two runs"
    else
      echo "FAIL: the capture of f_capture (exit $(cat "$FIX/guest-cap-e.code")):"; cat "$FIX/capture-check-e.txt"; fail=1
    fi
    if grep -qx 'CAPTURE CHECK: PASS 5 frames, 5 records' "$FIX/capture-check-a.txt"; then
      echo "ok:   the capture of a program that draws nothing is five framebuffer-info frames"
    else
      echo "FAIL: the capture of f_hid_no_input:"; cat "$FIX/capture-check-a.txt"; fail=1
    fi
    set +e
    "$BUILD/pica-replay" replay "$FIX/cap-e" >"$FIX/replay-cap-e.txt" 2>&1; rc=$?
    set -e
    if [ "$rc" -eq 3 ] && [ "$(tail -n 1 "$FIX/replay-cap-e.txt")" = "pica: STOP FBINFO top header 0xFB000000 frame 0" ]; then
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
    # A killed run leaves whole frames: both files are flushed at every frame's end.
    rm -rf "$FIX/cap-k"
    set +e
    (ulimit -c 0; sh tools/run-guest.sh "$FIX/guest/c_capture_kill.elf" 30 "$FIX/guest/guest" --save-dir "$(mktemp -d)" --capture "$FIX/cap-k" >"$FIX/guest-cap-k.txt" 2>&1); ck=$?
    python3 tests/capture-heap-check.py killed "$FIX/cap-k" >"$FIX/capture-killed-k.txt" 2>&1
    set -e
    if [ "$ck" -eq 139 ] && grep -aq '^debug: VRAM read$' "$FIX/guest-cap-k.txt" &&
       ! grep -aq '^debug: PASS\|^debug: FAIL' "$FIX/guest-cap-k.txt" &&
       grep -q '^CAPTURE KILLED: PASS ' "$FIX/capture-killed-k.txt"; then
      echo "ok:   a killed captured run leaves its finished frames whole on disk"
    else
      echo "FAIL: the capture of c_capture_kill (exit $ck):"; cat "$FIX/capture-killed-k.txt"; tail -n 3 "$FIX/guest-cap-k.txt"; fail=1
    fi
    # --measure names the write-fault handler's faults and time (FPSCR and d0-d15 kept across the
    # fault), per frame and over the block.
    rm -rf "$FIX/cap-mf" "$FIX/cap-mf2"
    set +e
    sh tools/run-guest.sh "$FIX/guest/f_measure_fault.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 4 --capture "$FIX/cap-mf" --measure 1 >"$FIX/guest-measure-fault.txt" 2>&1; mfr=$?
    sh tools/run-guest.sh "$FIX/guest/f_measure_fault.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 4 --capture "$FIX/cap-mf2" --measure 2 >"$FIX/guest-measure-fault2.txt" 2>&1; mfr2=$?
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
    if [ "$mfr" -eq 4 ] && grep -aqx 'debug: PASS measure_fault' "$FIX/guest-measure-fault.txt" && [ "$mf_ok" = 1 ] && [ "$mf2_ok" = 1 ]; then
      echo "ok:   --measure names the write-fault handler's faults and time (FPSCR and d0-d15 kept across the fault)"
    else
      echo "FAIL: --measure's fault times (exit $mfr, $mfr2):"; grep -a '^guest: MEASURE\|^debug:' "$FIX/guest-measure-fault.txt" "$FIX/guest-measure-fault2.txt" | tail -n 8; fail=1
    fi
    # --measure's second line counts the faults' shape and the re-guard; without --measure no
    # MEASURE line is printed at all.
    rm -rf "$FIX/cap-ms" "$FIX/cap-ms0"
    set +e
    sh tools/run-guest.sh "$FIX/guest/f_measure_shape.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 4 --capture "$FIX/cap-ms" --measure 1 >"$FIX/guest-measure-shape.txt" 2>&1; msr=$?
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
    # A write fault unguards up to 8 pages ahead and the re-guard bridges up to 8 guarded pages,
    # stops at a freed or read-only page, and does not bridge 9 pages.
    rm -rf "$FIX/cap-fa" "$FIX/cap-fbl" "$FIX/cap-fca" "$FIX/cap-fcb"
    set +e
    sh tools/run-guest.sh "$FIX/guest/f_fault_ahead.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 5 --capture "$FIX/cap-fa" --measure 1 >"$FIX/guest-fa.txt" 2>&1; echo "$?" >"$FIX/guest-fa.rc"
    sh tools/run-guest.sh "$FIX/guest/f_bridge_limit.elf" 30 "$FIX/guest/guest" --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$(mktemp -d)" --frames 4 --capture "$FIX/cap-fbl" --measure 1 >"$FIX/guest-fbl.txt" 2>&1; echo "$?" >"$FIX/guest-fbl.rc"
    (ulimit -c 0; sh tools/run-guest.sh "$FIX/guest/c_ahead_freed.elf" 30 "$FIX/guest/guest" --save-dir "$(mktemp -d)" --capture "$FIX/cap-fca" >"$FIX/guest-fa-a.txt" 2>&1); far=$?
    (ulimit -c 0; sh tools/run-guest.sh "$FIX/guest/c_bridge_freed.elf" 30 "$FIX/guest/guest" --save-dir "$(mktemp -d)" --capture "$FIX/cap-fcb" >"$FIX/guest-fa-b.txt" 2>&1); fbr=$?
    set -e
    fa_ok=$(python3 - "$FIX/guest-fa.txt" "$FIX/guest-fbl.txt" <<'PY'
import re, sys
pat = re.compile(r"per frame: ([0-9.]+) faults, .* re-guard per frame: ([0-9.]+) mprotect calls, ([0-9.]+) pages,")
want = {  # per frame 1..: faults, guard calls, guard pages
    0: [(2, 1, 18), (3, 3, 3), (2, 1, 19), (0, 0, 0)],
    1: [(2, 1, 26), (2, 2, 18), (0, 0, 0)]}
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
       [ "$fa_ok" = 1 ]; then
      echo "ok:   a write fault unguards up to 8 pages ahead and the re-guard bridges up to 8 guarded pages (fewer faults and mprotect calls), stops at a freed or read-only page, not 9 pages"
    else
      echo "FAIL: the fault ahead and the bridged re-guard (exit $(cat "$FIX/guest-fa.rc") $(cat "$FIX/guest-fbl.rc"), counts $fa_ok):"; grep -a '^guest: MEASURE faults\|^debug:' "$FIX/guest-fa.txt" "$FIX/guest-fbl.txt" | cut -c1-160 | tail -n 10; fail=1
    fi
    for c in a b; do
      eval "rc=\$f${c}r"
      if [ "$rc" -eq 139 ] && grep -aq '^debug: VRAM read$' "$FIX/guest-fa-$c.txt" &&
         ! grep -aq '^debug: PASS\|^debug: FAIL' "$FIX/guest-fa-$c.txt"; then
        echo "ok:   under --capture the access to a freed linear page still kills the process ($c)"
      else
        echo "FAIL: c_ahead_freed / c_bridge_freed ($c) under --capture was not killed (exit $rc):"; tail -n 3 "$FIX/guest-fa-$c.txt"; fail=1
      fi
    done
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
       ! grep -aq '^debug: PASS\|^debug: FAIL' "$FIX/guest-cap-fr.txt"; then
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

area_done guest
