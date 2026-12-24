#!/bin/sh
# tests/pica: runtime/pica and pica-replay on command lists and recordings we wrote.
# Run by tests/run.sh, or alone: sh tests/pica/run.sh
. "$(dirname "$0")/../lib.sh"


# runtime/pica on command lists we wrote by hand (tests/pica/pica_test.h): each
# tests/pica/t_<name>.cpp is built as $BUILD/pica/t_<name>; it must exit 0 with the last line
# "PASS <name>" and no FAIL. No program at all is a failure too. tests/pica/g_<name>.cpp is the
# same with a headless GL context, on Mesa's software renderer.

# The independent blocks below (each with its own files under $FIX) run at once as background jobs,
# each one's output in $J/<name>.out and its exit code in $J/<name>.rc; they are printed and judged
# at the end in the order of the file. A block that reads another's recording waits for its
# .rc first (pj_need).
PR="$BUILD/pica-replay"
J=$FIX/par; rm -rf "$J"; mkdir -p "$J"
pj_need() { for n in "$@"; do while [ ! -e "$J/$n.rc" ]; do sleep 0.1; done; done; }
pj_join() { # pj_join <name>: its lines in place; a failed block fails the area
  pj_need "$1"; cat "$J/$1.out"; pj_rc=$(cat "$J/$1.rc")
  if [ "$pj_rc" -ne 0 ]; then
    fail=1; grep -q '^FAIL' "$J/$1.out" || echo "FAIL: tests/pica block $1 exited $pj_rc"
  fi
}
{ ( fail=0  # job tests
npica=0
for src in tests/pica/t_*.cpp tests/pica/g_*.cpp; do
  [ -e "$src" ] || continue
  tname=$(basename "$src" .cpp); short=${tname#?_}; npica=$((npica + 1))
  set +e
  out=$(LIBGL_ALWAYS_SOFTWARE=1 "$BUILD/pica/$tname" 2>&1); prc=$?
  set -e
  if [ "$prc" -eq 0 ] && [ "$(printf '%s\n' "$out" | tail -n 1)" = "PASS $short" ] &&
     ! printf '%s\n' "$out" | grep -q 'FAIL'; then
    echo "ok:   pica test $short"
  else
    echo "FAIL: pica test $short (exit $prc):"; printf '%s\n' "$out" | tail -5 | sed 's/^/      /'; fail=1
  fi
done
[ "$npica" -gt 0 ] || { echo "FAIL: no pica test ran (tests/pica/t_*.cpp tests/pica/g_*.cpp)"; fail=1; }

# Every test with a GL context again on an OpenGL ES 3.1 context (PICA_GL_ES31=1,
# runtime/pica/replay/glcompat.h), where glCopyImageSubData, glEnablei, glDisablei and
# glColorMaski are the extensions' (GL_EXT_copy_image, GL_EXT_draw_buffers_indexed).
nes31=0
for src in tests/pica/g_*.cpp; do
  [ -e "$src" ] || continue
  tname=$(basename "$src" .cpp); short=${tname#?_}; nes31=$((nes31 + 1))
  set +e
  out=$(PICA_GL_ES31=1 LIBGL_ALWAYS_SOFTWARE=1 "$BUILD/pica/$tname" 2>&1); prc=$?
  set -e
  if [ "$prc" -eq 0 ] && [ "$(printf '%s\n' "$out" | tail -n 1)" = "PASS $short" ] &&
     ! printf '%s\n' "$out" | grep -q 'FAIL'; then
    echo "ok:   pica test $short on OpenGL ES 3.1"
  else
    echo "FAIL: pica test $short on OpenGL ES 3.1 (exit $prc):"; printf '%s\n' "$out" | tail -5 | sed 's/^/      /'; fail=1
  fi
done
[ "$nes31" -gt 0 ] || { echo "FAIL: no GL test ran on OpenGL ES 3.1 (tests/pica/g_*.cpp)"; fail=1; }

# pica-replay's image path: the headless GLES context clears a 4x4 image, its top row in a second
# colour, on Mesa's software renderer llvmpipe, and the PNG equals the committed synthetic golden
# at tolerance 0 (an exact 8-bit clear colour reads back exactly). The compare fails one pixel
# past its tolerance and passes at it, and the reader refuses a PNG it was not made to read. The
# golden and the test PNGs come from tests/pica/make-png.py (Python's zlib), not from the code
# under test.
PR="$BUILD/pica-replay"
exit "$fail" ) >"$J/tests.out" 2>&1 && echo 0 >"$J/tests.rc.tmp" || echo $? >"$J/tests.rc.tmp"; mv "$J/tests.rc.tmp" "$J/tests.rc"; } &
{ ( fail=0  # job clear
rm -f "$FIX/replay-clear.png"
set +e
LIBGL_ALWAYS_SOFTWARE=1 "$PR" clear "$FIX/replay-clear.png" 4 4 336699FF CC9966FF >"$FIX/replay-clear.txt" 2>&1; prc=$?
"$PR" compare "$FIX/replay-clear.png" tests/pica/golden/clear-4x4.png 0 >"$FIX/replay-golden.txt" 2>&1; pgc=$?
set -e
if [ "$prc" -eq 0 ] && [ "$pgc" -eq 0 ] && grep -q '^pica-replay: GL_RENDERER llvmpipe' "$FIX/replay-clear.txt" &&
   grep -qx 'pica-replay: SAME max difference 0 (tolerance 0)' "$FIX/replay-golden.txt"; then
  echo "ok:   pica-replay clears an image on llvmpipe and it equals the synthetic golden"
else
  echo "FAIL: pica-replay clear (exit $prc) or its compare with the golden (exit $pgc):"
  cat "$FIX/replay-clear.txt" "$FIX/replay-golden.txt" | sed 's/^/      /'; fail=1
fi
genfix "$FIX/replay-off3.png" python3 tests/pica/make-png.py "$FIX/replay-off3.png" 4 4 336699FF CC9966FF --pixel 2 1 366699FF
genfix "$FIX/replay-off2.png" python3 tests/pica/make-png.py "$FIX/replay-off2.png" 4 4 336699FF CC9966FF --pixel 2 1 356699FF
genfix "$FIX/replay-zip.png" python3 tests/pica/make-png.py "$FIX/replay-zip.png" 4 4 336699FF CC9966FF --compressed
set +e
"$PR" compare tests/pica/golden/clear-4x4.png "$FIX/replay-off3.png" 2 >"$FIX/replay-off3.txt" 2>&1; p3=$?
"$PR" compare tests/pica/golden/clear-4x4.png "$FIX/replay-off2.png" 2 >"$FIX/replay-off2.txt" 2>&1; p2=$?
"$PR" compare tests/pica/golden/clear-4x4.png "$FIX/replay-zip.png" 0 >"$FIX/replay-zip.txt" 2>&1; pz=$?
set -e
if [ "$p3" -eq 1 ] && grep -qx 'pica-replay: DIFFER at x=2 y=1 R 51 vs 54 (tolerance 2)' "$FIX/replay-off3.txt" &&
   grep -qx 'pica-replay: DIFFER pixels 1 max difference 3 (tolerance 2)' "$FIX/replay-off3.txt" &&
   [ "$p2" -eq 0 ] && grep -qx 'pica-replay: SAME max difference 2 (tolerance 2)' "$FIX/replay-off2.txt"; then
  echo "ok:   pica-replay compare fails one pixel past the tolerance and passes at it"
else
  echo "FAIL: pica-replay compare (exit $p3 past, $p2 at the tolerance):"
  cat "$FIX/replay-off3.txt" "$FIX/replay-off2.txt" | sed 's/^/      /'; fail=1
fi
if [ "$pz" -eq 2 ] && grep -qx "pica-replay: FAIL $FIX/replay-zip.png: a compressed deflate block: only stored blocks are read" "$FIX/replay-zip.txt"; then
  echo "ok:   pica-replay refuses a PNG with compressed data by name"
else
  echo "FAIL: pica-replay read a compressed PNG (exit $pz):"; sed 's/^/      /' "$FIX/replay-zip.txt"; fail=1
fi

# pica-replay replay on synthetic recordings that tests/pica/make-capture.py writes, which also
# prints what the replay must print: the memory line from its own image of VRAM and the linear
# heap, and the last line. Each recording's last line is pinned here as well, with its exit:
# END 0, STOP 3, a malformed recording 2 (a named FAIL, never a crash).
exit "$fail" ) >"$J/clear.out" 2>&1 && echo 0 >"$J/clear.rc.tmp" || echo $? >"$J/clear.rc.tmp"; mv "$J/clear.rc.tmp" "$J/clear.rc"; } &
{ ( fail=0  # job replays
nrep=0; brep=""; kinds=""
for case in "end|0|pica: END after 4 frames" \
            "draw|3|pica: STOP COLOR_OPERATION (0x100) frame 2" \
            "depthmap-mode|3|pica: STOP DEPTHMAP_MODE (0x06D) frame 2" \
            "wrap4|3|pica: STOP TEXUNIT0_PARAM (0x083) frame 2" \
            "transfer|3|pica: STOP GX DisplayTransfer 64x16 to 64x16 flags 0x00001001 frame 1" \
            "fbinfo|3|pica: STOP FBINFO top format 0x00000122 frame 1" \
            "texcopy|0|pica: END after 4 frames" \
            "texcopy-flags|3|pica: STOP GX TextureCopy size 0x300 in 0x00010005 out 0x00020004 flags 0x00000004 frame 1" \
            "texcopy-fbinfo|3|pica: STOP FBINFO top format 0x00000122 frame 1" \
            "texcopy-overlap|3|pica: STOP GX TextureCopy 0x1F200000+0x390 to 0x1F200380+0x460 frame 1" \
            "texcopy-into-drawn|3|pica: STOP GX TextureCopy into render targets not flushed frame 3" \
            "outside|3|pica: STOP MEMORY 0x08000000+0x8 outside VRAM and the linear heap frame 1" \
            "after-invalidate|3|pica: STOP FRAMEBUFFER_INVALIDATE (0x110) after draws that follow a FLUSH frame 2" \
            "after-read|3|pica: STOP GX DisplayTransfer read of 0x18100000+0x4B000 in render targets drawn into after a FLUSH frame 3" \
            "bad-header|2|pica-replay: FAIL capture.bin: the header is not \"PICACAP\", version 1, first frame at 16" \
            "bad-offset|2|pica-replay: FAIL frame 3: index offset 0x434, the frame before ends at 0x430" \
            "bad-type|2|pica-replay: FAIL frame 2 record 0: unknown type 9" \
            "cut|2|pica-replay: FAIL frame 1 record 0: size 140" \
            "bad-list|2|pica-replay: FAIL frame 2 record 4: LIST 0x30000208+0x20, but GX ProcessCommandList names LIST 0x30000200+0x20" \
            "missing|2|pica-replay: FAIL frame 2 record 2: GX FlushCacheRegions is not followed by the records it causes" \
            "memfill|0|pica: END after 4 frames" \
            "memfill-missing|2|pica-replay: FAIL frame 1 record 1: GX MemoryFill is not followed by the records it causes" \
            "rgba4|0|pica: END after 4 frames" \
            "rgba8x2|0|pica: END after 4 frames" \
            "fbinfo-dma3-linear|3|pica: STOP FBINFO top format 0x00000321 frame 1" \
            "fbinfo-ab-bottom|3|pica: STOP FBINFO bottom format 0x00000121 frame 1"; do
  kind=${case%%|*}; kinds="$kinds $kind"
  rm -f "$FIX/rec-$kind.ok" "$FIX/rec-$kind.bad"
  ( rest=${case#*|}; want=${rest%%|*}; last=${rest#*|}
  rm -rf "$FIX/rec-$kind"
  genfix "$FIX/rec-$kind" python3 tests/pica/make-capture.py "$FIX/rec-$kind" "$kind" >"$FIX/rec-$kind.want"
  set +e
  "$PR" replay "$FIX/rec-$kind" >"$FIX/rec-$kind.got" 2>&1; rc=$?
  set -e
  if [ "$rc" -eq "$want" ] && cmp -s "$FIX/rec-$kind.want" "$FIX/rec-$kind.got" &&
     [ "$(tail -n 1 "$FIX/rec-$kind.got")" = "$last" ]; then
    : >"$FIX/rec-$kind.ok"
  else
    { echo "      $kind: exit $rc, want $want:"; sed 's/^/        /' "$FIX/rec-$kind.got"; } >"$FIX/rec-$kind.bad"
  fi ) &
done
wait
for kind in $kinds; do
  if [ -e "$FIX/rec-$kind.ok" ]; then
    nrep=$((nrep + 1))
  else
    brep="$brep $kind"; cat "$FIX/rec-$kind.bad" 2>/dev/null || echo "      $kind: no result"
  fi
done
if [ "$nrep" -eq 26 ]; then
  echo "ok:   pica-replay replays 26 synthetic recordings: five ENDs, fourteen named STOPs, seven named FAILs"
else
  echo "FAIL: pica-replay replay:$brep"; fail=1
fi
# A TextureCopy copies alpha as it is, and one that read a colour buffer whose alpha a draw with
# lighting off left unknown stopped by name. With lighting off source 1 is (0, 0, 0, 0), the alpha
# is written and known, and the same recording replays to its END.
exit "$fail" ) >"$J/replays.out" 2>&1 && echo 0 >"$J/replays.rc.tmp" || echo $? >"$J/replays.rc.tmp"; mv "$J/replays.rc.tmp" "$J/replays.rc"; } &
{ ( fail=0  # job texcopy-alpha
rm -rf "$FIX/rec-texcopy-alpha"
genfix "$FIX/rec-texcopy-alpha" python3 tests/pica/make-capture.py "$FIX/rec-texcopy-alpha" texcopy-alpha >/dev/null
set +e
"$PR" replay "$FIX/rec-texcopy-alpha" >"$FIX/rec-texcopy-alpha.got" 2>&1; rc=$?
set -e
if [ "$rc" -eq 0 ] && [ "$(tail -n 1 "$FIX/rec-texcopy-alpha.got")" = "pica: END after 4 frames" ] &&
   ! grep -aq 'STOP\|FAIL' "$FIX/rec-texcopy-alpha.got"; then
  echo "ok:   pica-replay replays a TextureCopy of a buffer drawn with lighting off to its END"
else
  echo "FAIL: pica-replay texcopy-alpha (exit $rc):"; sed 's/^/      /' "$FIX/rec-texcopy-alpha.got"; fail=1
fi
exit "$fail" ) >"$J/texcopy-alpha.out" 2>&1 && echo 0 >"$J/texcopy-alpha.rc.tmp" || echo $? >"$J/texcopy-alpha.rc.tmp"; mv "$J/texcopy-alpha.rc.tmp" "$J/texcopy-alpha.rc"; } &
{ ( fail=0; pj_need replays  # job savestate
# The renderer's part of a savestate is refused by its own reason while a colour buffer was drawn
# into since the last FRAMEBUFFER_FLUSH (Targets::save_refusal), before frame 3 of after-read
# (frame 2 draws after its FLUSH and ends with neither FLUSH nor INVALIDATE). Without that check
# the save was still refused, but by finish()'s stop case; nothing is written either way.
rm -f "$FIX/rec-after-read.state" "$FIX/rec-after-read.state.tmp"
set +e
"$PR" digest "$FIX/rec-after-read" --save 3 "$FIX/rec-after-read.state" >"$FIX/rec-after-read.save" 2>&1; src=$?
set -e
if [ "$src" -eq 2 ] && [ ! -e "$FIX/rec-after-read.state" ] && [ ! -e "$FIX/rec-after-read.state.tmp" ] &&
   grep -qx 'pica-replay: FAIL renderer state: a colour buffer drawn into since the last FRAMEBUFFER_FLUSH is not stored' "$FIX/rec-after-read.save"; then
  echo "ok:   the renderer's part of a savestate is refused while a colour buffer is drawn into after a FLUSH"
else
  echo "FAIL: pica-replay digest --save over an unflushed draw (exit $src):"; sed 's/^/      /' "$FIX/rec-after-read.save"; fail=1
fi
# A GL failure in a draw's bind() is a whole FAIL line naming the call and GL's error (exit 2),
# not "STOP FRAMEBUFFER_FLUSH (0x111)". The failure comes from tests/pica/glfail-shim.c, an
# LD_PRELOAD that leaves GL_INVALID_ENUM pending after the first glBindFramebuffer, so the code
# under test has no hook. And a long line is not cut: a capture directory whose path is 600 bytes
# long.
exit "$fail" ) >"$J/savestate.out" 2>&1 && echo 0 >"$J/savestate.rc.tmp" || echo $? >"$J/savestate.rc.tmp"; mv "$J/savestate.rc.tmp" "$J/savestate.rc"; } &
{ ( fail=0  # job glfail
SHIMDIR=$(mktemp -d /tmp/glfail.XXXXXX)  # LD_PRELOAD cannot take a path with a space
if cc -shared -fPIC -o "$SHIMDIR/glfail-shim.so" tests/pica/glfail-shim.c -ldl; then
  rm -rf "$FIX/rec-glfail"
  genfix "$FIX/rec-glfail" python3 tests/pica/make-capture.py "$FIX/rec-glfail" triangle >/dev/null
  set +e
  GLFAIL_NTH=1 LD_PRELOAD="$SHIMDIR/glfail-shim.so" "$PR" replay "$FIX/rec-glfail" >"$FIX/rec-glfail.got" 2>&1; grc=$?
  set -e
  longdir="$SHIMDIR"; seg=$(printf 'd%.0s' $(seq 1 100))
  for i in 1 2 3 4 5 6; do longdir="$longdir/$seg"; done
  set +e
  "$PR" replay "$longdir" >"$FIX/rec-long.got" 2>&1; lrc=$?
  set -e
  # The same failure in the player's mode is a FAIL too, never a draw left out
  # (tests/pica/g_leftout.cpp, its glfail block).
  set +e
  GLFAIL_NTH=1 LD_PRELOAD="$SHIMDIR/glfail-shim.so" LIBGL_ALWAYS_SOFTWARE=1 "$BUILD/pica/g_leftout" glfail >"$FIX/leftout-glfail.got" 2>&1; lgrc=$?
  set -e
  if [ "$lgrc" -eq 0 ] && [ "$(tail -n 1 "$FIX/leftout-glfail.got")" = "PASS leftout glfail" ]; then
    echo "ok:   in the player's mode a GL failure in a draw ends the replay as a FAIL, not a draw left out (g_leftout glfail)"
  else
    echo "FAIL: g_leftout glfail (exit $lgrc):"; tail -n 3 "$FIX/leftout-glfail.got" | sed 's/^/      /'; fail=1
  fi
  if [ "$grc" -eq 2 ] && [ "$(tail -n 1 "$FIX/rec-glfail.got")" = "pica-replay: FAIL GL: bind 0x0500 frame 2: loading or binding the buffers failed in GL" ] &&
     [ "$lrc" -eq 2 ] && [ "$(tail -n 1 "$FIX/rec-long.got")" = "pica-replay: FAIL $longdir: cannot open capture.bin and index.bin" ]; then
    echo "ok:   pica-replay prints a GL failure in bind() as a whole FAIL GL line, and a 600-byte line uncut"
  else
    echo "FAIL: pica-replay GL failure line (exit $grc) or long line (exit $lrc):"
    tail -n 2 "$FIX/rec-glfail.got" "$FIX/rec-long.got" | sed 's/^/      /'; fail=1
  fi
  rm -f "$FIX/replay-glfail.png"
  set +e
  GLFAIL_NTH=1 LD_PRELOAD="$SHIMDIR/glfail-shim.so" LIBGL_ALWAYS_SOFTWARE=1 \
    "$PR" clear "$FIX/replay-glfail.png" 4 4 336699FF CC9966FF >"$FIX/replay-glfail.txt" 2>&1; cgrc=$?
  set -e
  if [ "$cgrc" -eq 2 ] &&
     [ "$(tail -n 1 "$FIX/replay-glfail.txt")" = "pica-replay: FAIL $FIX/replay-glfail.png: a GL call failed" ]; then
    echo "ok:   glfail-shim leaves a GL error pending and pica-replay clear fails by name"
  else
    echo "FAIL: glfail-shim / pica-replay clear GL failure (exit $cgrc):"
    sed 's/^/      /' "$FIX/replay-glfail.txt"; fail=1
  fi
else
  echo "FAIL: cannot build tests/pica/glfail-shim.c"; fail=1
fi
rm -rf "$SHIMDIR"
# The screens: three kinds of DisplayTransfer from tiled buffers we filled, and the two screens'
# images at the end of frame 1 equal, at tolerance 0, the ones tests/pica/make-capture.py computes
# on its own (a synthetic golden, written at test time).
exit "$fail" ) >"$J/glfail.out" 2>&1 && echo 0 >"$J/glfail.rc.tmp" || echo $? >"$J/glfail.rc.tmp"; mv "$J/glfail.rc.tmp" "$J/glfail.rc"; } &
{ ( fail=0  # job screens
rm -rf "$FIX/rec-screens"
genfix "$FIX/rec-screens" python3 tests/pica/make-capture.py "$FIX/rec-screens" screens >"$FIX/rec-screens.want"
set +e
"$PR" replay "$FIX/rec-screens" 1 "$FIX/rec-screens/top.png" "$FIX/rec-screens/bottom.png" \
  >"$FIX/rec-screens.got" 2>&1; rc=$?
"$PR" compare "$FIX/rec-screens/top.png" "$FIX/rec-screens/want-top.png" 0 >"$FIX/rec-top.txt" 2>&1; ct=$?
"$PR" compare "$FIX/rec-screens/bottom.png" "$FIX/rec-screens/want-bottom.png" 0 >"$FIX/rec-bottom.txt" 2>&1; cb=$?
set -e
if [ "$rc" -eq 0 ] && cmp -s "$FIX/rec-screens.want" "$FIX/rec-screens.got" && [ "$ct" -eq 0 ] &&
   [ "$cb" -eq 0 ] && [ "$(tail -n 1 "$FIX/rec-screens.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   pica-replay transfers and presents both screens of a synthetic recording exactly"
else
  echo "FAIL: pica-replay screens (exit $rc, compares $ct $cb):"
  cat "$FIX/rec-screens.got" "$FIX/rec-top.txt" "$FIX/rec-bottom.txt" | sed 's/^/      /'; fail=1
fi
# A DisplayTransfer with an output height below its input (240x400 to 240x320, flags 0x1004)
# into the bottom screen's framebuffer: the bottom screen at the end of frame 1 equals, at
# tolerance 0, the first 320 lines make-capture.py copied on its own.
{ ( fail=0  # job crop-height
rm -rf "$FIX/rec-crop-height"
genfix "$FIX/rec-crop-height" python3 tests/pica/make-capture.py "$FIX/rec-crop-height" crop-height >"$FIX/rec-crop-height.want"
set +e
"$PR" replay "$FIX/rec-crop-height" 1 "$FIX/rec-crop-height/top.png" "$FIX/rec-crop-height/bottom.png" \
  >"$FIX/rec-crop-height.got" 2>&1; rc=$?
"$PR" compare "$FIX/rec-crop-height/bottom.png" "$FIX/rec-crop-height/want-bottom.png" 0 >"$FIX/rec-crop-height-bottom.txt" 2>&1; cb=$?
set -e
if [ "$rc" -eq 0 ] && cmp -s "$FIX/rec-crop-height.want" "$FIX/rec-crop-height.got" && [ "$cb" -eq 0 ] &&
   [ "$(tail -n 1 "$FIX/rec-crop-height.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   pica-replay crops a DisplayTransfer's output height to the bottom screen exactly"
else
  echo "FAIL: pica-replay crop-height (exit $rc, compare $cb):"
  cat "$FIX/rec-crop-height.got" "$FIX/rec-crop-height-bottom.txt" | sed 's/^/      /'; fail=1
fi
exit "$fail" ) >"$J/crop-height.out" 2>&1 && echo 0 >"$J/crop-height.rc.tmp" || echo $? >"$J/crop-height.rc.tmp"; mv "$J/crop-height.rc.tmp" "$J/crop-height.rc"; } &
# GSP's load at a VBlank pair (FBLOAD): the same transfers with both flags clear in every FBINFO
# and the screens loaded by the FBLOAD before the frame's end: the same images as 'screens'.
rm -rf "$FIX/rec-fbload"
genfix "$FIX/rec-fbload" python3 tests/pica/make-capture.py "$FIX/rec-fbload" fbload >"$FIX/rec-fbload.want"
set +e
"$PR" replay "$FIX/rec-fbload" 1 "$FIX/rec-fbload/top.png" "$FIX/rec-fbload/bottom.png" \
  >"$FIX/rec-fbload.got" 2>&1; rc=$?
"$PR" compare "$FIX/rec-fbload/top.png" "$FIX/rec-fbload/want-top.png" 0 >"$FIX/rec-fbload-top.txt" 2>&1; ct=$?
"$PR" compare "$FIX/rec-fbload/bottom.png" "$FIX/rec-fbload/want-bottom.png" 0 >"$FIX/rec-fbload-bottom.txt" 2>&1; cb=$?
set -e
if [ "$rc" -eq 0 ] && cmp -s "$FIX/rec-fbload.want" "$FIX/rec-fbload.got" && [ "$ct" -eq 0 ] &&
   [ "$cb" -eq 0 ] && [ "$(tail -n 1 "$FIX/rec-fbload.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   pica-replay loads the screens from an FBLOAD, not from an FBINFO with the flags clear"
else
  echo "FAIL: pica-replay fbload (exit $rc, compares $ct $cb):"
  cat "$FIX/rec-fbload.got" "$FIX/rec-fbload-top.txt" "$FIX/rec-fbload-bottom.txt" | sed 's/^/      /'; fail=1
fi
# The top screen in AB (3D) mode with distinct left and right framebuffers and DMA size 3 in VRAM,
# and the bottom screen with DMA size 3 in VRAM: the replay shows the left framebuffer and the
# bottom screen exactly (tolerance 0).
rm -rf "$FIX/rec-screens-ab"
genfix "$FIX/rec-screens-ab" python3 tests/pica/make-capture.py "$FIX/rec-screens-ab" screens-ab >"$FIX/rec-screens-ab.want"
set +e
"$PR" replay "$FIX/rec-screens-ab" 1 "$FIX/rec-screens-ab/top.png" "$FIX/rec-screens-ab/bottom.png" \
  >"$FIX/rec-screens-ab.got" 2>&1; rc=$?
"$PR" compare "$FIX/rec-screens-ab/top.png" "$FIX/rec-screens-ab/want-top.png" 0 >"$FIX/rec-screens-ab-top.txt" 2>&1; ct=$?
"$PR" compare "$FIX/rec-screens-ab/bottom.png" "$FIX/rec-screens-ab/want-bottom.png" 0 >"$FIX/rec-screens-ab-bottom.txt" 2>&1; cb=$?
set -e
if [ "$rc" -eq 0 ] && cmp -s "$FIX/rec-screens-ab.want" "$FIX/rec-screens-ab.got" && [ "$ct" -eq 0 ] &&
   [ "$cb" -eq 0 ] && [ "$(tail -n 1 "$FIX/rec-screens-ab.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   pica-replay shows the left eye of an AB top screen and accepts DMA size 3 in VRAM"
else
  echo "FAIL: pica-replay screens-ab (exit $rc, compares $ct $cb):"
  cat "$FIX/rec-screens-ab.got" "$FIX/rec-screens-ab-top.txt" "$FIX/rec-screens-ab-bottom.txt" | sed 's/^/      /'; fail=1
fi
# Native resolution (runtime/pica/replay/targets.h, native_screens; PICA_REPLAY_NATIVE=1): the same
# recording's screens, from memory (no buffer is drawn), as presented: 640x384 and 640x480, each
# the 1x golden taken up nearest (tests/pica/png-upscale.py checks every pixel on its own).
set +e
PICA_REPLAY_NATIVE=1 "$PR" replay "$FIX/rec-screens" 1 "$FIX/rec-screens/native-top.png" \
  "$FIX/rec-screens/native-bottom.png" >"$FIX/rec-native.got" 2>&1; rc=$?
python3 tests/pica/png-upscale.py "$FIX/rec-screens/want-top.png" "$FIX/rec-screens/native-top.png" \
  >"$FIX/rec-native-top.txt" 2>&1; ct=$?
python3 tests/pica/png-upscale.py "$FIX/rec-screens/want-bottom.png" "$FIX/rec-screens/native-bottom.png" \
  >"$FIX/rec-native-bottom.txt" 2>&1; cb=$?
set -e
if [ "$rc" -eq 0 ] && [ "$ct" -eq 0 ] && [ "$cb" -eq 0 ] &&
   grep -qx "png-upscale: SAME 640x384 from 400x240" "$FIX/rec-native-top.txt" &&
   grep -qx "png-upscale: SAME 640x480 from 320x240" "$FIX/rec-native-bottom.txt" &&
   [ "$(tail -n 1 "$FIX/rec-native.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   PICA_REPLAY_NATIVE=1: both screens at the panels' size (640x384, 640x480), each the 1x picture up nearest"
else
  echo "FAIL: pica-replay native screens (exit $rc, checks $ct $cb):"
  cat "$FIX/rec-native.got" "$FIX/rec-native-top.txt" "$FIX/rec-native-bottom.txt" | sed 's/^/      /'; fail=1
fi
# PICA_REPLAY_NATIVE=2 (targets.h twice_screens) holds the same recording's screens at twice their
# size, 800x480 and 640x480, each the 1x golden up nearest.
set +e
PICA_REPLAY_NATIVE=2 "$PR" replay "$FIX/rec-screens" 1 "$FIX/rec-screens/twice-top.png" \
  "$FIX/rec-screens/twice-bottom.png" >"$FIX/rec-twice.got" 2>&1; rc=$?
python3 tests/pica/png-upscale.py "$FIX/rec-screens/want-top.png" "$FIX/rec-screens/twice-top.png" \
  >"$FIX/rec-twice-top.txt" 2>&1; ct=$?
python3 tests/pica/png-upscale.py "$FIX/rec-screens/want-bottom.png" "$FIX/rec-screens/twice-bottom.png" \
  >"$FIX/rec-twice-bottom.txt" 2>&1; cb=$?
set -e
if [ "$rc" -eq 0 ] && [ "$ct" -eq 0 ] && [ "$cb" -eq 0 ] &&
   grep -qx "png-upscale: SAME 800x480 from 400x240" "$FIX/rec-twice-top.txt" &&
   grep -qx "png-upscale: SAME 640x480 from 320x240" "$FIX/rec-twice-bottom.txt" &&
   [ "$(tail -n 1 "$FIX/rec-twice.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   PICA_REPLAY_NATIVE=2: both screens at twice their size (800x480, 640x480), each the 1x picture up nearest"
else
  echo "FAIL: pica-replay twice screens (exit $rc, checks $ct $cb):"
  cat "$FIX/rec-twice.got" "$FIX/rec-twice-top.txt" "$FIX/rec-twice-bottom.txt" | sed 's/^/      /'; fail=1
fi
# `pica-replay frames <dir> <from> <to> digest`, the per-frame picture check: the same recording
# through a Session prints, for frame 1, the crc32 of each screen's pixels that
# tests/pica/png-crc.py reads on its own from the golden PNGs above, the timed frames' stage line
# and the replay's END.
set +e
"$PR" frames "$FIX/rec-screens" 1 3 digest >"$FIX/rec-frames.got" 2>&1; rc=$?
set -e
want="frame 1 top $(python3 tests/pica/png-crc.py "$FIX/rec-screens/want-top.png") bottom $(python3 tests/pica/png-crc.py "$FIX/rec-screens/want-bottom.png")"
if [ "$rc" -eq 0 ] && grep -qx "$want" "$FIX/rec-frames.got" &&
   grep -q '^pica-replay: frames 1-3: ms parse .* us per draw ' "$FIX/rec-frames.got" &&
   [ "$(tail -n 1 "$FIX/rec-frames.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   pica-replay frames prints each frame's screen crc32s as the PNGs hold them"
else
  echo "FAIL: pica-replay frames (exit $rc), want [$want]:"; sed 's/^/      /' "$FIX/rec-frames.got"; fail=1
fi
# The triangles: two draws into the bottom screen's buffer, one in its vertices' colours and one
# in a combiner constant, transferred and presented; the bottom screen at the end of frame 3
# equals, within 2 per channel, the one tests/pica/make-capture.py computes on its own (pixel
# centres inside or outside, colours interpolated), the top screen (nothing drawn) exactly. The
# memory line is not compared: it holds GL's interpolated bytes.
exit "$fail" ) >"$J/screens.out" 2>&1 && echo 0 >"$J/screens.rc.tmp" || echo $? >"$J/screens.rc.tmp"; mv "$J/screens.rc.tmp" "$J/screens.rc"; } &
{ ( fail=0  # job triangle
rm -rf "$FIX/rec-triangle"
genfix "$FIX/rec-triangle" python3 tests/pica/make-capture.py "$FIX/rec-triangle" triangle >"$FIX/rec-triangle.want"
set +e
"$PR" replay "$FIX/rec-triangle" 3 "$FIX/rec-triangle/top.png" "$FIX/rec-triangle/bottom.png" \
  >"$FIX/rec-triangle.got" 2>&1; rc=$?
"$PR" compare "$FIX/rec-triangle/bottom.png" "$FIX/rec-triangle/want-bottom.png" 2 >"$FIX/rec-tri-b.txt" 2>&1; cb=$?
"$PR" compare "$FIX/rec-triangle/top.png" "$FIX/rec-triangle/want-top.png" 0 >"$FIX/rec-tri-t.txt" 2>&1; ct=$?
set -e
if [ "$rc" -eq 0 ] && grep -v '^pica-replay: memory ' "$FIX/rec-triangle.got" | cmp -s "$FIX/rec-triangle.want" - &&
   [ "$cb" -eq 0 ] && [ "$ct" -eq 0 ] && [ "$(tail -n 1 "$FIX/rec-triangle.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   pica-replay draws a vertex-colour and a constant-colour triangle like the synthetic golden"
else
  echo "FAIL: pica-replay triangle (exit $rc, compares $cb $ct):"
  cat "$FIX/rec-triangle.got" "$FIX/rec-tri-b.txt" "$FIX/rec-tri-t.txt" | sed 's/^/      /'; fail=1
fi
set +e
"$PR" frames "$FIX/rec-triangle" 0 3 >"$FIX/rec-triangle.loads" 2>&1; flrc=$?
set -e
if [ "$flrc" -eq 0 ] &&
   grep -qx 'pica-replay: frames 0-3: loads: first 2 (307200 colour, 307200 depth bytes), evict 0 (0 colour, 0 depth bytes), overlap 0 (0 colour, 0 depth bytes), write 0 (0 colour, 0 depth bytes), invalidate 0 (0 colour, 0 depth bytes), aside 0 (0 colour, 0 depth bytes); fills in GL 0, resized in GL 0, set aside in GL 0' "$FIX/rec-triangle.loads"; then
  echo "ok:   pica-replay frames prints the render-target load counts by cause"
else
  echo "FAIL: pica-replay frames load counts (exit $flrc):"; sed 's/^/      /' "$FIX/rec-triangle.loads"; fail=1
fi
# The triangle recording fills one 240 x 320 buffer with one word before its first load.
if grep -qx 'pica-replay: frames 0-3: fill bytes saved: scan 307200 copy 0' "$FIX/rec-triangle.loads"; then
  echo "ok:   pica-replay frames counts the bytes of a known fill"
else
  echo "FAIL: pica-replay frames did not count the known fill"; fail=1
fi
# The overlap drops by kind: make-capture.py's recording draws into ten pairs in five regions,
# each new pair sharing bytes with the one held before it, for one kind of overlap. The profile
# line counts a drop for resized, crossed and partial once; colour-same and depth-same name the
# held buffer again, which stays held, so they drop nothing.
rm -rf "$FIX/rec-overlaps"
genfix "$FIX/rec-overlaps" python3 tests/pica/make-capture.py "$FIX/rec-overlaps" overlaps >"$FIX/rec-overlaps.want"
set +e
"$PR" frames "$FIX/rec-overlaps" 0 3 >"$FIX/rec-overlaps.got" 2>&1; olrc=$?
set -e
if [ "$olrc" -eq 0 ] &&
   grep -qx 'pica-replay: frames 0-3: overlaps: resized 1, colour-same 0, depth-same 0, crossed 1, partial 1; frequent: (held 0x18010000 0x18011000 16x16 -> new 0x18010000 0x18011000 16x8) 1, (held 0x18040000 0x18041000 16x16 -> new 0x18042000 0x18040200 16x8) 1, (held 0x18050000 0x18051000 16x16 -> new 0x18050200 0x18052000 16x16) 1' "$FIX/rec-overlaps.got"; then
  echo "ok:   pica-replay frames prints the overlap drops by kind and the most frequent pairs"
else
  echo "FAIL: pica-replay frames overlap kinds (exit $olrc):"; sed 's/^/      /' "$FIX/rec-overlaps.got"; fail=1
fi
# Front-face culling (FACECULLING_CONFIG 1, "Front Face (Counter Clockwise)", GPU_Internal
# Registers - 3dbrew.html): the triangles above with the second one's winding reversed; the
# counter-clockwise first is culled and the clockwise second drawn, so the bottom screen differs
# from the golden when neither, both or the other one is culled (or the value stops).
exit "$fail" ) >"$J/triangle.out" 2>&1 && echo 0 >"$J/triangle.rc.tmp" || echo $? >"$J/triangle.rc.tmp"; mv "$J/triangle.rc.tmp" "$J/triangle.rc"; } &
{ ( fail=0  # job combiner
# Stage 0 Previous (source 15) reads source value 3, texture 0 (runtime/pica/combiner.cpp,
# 3dbrew "Using Previous (15) as a source in the first TEV stage returns the value of source
# 3"): three 16x16 quads, alpha Replace of Previous with unit 0 on (texture 0's alpha;
# measured in Azahar), both halves Previous with unit 0 off ((0, 0, 0, 0) like source 3 by the
# disabled-texture assumption in runtime/pica/combiner.h, not measured) and RGB Modulate of
# Previous and the constant; the bottom screen at the end of frame 3 equals, at tolerance 0,
# the golden tests/pica/make-capture.py's own combiner computes (itself hand-checked by
# combiner_self_check).
rm -rf "$FIX/rec-combiner"
genfix "$FIX/rec-combiner" python3 tests/pica/make-capture.py "$FIX/rec-combiner" combiner >"$FIX/rec-combiner.want"
set +e
LIBGL_ALWAYS_SOFTWARE=1 "$PR" replay "$FIX/rec-combiner" 3 "$FIX/rec-combiner/top.png" "$FIX/rec-combiner/bottom.png" \
  >"$FIX/rec-combiner.got" 2>&1; rc=$?
"$PR" compare "$FIX/rec-combiner/bottom.png" "$FIX/rec-combiner/want-bottom.png" 0 >"$FIX/rec-combiner-b.txt" 2>&1; cb=$?
set -e
if [ "$rc" -eq 0 ] && grep -v '^pica-replay: memory ' "$FIX/rec-combiner.got" | cmp -s "$FIX/rec-combiner.want" - &&
   [ "$cb" -eq 0 ] && [ "$(tail -n 1 "$FIX/rec-combiner.got")" = "pica: END after 4 frames" ] &&
   grep -qx 'pica-replay: SAME max difference 0 (tolerance 0)' "$FIX/rec-combiner-b.txt"; then
  echo "ok:   pica-replay draws stage 0 Previous as texture 0, both halves and with unit 0 off, exactly like make-capture.py's combiner"
else
  echo "FAIL: pica-replay combiner (exit $rc, compare $cb):"
  cat "$FIX/rec-combiner.got" "$FIX/rec-combiner-b.txt" | sed 's/^/      /'; fail=1
fi
exit "$fail" ) >"$J/combiner.out" 2>&1 && echo 0 >"$J/combiner.rc.tmp" || echo $? >"$J/combiner.rc.tmp"; mv "$J/combiner.rc.tmp" "$J/combiner.rc"; } &
{ ( fail=0  # job cull
rm -rf "$FIX/rec-cull"
genfix "$FIX/rec-cull" python3 tests/pica/make-capture.py "$FIX/rec-cull" cull >"$FIX/rec-cull.want"
set +e
"$PR" replay "$FIX/rec-cull" 3 "$FIX/rec-cull/top.png" "$FIX/rec-cull/bottom.png" \
  >"$FIX/rec-cull.got" 2>&1; rc=$?
"$PR" compare "$FIX/rec-cull/bottom.png" "$FIX/rec-cull/want-bottom.png" 2 >"$FIX/rec-cull-b.txt" 2>&1; cb=$?
set -e
if [ "$rc" -eq 0 ] && grep -v '^pica-replay: memory ' "$FIX/rec-cull.got" | cmp -s "$FIX/rec-cull.want" - &&
   [ "$cb" -eq 0 ] && [ "$(tail -n 1 "$FIX/rec-cull.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   pica-replay culls the counter-clockwise triangle with FACECULLING_CONFIG 1, like the synthetic golden"
else
  echo "FAIL: pica-replay cull (exit $rc, compare $cb):"
  cat "$FIX/rec-cull.got" "$FIX/rec-cull-b.txt" | sed 's/^/      /'; fail=1
fi
# The textured quads: six texture formats in VRAM and the linear heap through units 0 and 2,
# three wraps and a mipmap level, then a texture overwritten by a MEMORY record and one by a
# DisplayTransfer and both drawn again (the texture cache dropping them); the bottom screen at
# the end of frame 3 equals, within 1 per channel, the one tests/pica/make-capture.py computes
# with its own decoders (nearest filters at texel centres).
exit "$fail" ) >"$J/cull.out" 2>&1 && echo 0 >"$J/cull.rc.tmp" || echo $? >"$J/cull.rc.tmp"; mv "$J/cull.rc.tmp" "$J/cull.rc"; } &
{ ( fail=0  # job textured
rm -rf "$FIX/rec-textured"
genfix "$FIX/rec-textured" python3 tests/pica/make-capture.py "$FIX/rec-textured" textured >"$FIX/rec-textured.want"
set +e
"$PR" replay "$FIX/rec-textured" 3 "$FIX/rec-textured/top.png" "$FIX/rec-textured/bottom.png" \
  >"$FIX/rec-textured.got" 2>&1; rc=$?
"$PR" compare "$FIX/rec-textured/bottom.png" "$FIX/rec-textured/want-bottom.png" 1 >"$FIX/rec-tex-b.txt" 2>&1; cb=$?
set -e
if [ "$rc" -eq 0 ] && grep -v '^pica-replay: memory ' "$FIX/rec-textured.got" | cmp -s "$FIX/rec-textured.want" - &&
   [ "$cb" -eq 0 ] && [ "$(tail -n 1 "$FIX/rec-textured.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   pica-replay draws textured quads like the synthetic golden, also after their memory changes"
else
  echo "FAIL: pica-replay textured (exit $rc, compare $cb):"
  cat "$FIX/rec-textured.got" "$FIX/rec-tex-b.txt" | sed 's/^/      /'; fail=1
fi
# The same with frame 3's texture overwritten by a TextureCopy with gaps instead of a
# DisplayTransfer; the texture cache drops it as well, and the quad drawn again shows the copied
# texels where make-capture.py's own byte-by-byte copy put them.
exit "$fail" ) >"$J/textured.out" 2>&1 && echo 0 >"$J/textured.rc.tmp" || echo $? >"$J/textured.rc.tmp"; mv "$J/textured.rc.tmp" "$J/textured.rc"; } &
{ ( fail=0  # job textured-tc
rm -rf "$FIX/rec-textured-tc"
genfix "$FIX/rec-textured-tc" python3 tests/pica/make-capture.py "$FIX/rec-textured-tc" textured-texcopy >"$FIX/rec-textured-tc.want"
set +e
"$PR" replay "$FIX/rec-textured-tc" 3 "$FIX/rec-textured-tc/top.png" "$FIX/rec-textured-tc/bottom.png" \
  >"$FIX/rec-textured-tc.got" 2>&1; rc=$?
"$PR" compare "$FIX/rec-textured-tc/bottom.png" "$FIX/rec-textured-tc/want-bottom.png" 1 >"$FIX/rec-tex-tc-b.txt" 2>&1; cb=$?
set -e
if [ "$rc" -eq 0 ] && grep -v '^pica-replay: memory ' "$FIX/rec-textured-tc.got" | cmp -s "$FIX/rec-textured-tc.want" - &&
   [ "$cb" -eq 0 ] && [ "$(tail -n 1 "$FIX/rec-textured-tc.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   pica-replay draws a texture a TextureCopy overwrote with its new texels"
else
  echo "FAIL: pica-replay textured-texcopy (exit $rc, compare $cb):"
  cat "$FIX/rec-textured-tc.got" "$FIX/rec-tex-tc-b.txt" | sed 's/^/      /'; fail=1
fi
# Clamp to border (wrap 1) on S, clamp to edge on T: a quad whose texture coordinates run
# -0.5..1.5 over the top screen's buffer with nearest filters and BORDER_COLOR 0x081 non-zero;
# the top screen at the end of frame 3 equals, at tolerance 0, make-capture.py's own sampler
# (outside [0, 1) on S is the border colour, T clamps to its edge texel). The same picture on
# the shader fallback path (PICA_GL_NO_BORDER_CLAMP=1, no GL CLAMP_TO_BORDER); wrap 4 stops at
# TEXUNIT0_PARAM in the replays block.
{ ( fail=0  # job border
rm -rf "$FIX/rec-border"
genfix "$FIX/rec-border" python3 tests/pica/make-capture.py "$FIX/rec-border" border >"$FIX/rec-border.want"
set +e
"$PR" replay "$FIX/rec-border" 3 "$FIX/rec-border/top.png" "$FIX/rec-border/bottom.png" >"$FIX/rec-border.got" 2>&1; rc=$?
"$PR" compare "$FIX/rec-border/top.png" "$FIX/rec-border/want-top.png" 0 >"$FIX/rec-border-cmp.txt" 2>&1; cb=$?
set -e
if [ "$rc" -eq 0 ] && grep -v '^pica-replay: memory ' "$FIX/rec-border.got" | cmp -s "$FIX/rec-border.want" - &&
   [ "$cb" -eq 0 ] && grep -qx 'pica-replay: SAME max difference 0 (tolerance 0)' "$FIX/rec-border-cmp.txt" &&
   [ "$(tail -n 1 "$FIX/rec-border.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   pica-replay draws clamp to border on S and clamp to edge on T like the synthetic golden"
else
  echo "FAIL: pica-replay border (exit $rc, compare $cb):"
  cat "$FIX/rec-border.got" "$FIX/rec-border-cmp.txt" | sed 's/^/      /'; fail=1
fi
# The shader fallback when the context has no GL CLAMP_TO_BORDER (the same recording, the same
# output paths, the same golden at tolerance 0).
set +e
PICA_GL_NO_BORDER_CLAMP=1 "$PR" replay "$FIX/rec-border" 3 "$FIX/rec-border/top.png" "$FIX/rec-border/bottom.png" >"$FIX/rec-border-nb.got" 2>&1; nrc=$?
"$PR" compare "$FIX/rec-border/top.png" "$FIX/rec-border/want-top.png" 0 >"$FIX/rec-border-nb-cmp.txt" 2>&1; ncb=$?
set -e
if [ "$nrc" -eq 0 ] && grep -v '^pica-replay: memory ' "$FIX/rec-border-nb.got" | cmp -s "$FIX/rec-border.want" - &&
   [ "$ncb" -eq 0 ] && grep -qx 'pica-replay: SAME max difference 0 (tolerance 0)' "$FIX/rec-border-nb-cmp.txt" &&
   [ "$(tail -n 1 "$FIX/rec-border-nb.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   pica-replay draws clamp to border through the fragment shader when GL has no border clamp"
else
  echo "FAIL: pica-replay border fallback (exit $nrc, compare $ncb):"
  cat "$FIX/rec-border-nb.got" "$FIX/rec-border-nb-cmp.txt" | sed 's/^/      /'; fail=1
fi
exit "$fail" ) >"$J/border.out" 2>&1 && echo 0 >"$J/border.rc.tmp" || echo $? >"$J/border.rc.tmp"; mv "$J/border.rc.tmp" "$J/border.rc"; } &
# The fragment operations: seven overlapping triangles with the depth test and write, four kinds
# of blend with BLEND_COLOR, the alpha test keeping one triangle and discarding another (whose
# depth would hide a later one), and the colour write mask; the bottom screen at the end of frame
# 3 equals, within 2 per channel, the one tests/pica/make-capture.py computes on its own.
exit "$fail" ) >"$J/textured-tc.out" 2>&1 && echo 0 >"$J/textured-tc.rc.tmp" || echo $? >"$J/textured-tc.rc.tmp"; mv "$J/textured-tc.rc.tmp" "$J/textured-tc.rc"; } &
{ ( fail=0  # job fragment
rm -rf "$FIX/rec-fragment"
genfix "$FIX/rec-fragment" python3 tests/pica/make-capture.py "$FIX/rec-fragment" fragment >"$FIX/rec-fragment.want"
# Run on llvmpipe (LIBGL_ALWAYS_SOFTWARE=1), as the GL checks use Mesa's software renderer.
set +e
LIBGL_ALWAYS_SOFTWARE=1 "$PR" replay "$FIX/rec-fragment" 3 "$FIX/rec-fragment/top.png" "$FIX/rec-fragment/bottom.png" \
  >"$FIX/rec-fragment.got" 2>&1; rc=$?
"$PR" compare "$FIX/rec-fragment/bottom.png" "$FIX/rec-fragment/want-bottom.png" 2 >"$FIX/rec-frag-b.txt" 2>&1; cb=$?
set -e
if [ "$rc" -eq 0 ] && grep -v '^pica-replay: memory ' "$FIX/rec-fragment.got" | cmp -s "$FIX/rec-fragment.want" - &&
   [ "$cb" -eq 0 ] && [ "$(tail -n 1 "$FIX/rec-fragment.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   pica-replay draws blended, alpha-tested and depth-tested triangles like the synthetic golden"
else
  echo "FAIL: pica-replay fragment (exit $rc, compare $cb):"
  cat "$FIX/rec-fragment.got" "$FIX/rec-frag-b.txt" | sed 's/^/      /'; fail=1
fi
exit "$fail" ) >"$J/fragment.out" 2>&1 && echo 0 >"$J/fragment.rc.tmp" || echo $? >"$J/fragment.rc.tmp"; mv "$J/fragment.rc.tmp" "$J/fragment.rc"; } &
{ ( fail=0  # job w-buffer
rm -rf "$FIX/rec-w-buffer"
genfix "$FIX/rec-w-buffer" python3 tests/pica/make-capture.py "$FIX/rec-w-buffer" w-buffer >"$FIX/rec-w-buffer.want"
# The W-buffer (DEPTHMAP_MODE 0) depth test: under Z-buffer triangle 1 (drawn second) has depth
# 0.375 and fails the Greater test behind triangle 0's 0.5; under W-buffer its depth is 0.75 and
# it passes, covering the overlap. The top screen at the end of frame 3 equals, within 2 per
# channel, the one tests/pica/make-capture.py computes with W-buffer depth; the same with the
# separable programs, where the fragment shader gets pica_depth on its own.
set +e
LIBGL_ALWAYS_SOFTWARE=1 "$PR" replay "$FIX/rec-w-buffer" 3 "$FIX/rec-w-buffer/top.png" "$FIX/rec-w-buffer/bottom.png" \
  >"$FIX/rec-w-buffer.got" 2>&1; rc=$?
"$PR" compare "$FIX/rec-w-buffer/top.png" "$FIX/rec-w-buffer/want-top.png" 2 >"$FIX/rec-w-b.txt" 2>&1; ct=$?
LIBGL_ALWAYS_SOFTWARE=1 PICA_REPLAY_SEPARABLE=1 "$PR" replay "$FIX/rec-w-buffer" 3 \
  "$FIX/rec-w-buffer/sep-top.png" "$FIX/rec-w-buffer/sep-bottom.png" >"$FIX/rec-w-buffer.sep.got" 2>&1; src=$?
"$PR" compare "$FIX/rec-w-buffer/sep-top.png" "$FIX/rec-w-buffer/want-top.png" 2 >"$FIX/rec-w-b-sep.txt" 2>&1; ct2=$?
set -e
if [ "$rc" -eq 0 ] && grep -v '^pica-replay: memory ' "$FIX/rec-w-buffer.got" | cmp -s "$FIX/rec-w-buffer.want" - &&
   [ "$ct" -eq 0 ] && [ "$(tail -n 1 "$FIX/rec-w-buffer.got")" = "pica: END after 4 frames" ] &&
   [ "$src" -eq 0 ] && [ "$ct2" -eq 0 ] && [ "$(tail -n 1 "$FIX/rec-w-buffer.sep.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   pica-replay draws W-buffered triangles whose depth order differs from Z-buffer, like the synthetic golden"
else
  echo "FAIL: pica-replay w-buffer (exit $rc $src, compares $ct $ct2):"
  cat "$FIX/rec-w-buffer.got" "$FIX/rec-w-b.txt" "$FIX/rec-w-buffer.sep.got" "$FIX/rec-w-b-sep.txt" | sed 's/^/      /'; fail=1
fi
exit "$fail" ) >"$J/w-buffer.out" 2>&1 && echo 0 >"$J/w-buffer.rc.tmp" || echo $? >"$J/w-buffer.rc.tmp"; mv "$J/w-buffer.rc.tmp" "$J/w-buffer.rc"; } &
# The renderer's repeats (pipeline.h): five blended draws that differ only in the vertex
# uniforms c20 and c21 (position and colour) are drawn as instances of one call, each with its
# own uniforms and in order: the picture equals the synthetic golden within 2 per channel, and
# the draw count shows the instances.
{ ( fail=0  # job repeats
rm -rf "$FIX/rec-repeats"
genfix "$FIX/rec-repeats" python3 tests/pica/make-capture.py "$FIX/rec-repeats" repeats >"$FIX/rec-repeats.want"
set +e
LIBGL_ALWAYS_SOFTWARE=1 "$PR" replay "$FIX/rec-repeats" 3 "$FIX/rec-repeats/top.png" "$FIX/rec-repeats/bottom.png" \
  >"$FIX/rec-repeats.got" 2>&1; rc=$?
"$PR" compare "$FIX/rec-repeats/bottom.png" "$FIX/rec-repeats/want-bottom.png" 2 >>"$FIX/rec-repeats.got" 2>&1; cb=$?
LIBGL_ALWAYS_SOFTWARE=1 "$PR" frames "$FIX/rec-repeats" 0 3 >>"$FIX/rec-repeats.got" 2>&1; cf=$?
set -e
if [ "$rc" -eq 0 ] && [ "$cb" -eq 0 ] && [ "$cf" -eq 0 ] &&
   grep -q '^pica-replay: frames 0-3: draws 2 draws, .*; instances 3 in 1 calls$' "$FIX/rec-repeats.got"; then
  echo "ok:   pica-replay draws repeats that differ only in vertex uniforms as instances, like the synthetic golden"
else
  echo "FAIL: pica-replay repeats (exit $rc, compare $cb, frames $cf):"
  sed 's/^/      /' "$FIX/rec-repeats.got"; fail=1
fi
# The blend equations (BLEND_FUNC bits 0-2 and 8-10): Subtract, Reverse subtract, Minimum and
# Maximum, RGB and alpha apart, over a plain draw and over the background, then a draw that shows
# the alpha they left; the bottom screen at the end of frame 3 equals, within 2 per channel, the
# one tests/pica/make-capture.py computes on its own. Every equation as Add, or the RGB equation
# on both halves, changes it.
exit "$fail" ) >"$J/repeats.out" 2>&1 && echo 0 >"$J/repeats.rc.tmp" || echo $? >"$J/repeats.rc.tmp"; mv "$J/repeats.rc.tmp" "$J/repeats.rc"; } &
{ ( fail=0  # job equation
rm -rf "$FIX/rec-equation"
genfix "$FIX/rec-equation" python3 tests/pica/make-capture.py "$FIX/rec-equation" equation >"$FIX/rec-equation.want"
set +e
LIBGL_ALWAYS_SOFTWARE=1 "$PR" replay "$FIX/rec-equation" 3 "$FIX/rec-equation/top.png" "$FIX/rec-equation/bottom.png" \
  >"$FIX/rec-equation.got" 2>&1; rc=$?
"$PR" compare "$FIX/rec-equation/bottom.png" "$FIX/rec-equation/want-bottom.png" 2 >"$FIX/rec-eq-b.txt" 2>&1; cb=$?
set -e
if [ "$rc" -eq 0 ] && grep -v '^pica-replay: memory ' "$FIX/rec-equation.got" | cmp -s "$FIX/rec-equation.want" - &&
   [ "$cb" -eq 0 ] && [ "$(tail -n 1 "$FIX/rec-equation.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   pica-replay draws the blend equations, RGB and alpha apart, like the synthetic golden"
else
  echo "FAIL: pica-replay equation (exit $rc, compare $cb):"
  cat "$FIX/rec-equation.got" "$FIX/rec-eq-b.txt" | sed 's/^/      /'; fail=1
fi
# The fog: two quads in a combiner constant through fog mode 5, one with Z flip, their depth
# running 0 to 1 across the buffer, with a fog table of our own sent through FOG_LUT_INDEX and two
# of the DATA ids; the bottom screen at the end of frame 3 equals, within 2 per channel, the one
# tests/pica/make-capture.py computes on its own (the table read at each pixel centre's depth),
# the top screen exactly.
exit "$fail" ) >"$J/equation.out" 2>&1 && echo 0 >"$J/equation.rc.tmp" || echo $? >"$J/equation.rc.tmp"; mv "$J/equation.rc.tmp" "$J/equation.rc"; } &
{ ( fail=0  # job fog
rm -rf "$FIX/rec-fog"
genfix "$FIX/rec-fog" python3 tests/pica/make-capture.py "$FIX/rec-fog" fog >"$FIX/rec-fog.want"
set +e
"$PR" replay "$FIX/rec-fog" 3 "$FIX/rec-fog/top.png" "$FIX/rec-fog/bottom.png" \
  >"$FIX/rec-fog.got" 2>&1; rc=$?
"$PR" compare "$FIX/rec-fog/bottom.png" "$FIX/rec-fog/want-bottom.png" 2 >"$FIX/rec-fog-b.txt" 2>&1; cb=$?
"$PR" compare "$FIX/rec-fog/top.png" "$FIX/rec-fog/want-top.png" 0 >"$FIX/rec-fog-t.txt" 2>&1; ct=$?
set -e
if [ "$rc" -eq 0 ] && grep -v '^pica-replay: memory ' "$FIX/rec-fog.got" | cmp -s "$FIX/rec-fog.want" - &&
   [ "$cb" -eq 0 ] && [ "$ct" -eq 0 ] && [ "$(tail -n 1 "$FIX/rec-fog.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   pica-replay draws two depth-graded quads through a fog table like the synthetic golden"
else
  echo "FAIL: pica-replay fog (exit $rc, compares $cb $ct):"
  cat "$FIX/rec-fog.got" "$FIX/rec-fog-b.txt" "$FIX/rec-fog-t.txt" | sed 's/^/      /'; fail=1
fi
{ ( fail=0  # job w-buffer-fog
rm -rf "$FIX/rec-w-buffer-fog"
genfix "$FIX/rec-w-buffer-fog" python3 tests/pica/make-capture.py "$FIX/rec-w-buffer-fog" w-buffer-fog >"$FIX/rec-w-buffer-fog.want"
# W-buffer (DEPTHMAP_MODE 0) fog: two quads with w 2 (clip x and y doubled, z = -x_ndc / 2) and
# the depth map's scale -1, offset 0.25, so W depth scale * z + offset * w runs 0 to 1 where Z
# depth scale * z / w + offset runs 0 to 0.5; the second half has Z flip. The bottom screen at
# the end of frame 3 equals, within 2 per channel, make-capture.py's golden read at the W depth,
# in the default and separable pipelines; the top screen is unchanged.
set +e
LIBGL_ALWAYS_SOFTWARE=1 "$PR" replay "$FIX/rec-w-buffer-fog" 3 "$FIX/rec-w-buffer-fog/top.png" "$FIX/rec-w-buffer-fog/bottom.png" \
  >"$FIX/rec-w-buffer-fog.got" 2>&1; rc=$?
"$PR" compare "$FIX/rec-w-buffer-fog/bottom.png" "$FIX/rec-w-buffer-fog/want-bottom.png" 2 >"$FIX/rec-w-buffer-fog-b.txt" 2>&1; cb=$?
"$PR" compare "$FIX/rec-w-buffer-fog/top.png" "$FIX/rec-w-buffer-fog/want-top.png" 0 >"$FIX/rec-w-buffer-fog-t.txt" 2>&1; ct=$?
LIBGL_ALWAYS_SOFTWARE=1 PICA_REPLAY_SEPARABLE=1 "$PR" replay "$FIX/rec-w-buffer-fog" 3 \
  "$FIX/rec-w-buffer-fog/sep-top.png" "$FIX/rec-w-buffer-fog/sep-bottom.png" >"$FIX/rec-w-buffer-fog.sep.got" 2>&1; src=$?
"$PR" compare "$FIX/rec-w-buffer-fog/sep-bottom.png" "$FIX/rec-w-buffer-fog/want-bottom.png" 2 >"$FIX/rec-w-buffer-fog-b-sep.txt" 2>&1; cb2=$?
"$PR" compare "$FIX/rec-w-buffer-fog/sep-top.png" "$FIX/rec-w-buffer-fog/want-top.png" 0 >"$FIX/rec-w-buffer-fog-t-sep.txt" 2>&1; ct2=$?
set -e
if [ "$rc" -eq 0 ] && grep -v '^pica-replay: memory ' "$FIX/rec-w-buffer-fog.got" | cmp -s "$FIX/rec-w-buffer-fog.want" - &&
   [ "$cb" -eq 0 ] && [ "$ct" -eq 0 ] && [ "$(tail -n 1 "$FIX/rec-w-buffer-fog.got")" = "pica: END after 4 frames" ] &&
   [ "$src" -eq 0 ] && [ "$cb2" -eq 0 ] && [ "$ct2" -eq 0 ] && [ "$(tail -n 1 "$FIX/rec-w-buffer-fog.sep.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   pica-replay draws W-buffer fog at the W depth, with Z flip, like the synthetic golden"
else
  echo "FAIL: pica-replay w-buffer-fog (exit $rc $src, compares $cb $ct $cb2 $ct2):"
  cat "$FIX/rec-w-buffer-fog.got" "$FIX/rec-w-buffer-fog-b.txt" "$FIX/rec-w-buffer-fog-t.txt" \
      "$FIX/rec-w-buffer-fog.sep.got" "$FIX/rec-w-buffer-fog-b-sep.txt" "$FIX/rec-w-buffer-fog-t-sep.txt" | sed 's/^/      /'; fail=1
fi
exit "$fail" ) >"$J/w-buffer-fog.out" 2>&1 && echo 0 >"$J/w-buffer-fog.rc.tmp" || echo $? >"$J/w-buffer-fog.rc.tmp"; mv "$J/w-buffer-fog.rc.tmp" "$J/w-buffer-fog.rc"; } &
# The orientation: an "L" and a 16x16 texture whose texels all differ, drawn into the bottom
# screen's buffer, transferred and presented. The bottom screen at the end of frame 3 equals,
# exactly, the image tests/pica/make-capture.py paints in the screen's own axes (the L upright,
# the texture upright and unmirrored, memory row 0 at the top), and the memory line equals the
# one its own rasterizer gives (window row y in memory row 319 - y): a mirror, turn or
# transposition anywhere from the vertices to the PNG changes one or the other.
exit "$fail" ) >"$J/fog.out" 2>&1 && echo 0 >"$J/fog.rc.tmp" || echo $? >"$J/fog.rc.tmp"; mv "$J/fog.rc.tmp" "$J/fog.rc"; } &
{ ( fail=0  # job orient
rm -rf "$FIX/rec-orient"
genfix "$FIX/rec-orient" python3 tests/pica/make-capture.py "$FIX/rec-orient" orient >"$FIX/rec-orient.want"
set +e
"$PR" replay "$FIX/rec-orient" 3 "$FIX/rec-orient/top.png" "$FIX/rec-orient/bottom.png" \
  >"$FIX/rec-orient.got" 2>&1; rc=$?
"$PR" compare "$FIX/rec-orient/bottom.png" "$FIX/rec-orient/want-bottom.png" 0 >"$FIX/rec-ori-b.txt" 2>&1; cb=$?
"$PR" compare "$FIX/rec-orient/top.png" "$FIX/rec-orient/want-top.png" 0 >"$FIX/rec-ori-t.txt" 2>&1; ct=$?
set -e
if [ "$rc" -eq 0 ] && cmp -s "$FIX/rec-orient.want" "$FIX/rec-orient.got" && [ "$cb" -eq 0 ] &&
   [ "$ct" -eq 0 ] && [ "$(tail -n 1 "$FIX/rec-orient.got")" = "pica: END after 4 frames" ]; then
  echo "ok:   pica-replay shows an L and a texture upright and unmirrored on the bottom screen"
else
  echo "FAIL: pica-replay orient (exit $rc, compares $cb $ct):"
  cat "$FIX/rec-orient.got" "$FIX/rec-ori-b.txt" "$FIX/rec-ori-t.txt" | sed 's/^/      /'; fail=1
fi
# Native resolution with draws (targets.h, native_screens): the orientation recording's L and
# texture lie on whole 1x pixels, so drawn at the bottom panel's 2/1 (480x640, the viewport at
# the scale) the presented bottom screen is the 1x golden up nearest, and the memory line - the
# render target reduced to 1x on the GPU and written back - is the 1x rasterizer's, byte for
# byte; only the "wrote" lines (the PNGs' paths and sizes) differ.
set +e
PICA_REPLAY_NATIVE=1 "$PR" replay "$FIX/rec-orient" 3 "$FIX/rec-orient/native-top.png" \
  "$FIX/rec-orient/native-bottom.png" >"$FIX/rec-ori-native.got" 2>&1; rc=$?
python3 tests/pica/png-upscale.py "$FIX/rec-orient/want-bottom.png" "$FIX/rec-orient/native-bottom.png" \
  >"$FIX/rec-ori-native-b.txt" 2>&1; cb=$?
python3 tests/pica/png-upscale.py "$FIX/rec-orient/want-top.png" "$FIX/rec-orient/native-top.png" \
  >"$FIX/rec-ori-native-t.txt" 2>&1; ct=$?
grep -v '^pica-replay: wrote ' "$FIX/rec-orient.want" >"$FIX/rec-ori-native.want"
grep -v '^pica-replay: wrote ' "$FIX/rec-ori-native.got" | cmp -s "$FIX/rec-ori-native.want" -; cl=$?
set -e
if [ "$rc" -eq 0 ] && [ "$cb" -eq 0 ] && [ "$ct" -eq 0 ] && [ "$cl" -eq 0 ] &&
   grep -qx "png-upscale: SAME 640x480 from 320x240" "$FIX/rec-ori-native-b.txt" &&
   grep -qx "png-upscale: SAME 640x384 from 400x240" "$FIX/rec-ori-native-t.txt"; then
  echo "ok:   PICA_REPLAY_NATIVE=1: the orientation's draws at 2/1 are the 1x golden up nearest, memory the 1x bytes"
else
  echo "FAIL: pica-replay native orient (exit $rc, checks $cb $ct, log $cl):"
  cat "$FIX/rec-ori-native.got" "$FIX/rec-ori-native-b.txt" "$FIX/rec-ori-native-t.txt" | sed 's/^/      /'; fail=1
fi
# The same draws with PICA_REPLAY_NATIVE=2 (the bottom at 2/1 as at native 1, the top at twice its
# size, 800x480): both the 1x goldens up nearest, memory the 1x bytes.
set +e
PICA_REPLAY_NATIVE=2 "$PR" replay "$FIX/rec-orient" 3 "$FIX/rec-orient/twice-top.png" \
  "$FIX/rec-orient/twice-bottom.png" >"$FIX/rec-ori-twice.got" 2>&1; rc=$?
python3 tests/pica/png-upscale.py "$FIX/rec-orient/want-bottom.png" "$FIX/rec-orient/twice-bottom.png" \
  >"$FIX/rec-ori-twice-b.txt" 2>&1; cb=$?
python3 tests/pica/png-upscale.py "$FIX/rec-orient/want-top.png" "$FIX/rec-orient/twice-top.png" \
  >"$FIX/rec-ori-twice-t.txt" 2>&1; ct=$?
grep -v '^pica-replay: wrote ' "$FIX/rec-ori-twice.got" | cmp -s "$FIX/rec-ori-native.want" -; cl=$?
set -e
if [ "$rc" -eq 0 ] && [ "$cb" -eq 0 ] && [ "$ct" -eq 0 ] && [ "$cl" -eq 0 ] &&
   grep -qx "png-upscale: SAME 640x480 from 320x240" "$FIX/rec-ori-twice-b.txt" &&
   grep -qx "png-upscale: SAME 800x480 from 400x240" "$FIX/rec-ori-twice-t.txt"; then
  echo "ok:   PICA_REPLAY_NATIVE=2: the orientation's draws at twice the size are the 1x golden up nearest, memory the 1x bytes"
else
  echo "FAIL: pica-replay twice orient (exit $rc, checks $cb $ct, log $cl):"
  cat "$FIX/rec-ori-twice.got" "$FIX/rec-ori-twice-b.txt" "$FIX/rec-ori-twice-t.txt" | sed 's/^/      /'; fail=1
fi
# profile.h DrawChanges: `pica-replay frames` counts per draw what changed since the draw before.
# The fragment recording's seven draws: the first counts as all changed
# (7F); each sends a uniform (its combiner constant), three change program and uniforms (60), two
# also the fixed state (64: blend, masks), one only uniforms (20); the orientation recording's
# three: the first all changed, the next two the same in everything but their vertex range (00),
# triangles after triangles from the same arrays; the textured recording's thirteen each read
# another texture (08). The mask recording's three draws differ only in glColorMask's red and
# green bits (DEPTH_COLOR_MASK): 40 twice, the colour mask being the only item sent. The equation
# recording's eight draws: each blend changes its equation or turns the blend on or off (60),
# but its seventh draw keeps the sixth's whole blend and sends only its constant (20): the blend
# equation is state sent on a change, not per draw. Times are the host's and left out.
exit "$fail" ) >"$J/orient.out" 2>&1 && echo 0 >"$J/orient.rc.tmp" || echo $? >"$J/orient.rc.tmp"; mv "$J/orient.rc.tmp" "$J/orient.rc"; } &
{ ( fail=0  # job mask
rm -rf "$FIX/rec-mask"
genfix "$FIX/rec-mask" python3 tests/pica/make-capture.py "$FIX/rec-mask" mask >"$FIX/rec-mask.want"
exit "$fail" ) >"$J/mask.out" 2>&1 && echo 0 >"$J/mask.rc.tmp" || echo $? >"$J/mask.rc.tmp"; mv "$J/mask.rc.tmp" "$J/mask.rc"; } &
{ ( fail=0; pj_need fragment equation mask textured orient  # job changes
for case in "rec-fragment|7 draws, changed: pass 1 target 1 program 3 texture 1 format 1 uniform 7 state 6; none 0, mergeable 0, same arrays 0; masks 60:3 64:2 20:1 7F:1; sends c 0 (vec4 0 span 0) b 0 depth 1 const 7 sampler0 0 sampler1 0 sampler2 0 bias 0 border 0 border-axes 0 fog-colour 0 fog-lut 0 alpha-ref 2 tag-value 2 tag-map 0 buffer 0 lit 0 light 0 spec 0 lut-d0 0 lut-fr 0 atten 0 lut-da 0; instances 0 in 0 calls" \
            "rec-equation|8 draws, changed: pass 1 target 1 program 1 texture 1 format 1 uniform 8 state 7; none 0, mergeable 0, same arrays 0; masks 60:6 20:1 7F:1; sends c 0 (vec4 0 span 0) b 0 depth 1 const 8 sampler0 0 sampler1 0 sampler2 0 bias 0 border 0 border-axes 0 fog-colour 0 fog-lut 0 alpha-ref 0 tag-value 1 tag-map 0 buffer 0 lit 0 light 0 spec 0 lut-d0 0 lut-fr 0 atten 0 lut-da 0; instances 0 in 0 calls" \
            "rec-mask|3 draws, changed: pass 1 target 1 program 1 texture 1 format 1 uniform 1 state 3; none 0, mergeable 0, same arrays 0; masks 40:2 7F:1; sends c 0 (vec4 0 span 0) b 0 depth 1 const 1 sampler0 0 sampler1 0 sampler2 0 bias 0 border 0 border-axes 0 fog-colour 0 fog-lut 0 alpha-ref 0 tag-value 1 tag-map 0 buffer 0 lit 0 light 0 spec 0 lut-d0 0 lut-fr 0 atten 0 lut-da 0; instances 0 in 0 calls" \
            "rec-textured|13 draws, changed: pass 1 target 1 program 4 texture 13 format 1 uniform 3 state 2; none 0, mergeable 0, same arrays 0; masks 08:8 2C:2 0C:1 48:1 7F:1; sends c 0 (vec4 0 span 0) b 0 depth 1 const 0 sampler0 2 sampler1 0 sampler2 1 bias 3 border 3 border-axes 3 fog-colour 0 fog-lut 0 alpha-ref 0 tag-value 3 tag-map 0 buffer 0 lit 0 light 0 spec 0 lut-d0 0 lut-fr 0 atten 0 lut-da 0; instances 0 in 0 calls" \
            "rec-orient|3 draws, changed: pass 1 target 1 program 1 texture 1 format 1 uniform 1 state 1; none 2, mergeable 2, same arrays 2; masks 00:2 7F:1; sends c 0 (vec4 0 span 0) b 0 depth 1 const 0 sampler0 1 sampler1 0 sampler2 0 bias 1 border 1 border-axes 1 fog-colour 0 fog-lut 0 alpha-ref 0 tag-value 1 tag-map 0 buffer 0 lit 0 light 0 spec 0 lut-d0 0 lut-fr 0 atten 0 lut-da 0; instances 0 in 0 calls"; do
  rec=${case%%|*}; want="pica-replay: frames 0-3: draws ${case#*|}"
  # The counts are the separable programs' (a pipeline object, one uniform record per stage
  # program); the default's linked programs keep one record per pair, so a draw after a program
  # change sends the depth range again (run just below).
  set +e
  PICA_REPLAY_SEPARABLE=1 LIBGL_ALWAYS_SOFTWARE=1 "$PR" frames "$FIX/$rec" 0 3 >"$FIX/$rec.changes" 2>&1; rc=$?
  set -e
  got=$(grep '^pica-replay: frames 0-3: draws ' "$FIX/$rec.changes" |
        sed -E 's/ \([0-9.]+ us\)//g; s/(:[0-9]+)\/[0-9.]+/\1/g; s/; call us [0-9.]+//')
  if [ "$rc" -eq 0 ] && [ "$got" = "$want" ]; then
    echo "ok:   pica-replay frames counts what changed between draws ($rec)"
  else
    echo "FAIL: pica-replay frames' draw changes on $rec (exit $rc), want [$want]:"; echo "      got [$got]"; fail=1
  fi
done
# The same two recordings with the default's linked programs: only the depth range sends differ
# (the fragment recording's three program changes send it twice, the textured recording's four
# three times); the changed-state counts and every other send are the separable ones.
for case in "rec-fragment|depth 1|depth 2" "rec-textured|depth 1|depth 3"; do
  rec=${case%%|*}; rest=${case#*|}; from=${rest%%|*}; to=${rest#*|}
  LIBGL_ALWAYS_SOFTWARE=1 "$PR" frames "$FIX/$rec" 0 3 >"$FIX/$rec.linked" 2>&1 || true
  want=$(grep '^pica-replay: frames 0-3: draws ' "$FIX/$rec.changes" | sed -E 's/ \([0-9.]+ us\)//g; s/(:[0-9]+)\/[0-9.]+/\1/g; s/; call us [0-9.]+//; s/'"$from"' /'"$to"' /')
  got=$(grep '^pica-replay: frames 0-3: draws ' "$FIX/$rec.linked" | sed -E 's/ \([0-9.]+ us\)//g; s/(:[0-9]+)\/[0-9.]+/\1/g; s/; call us [0-9.]+//')
  if [ -n "$got" ] && [ "$got" = "$want" ]; then
    echo "ok:   pica-replay frames with the linked programs ($rec): one more depth sends, the rest as separable"
  else
    echo "FAIL: pica-replay frames with the linked programs on $rec, want [$want]:"; echo "      got [$got]"; fail=1
  fi
done
# The deferral (the default) and the direct path (PICA_REPLAY_DIRECT=1, bit 0 of the lever) draw the
# same pictures: the digests of each frame are equal on the synthetic recordings.
exit "$fail" ) >"$J/changes.out" 2>&1 && echo 0 >"$J/changes.rc.tmp" || echo $? >"$J/changes.rc.tmp"; mv "$J/changes.rc.tmp" "$J/changes.rc"; } &
{ ( fail=0; pj_need fragment equation mask textured orient triangle w-buffer  # job digest-direct
same=1
for rec in rec-fragment rec-equation rec-mask rec-textured rec-orient rec-triangle rec-w-buffer; do
  d0=$(LIBGL_ALWAYS_SOFTWARE=1 "$PR" digest "$FIX/$rec" 2>&1 | grep '^frame ')
  d1=$(PICA_REPLAY_DIRECT=1 LIBGL_ALWAYS_SOFTWARE=1 "$PR" digest "$FIX/$rec" 2>&1 | grep '^frame ')
  if [ -z "$d0" ] || [ "$d0" != "$d1" ]; then echo "FAIL: pica-replay digests of $rec differ between the deferral and PICA_REPLAY_DIRECT=1"; same=0; fail=1; fi
done
[ "$same" -eq 1 ] && echo "ok:   pica-replay's digests are equal on the deferral and the direct path (7 synthetic recordings)"
# The slots (the default) and the single held draw (PICA_REPLAY_SINGLE=1, bit 6 of the lever) draw
# the same pictures on the synthetic recordings (no depth ties there).
exit "$fail" ) >"$J/digest-direct.out" 2>&1 && echo 0 >"$J/digest-direct.rc.tmp" || echo $? >"$J/digest-direct.rc.tmp"; mv "$J/digest-direct.rc.tmp" "$J/digest-direct.rc"; } &
{ ( fail=0; pj_need fragment equation mask textured orient triangle w-buffer  # job digest-single
same=1
for rec in rec-fragment rec-equation rec-mask rec-textured rec-orient rec-triangle rec-w-buffer; do
  d0=$(LIBGL_ALWAYS_SOFTWARE=1 "$PR" digest "$FIX/$rec" 2>&1 | grep '^frame ')
  d1=$(PICA_REPLAY_SINGLE=1 LIBGL_ALWAYS_SOFTWARE=1 "$PR" digest "$FIX/$rec" 2>&1 | grep '^frame ')
  if [ -z "$d0" ] || [ "$d0" != "$d1" ]; then echo "FAIL: pica-replay digests of $rec differ between the slots and PICA_REPLAY_SINGLE=1"; same=0; fail=1; fi
done
[ "$same" -eq 1 ] && echo "ok:   pica-replay's digests are equal on the slots and the single held draw (7 synthetic recordings)"
# The four 3.2 calls are made only through glcompat (the extensions' on 3.1). pipeline.cpp's
# glCopyImageSubData is in a path no draw reaches (nothing sets Combiner::unknown_alpha), so no
# test could tell its revert; this does.
exit "$fail" ) >"$J/digest-single.out" 2>&1 && echo 0 >"$J/digest-single.rc.tmp" || echo $? >"$J/digest-single.rc.tmp"; mv "$J/digest-single.rc.tmp" "$J/digest-single.rc"; } &
{ ( fail=0  # job glcompat
direct=$(grep -nE '\bgl(CopyImageSubData|Enablei|Disablei|ColorMaski|IsEnabledi)\b' runtime/pica/replay/*.cpp |
         grep -v '^runtime/pica/replay/glcompat.cpp:' || true)
if [ -z "$direct" ] && grep -q 'glcompat::copy_image_sub_data' runtime/pica/replay/pipeline.cpp; then
  echo "ok:   runtime/pica/replay makes glCopyImageSubData, glEnablei, glDisablei and glColorMaski only through glcompat"
else
  echo "FAIL: a 3.2 call outside glcompat (OpenGL ES 3.1 has the extensions' only):"; echo "$direct" | sed 's/^/      /'; fail=1
fi
# An OpenGL ES 3.1 context (PICA_GL_ES31=1) draws the same pictures as 3.2: the digests of each
# frame are equal, on the deferral and on the direct path (listed calls and GL's at once), on the
# synthetic recordings.
exit "$fail" ) >"$J/glcompat.out" 2>&1 && echo 0 >"$J/glcompat.rc.tmp" || echo $? >"$J/glcompat.rc.tmp"; mv "$J/glcompat.rc.tmp" "$J/glcompat.rc"; } &
{ ( fail=0; pj_need fragment equation mask textured orient triangle texcopy-alpha w-buffer  # job digest-es31
same=1
for rec in rec-fragment rec-equation rec-mask rec-textured rec-orient rec-triangle rec-texcopy-alpha rec-w-buffer; do
  for lever in 0 1; do
    d0=$(PICA_REPLAY_DIRECT=$lever LIBGL_ALWAYS_SOFTWARE=1 "$PR" digest "$FIX/$rec" 2>&1 | grep '^frame ')
    d1=$(PICA_GL_ES31=1 PICA_REPLAY_DIRECT=$lever LIBGL_ALWAYS_SOFTWARE=1 "$PR" digest "$FIX/$rec" 2>&1 | grep '^frame ')
    if [ -z "$d0" ] || [ "$d0" != "$d1" ]; then echo "FAIL: pica-replay digests of $rec differ between ES 3.2 and PICA_GL_ES31=1 (PICA_REPLAY_DIRECT=$lever)"; same=0; fail=1; fi
  done
done
[ "$same" -eq 1 ] && echo "ok:   pica-replay's digests are equal on OpenGL ES 3.2 and 3.1 (8 synthetic recordings, deferral and direct)"
exit "$fail" ) >"$J/digest-es31.out" 2>&1 && echo 0 >"$J/digest-es31.rc.tmp" || echo $? >"$J/digest-es31.rc.tmp"; mv "$J/digest-es31.rc.tmp" "$J/digest-es31.rc"; } &
{ ( fail=0  # job png-upscale
# png-upscale.py checks the integer nearest-neighbour rule of the load into a scaled buffer
# (runtime/pica/replay/targets.cpp, upscale()): pixel (X, Y) of a W x H image is pixel
# (floor((X + 0.5) w / W), floor((Y + 0.5) h / H)) of the w x h source. Both fixtures are
# synthetic PNGs written here.
genfix "$FIX/upscale-small.png" python3 tests/pica/make-png.py "$FIX/upscale-small.png" 2 2 112233FF 445566FF --pixel 0 1 AABBCCDD
genfix "$FIX/upscale-big.png" python3 - "$FIX/upscale-big.png" <<'PYX'
import struct
import sys
import zlib

top = bytes.fromhex("445566FF")
base = bytes.fromhex("112233FF")
odd = bytes.fromhex("AABBCCDD")
rows = [
    [top] * 4,
    [top] * 4,
    [odd, odd, base, base],
    [odd, odd, base, base],
]
raw = b"".join(b"\0" + b"".join(row) for row in rows)


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


with open(sys.argv[1], "wb") as f:
    f.write(b"\x89PNG\r\n\x1a\n" +
            chunk(b"IHDR", struct.pack(">IIBBBBB", 4, 4, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(raw, 0)) + chunk(b"IEND", b""))
PYX
genfix "$FIX/upscale-differ.png" python3 tests/pica/make-png.py "$FIX/upscale-differ.png" 4 4 336699FF CC9966FF
set +e
python3 tests/pica/png-upscale.py "$FIX/upscale-small.png" "$FIX/upscale-big.png" >"$FIX/upscale-same.txt" 2>&1; ups=$?
python3 tests/pica/png-upscale.py "$FIX/upscale-small.png" "$FIX/upscale-differ.png" >"$FIX/upscale-bad.txt" 2>&1; upb=$?
set -e
if [ "$ups" -eq 0 ] && grep -qx 'png-upscale: SAME 4x4 from 2x2' "$FIX/upscale-same.txt" &&
   [ "$upb" -eq 1 ] && grep -q '^png-upscale: DIFFER ' "$FIX/upscale-bad.txt"; then
  echo "ok:   png-upscale.py accepts the nearest upscale and names a pixel that differs"
else
  echo "FAIL: png-upscale.py (same exit $ups, differ exit $upb):"
  cat "$FIX/upscale-same.txt" "$FIX/upscale-bad.txt" | sed 's/^/      /'; fail=1
fi
exit "$fail" ) >"$J/png-upscale.out" 2>&1 && echo 0 >"$J/png-upscale.rc.tmp" || echo $? >"$J/png-upscale.rc.tmp"; mv "$J/png-upscale.rc.tmp" "$J/png-upscale.rc"; } &
{ ( fail=0; pj_need replays  # job capture-check
if python3 tests/capture-check.py "$FIX/rec-end" | grep -qx 'CAPTURE CHECK: PASS 4 frames, 19 records'; then
  echo "ok:   the synthetic recording passes the capture's first reader"
else
  echo "FAIL: tests/capture-check.py refuses tests/pica/make-capture.py's recording"; fail=1
fi

exit "$fail" ) >"$J/capture-check.out" 2>&1 && echo 0 >"$J/capture-check.rc.tmp" || echo $? >"$J/capture-check.rc.tmp"; mv "$J/capture-check.rc.tmp" "$J/capture-check.rc"; } &
{ ( fail=0  # job names
# The register-name table equals the generator's output from the saved 3dbrew page, and the
# comparison can fail on a renamed id. Saved pages are never tracked, so a worktree starts
# without them: the page of this checkout counts first, then the one of the main checkout the
# worktree belongs to. A page missing in both is a failure, never a skip.
PAGE_URL="https://www.3dbrew.org/wiki/GPU/Internal_Registers"
PAGE_PATH="private/reference/www.3dbrew.org/wiki_GPU_Internal_Registers"
PAGE=$PAGE_PATH
if [ ! -f "$PAGE" ]; then
  common=$(git rev-parse --path-format=absolute --git-common-dir 2>/dev/null || true)
  [ -z "$common" ] || PAGE="$(dirname "$common")/$PAGE_PATH"
fi
if [ ! -f "$PAGE" ]; then
  # --refresh: the URL is listed in SOURCES.md already, and without it the tool refuses.
  echo "FAIL: pica-names: no saved page $PAGE_PATH; run: sh tools/fetch-reference.sh --refresh $PAGE_URL"
  fail=1
else
  if python3 tools/gen-pica-names.py "$PAGE" | cmp -s - runtime/pica/pica_names.inc; then
    echo "ok:   pica_names.inc equals tools/gen-pica-names.py's output"
  else
    echo "FAIL: runtime/pica/pica_names.inc differs from python3 tools/gen-pica-names.py (hand edit, or a page change)"
    fail=1
  fi
  if python3 tools/gen-pica-names.py "$PAGE" | sed 's/"TEXUNIT0_ADDR2"/"TEXUNIT0_ADDR9"/' 2>/dev/null |
     cmp -s - runtime/pica/pica_names.inc; then
    echo "FAIL: the names-table comparison cannot fail (a renamed id compares equal)"
    fail=1
  else
    echo "ok:   the names-table comparison fails on a renamed id"
  fi
fi
exit "$fail" ) >"$J/names.out" 2>&1 && echo 0 >"$J/names.rc.tmp" || echo $? >"$J/names.rc.tmp"; mv "$J/names.rc.tmp" "$J/names.rc"; } &
{ ( fail=0  # job png-crc
genfix "$FIX/png-base.png" python3 tests/pica/make-png.py "$FIX/png-base.png" 4 4 336699FF CC9966FF
nbad=0; bbad=""
for kind in crc-ihdr crc-idat crc-iend adler; do
  python3 tests/pica/corrupt-png.py "$FIX/png-base.png" "$FIX/png-$kind.png" "$kind"
  case $kind in adler) wantmsg='the Adler-32 checksum is missing or does not match' ;; *) wantmsg="a chunk's CRC does not match" ;; esac
  set +e
  "$PR" compare tests/pica/golden/clear-4x4.png "$FIX/png-$kind.png" 0 >"$FIX/png-$kind.txt" 2>&1; pk=$?
  set -e
  if [ "$pk" -eq 2 ] && grep -qx "pica-replay: FAIL $FIX/png-$kind.png: $wantmsg" "$FIX/png-$kind.txt"; then
    nbad=$((nbad + 1))
  else
    bbad="$bbad $kind"
  fi
done
if [ "$nbad" -eq 4 ]; then
  echo "ok:   pica-replay refuses a wrong chunk CRC (three chunks) and a wrong Adler-32 by name"
else
  echo "FAIL: pica-replay read a PNG with a damaged checksum:$bbad"; fail=1
fi
# A MEMORY record that starts before, crosses or lies past the end of VRAM or of the linear heap
# is a named STOP (a weakened bound would overflow the replay's image).
# tests/pica/make-capture-edge.py writes it and prints what the replay must print.
exit "$fail" ) >"$J/png-crc.out" 2>&1 && echo 0 >"$J/png-crc.rc.tmp" || echo $? >"$J/png-crc.rc.tmp"; mv "$J/png-crc.rc.tmp" "$J/png-crc.rc"; } &
{ ( fail=0  # job edge
nedge=0; bedge=""
for kind in vram-over vram-past vram-below linear-over linear-past linear-below; do
  rm -rf "$FIX/edge-$kind"
  genfix "$FIX/edge-$kind" python3 tests/pica/make-capture-edge.py "$FIX/edge-$kind" "$kind" >"$FIX/edge-$kind.want"
  set +e
  "$PR" replay "$FIX/edge-$kind" >"$FIX/edge-$kind.got" 2>&1; er=$?
  set -e
  if [ "$er" -eq 3 ] && cmp -s "$FIX/edge-$kind.want" "$FIX/edge-$kind.got" &&
     tail -n 1 "$FIX/edge-$kind.got" | grep -q '^pica: STOP MEMORY 0x[0-9A-F]*+0x[0-9A-F]* outside VRAM and the linear heap frame 1$'; then
    nedge=$((nedge + 1))
  else
    bedge="$bedge $kind"
  fi
done
if [ "$nedge" -eq 6 ]; then
  echo "ok:   pica-replay stops on records that cross or lie past the ends of VRAM and the linear heap"
else
  echo "FAIL: pica-replay on edge recordings:$bedge"; fail=1
fi
# (4) The FAIL branches of the test scripts (tests/run.sh, tests/lib.sh, tests/*/run.sh) print
# with `tail -n 2 a b`: the old form `tail -2 a b` is refused by this host's tail, and then
# `set -e` ended the suite at the first FAIL it reported.
exit "$fail" ) >"$J/edge.out" 2>&1 && echo 0 >"$J/edge.rc.tmp" || echo $? >"$J/edge.rc.tmp"; mv "$J/edge.rc.tmp" "$J/edge.rc"; } &
{ ( fail=0  # job tail-lint
if grep -nE 'tail -[0-9]+ +"[^"]*" +"' tests/run.sh tests/lib.sh tests/*/run.sh >/dev/null; then
  echo "FAIL: a test script has a multi-file 'tail -N a b' (use tail -n N)"; fail=1
else
  echo "ok:   no FAIL branch of tests/run.sh, tests/lib.sh or tests/*/run.sh uses a multi-file 'tail -N'"
fi
# (5) runtime/pica's tests also run built with AddressSanitizer and UBSan, so that a read one word
# past a list (which a plain build only notices at a page boundary) is a failure. A compiler
# without a usable sanitizer runtime is a named failure, never a skip.
exit "$fail" ) >"$J/tail-lint.out" 2>&1 && echo 0 >"$J/tail-lint.rc.tmp" || echo $? >"$J/tail-lint.rc.tmp"; mv "$J/tail-lint.rc.tmp" "$J/tail-lint.rc"; } &
{ ( fail=0  # job asan
# runtime/pica is compiled once (objects rebuilt on every run, no cross-run cache, so a stale
# object cannot make a test pass), then each test is compiled and linked against them; both
# steps run in parallel, the checks below stay sequential and in the old order. The compiler
# must link and run a -fsanitize=address,undefined probe: c++ first; else c++ compiles and the
# NDK's clang with the host x86_64 target supplies the runtime (its libstdc++ may be too old for
# the host's headers); else the NDK clang for both. Without one the check fails by name, never
# skips.
NDK=${ANDROID_NDK:-$HOME/Tools/android-sdk/ndk/27.2.12479018}
NDK_CXX="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/clang++ --target=x86_64-unknown-linux-gnu"
SAN_CXX=""; SAN_LD=""; PROBE="$FIX/asan-probe"
rm -f "$PROBE" "$PROBE.o"
if echo 'int main() { return 0; }' | c++ -x c++ -fsanitize=address,undefined - -o "$PROBE" >/dev/null 2>&1 &&
   "$PROBE" >/dev/null 2>&1; then
  SAN_CXX="c++"; SAN_LD="c++"
elif echo 'int main() { return 0; }' | c++ -x c++ -fPIC -fsanitize=address,undefined -c - -o "$PROBE.o" >/dev/null 2>&1 &&
     $NDK_CXX -fsanitize=address,undefined "$PROBE.o" -o "$PROBE" >/dev/null 2>&1 &&
     "$PROBE" >/dev/null 2>&1; then
  SAN_CXX="c++"; SAN_LD="$NDK_CXX"
elif echo 'int main() { return 0; }' | $NDK_CXX -x c++ -fsanitize=address,undefined - -o "$PROBE" >/dev/null 2>&1 &&
     "$PROBE" >/dev/null 2>&1; then
  SAN_CXX="$NDK_CXX"; SAN_LD="$NDK_CXX"
fi
if [ -n "$SAN_CXX" ]; then
  rm -rf "$FIX/asan"; mkdir -p "$FIX/asan/obj"; nsan=0; bsan=""
  # runtime/pica/replay/shaderlist.cpp is GL-free and reads RomFS bytes: t_shaderlist runs it
  # under the sanitizers too; content.cpp the same for t_content and t_once.
  SANFLAGS="-std=c++20 -O1 -g -fPIC -fsanitize=address,undefined -fno-sanitize-recover=all -fno-exceptions -fno-rtti -I runtime/pica -I runtime/pica/replay -I tests/pica"
  SANSRC="runtime/pica/*.cpp runtime/pica/replay/shaderlist.cpp runtime/pica/replay/content.cpp runtime/pica/replay/once.cpp runtime/pica/replay/once_feed.cpp runtime/pica/replay/once_ahead.cpp"
  export SANFLAGS FIX SAN_CXX SAN_LD
  set +e
  ls $SANSRC | xargs -P "$(nproc)" -I{} sh -c \
    'o=$FIX/asan/obj/$(basename {} .cpp); $SAN_CXX $SANFLAGS -c {} -o "$o.o" >"$o.txt" 2>&1'
  ls tests/pica/t_*.cpp | xargs -P "$(nproc)" -I{} sh -c \
    't=$(basename {} .cpp); $SAN_CXX $SANFLAGS -c {} -o "$FIX/asan/$t.o" >"$FIX/asan/$t.txt" 2>&1 && $SAN_LD $SANFLAGS "$FIX/asan/$t.o" "$FIX"/asan/obj/*.o -o "$FIX/asan/$t" >>"$FIX/asan/$t.txt" 2>&1'
  set -e
  for src in $SANSRC; do
    o="$FIX/asan/obj/$(basename "$src" .cpp)"
    [ -e "$o.o" ] || { echo "      $src did not compile:"; head -n 8 "$o.txt" | sed 's/^/      /'; }
  done
  for src in tests/pica/t_*.cpp; do
    tname=$(basename "$src" .cpp)
    set +e
    [ -x "$FIX/asan/$tname" ] && "$FIX/asan/$tname" >>"$FIX/asan/$tname.txt" 2>&1; sc=$?
    set -e
    if [ "$sc" -eq 0 ] && [ "$(tail -n 1 "$FIX/asan/$tname.txt")" = "PASS ${tname#t_}" ]; then
      nsan=$((nsan + 1))
    else
      bsan="$bsan $tname"; sed 's/^/      /' "$FIX/asan/$tname.txt" | tail -n 8
    fi
  done
  if [ -z "$bsan" ] && [ "$nsan" -gt 0 ]; then
    echo "ok:   the $nsan pica tests pass built with AddressSanitizer and UBSan"
  else
    echo "FAIL: pica tests under the sanitizers:$bsan"; fail=1
  fi
else
  echo "FAIL: no C++ compiler with a working -fsanitize=address,undefined runtime (tried c++ and NDK clang)"
  fail=1
fi
# Draw-once's planner thread (once_ahead.h) under ThreadSanitizer: compiled by c++ and linked by
# c++, else by the NDK's clang for the host, whose runtime then serves (probed as above; without
# either it fails by name).
TSAN_LD=""
for ld in "c++" "$NDK_CXX"; do
  rm -f "$FIX/tsan-probe" "$FIX/tsan-probe.o"
  if echo 'int main() { return 0; }' | c++ -x c++ -fPIC -fsanitize=thread -c - -o "$FIX/tsan-probe.o" >/dev/null 2>&1 &&
     $ld -fsanitize=thread "$FIX/tsan-probe.o" -o "$FIX/tsan-probe" >/dev/null 2>&1 &&
     "$FIX/tsan-probe" >/dev/null 2>&1; then
    TSAN_LD="$ld"; break
  fi
done
if [ -z "$TSAN_LD" ]; then
  echo "FAIL: no working -fsanitize=thread runtime (tried c++ and NDK clang)"
  fail=1
else
  rm -rf "$FIX/tsan"; mkdir -p "$FIX/tsan"
  TSANFLAGS="-std=c++20 -O1 -g -fPIC -fsanitize=thread -fno-exceptions -fno-rtti -I runtime/pica -I runtime/pica/replay -I tests/pica"
  export TSANFLAGS FIX
  set +e
  ls runtime/pica/*.cpp runtime/pica/replay/content.cpp runtime/pica/replay/once.cpp runtime/pica/replay/once_feed.cpp \
     runtime/pica/replay/once_ahead.cpp tests/pica/t_once_ahead.cpp |
    xargs -P "$(nproc)" -I{} sh -c 'c++ $TSANFLAGS -c {} -o "$FIX/tsan/$(basename {} .cpp).o" >"$FIX/tsan/$(basename {} .cpp).txt" 2>&1'
  $TSAN_LD -fsanitize=thread "$FIX"/tsan/*.o -o "$FIX/tsan/t_once_ahead" -pthread >"$FIX/tsan/run.log" 2>&1 &&
    TSAN_OPTIONS=halt_on_error=1 "$FIX/tsan/t_once_ahead" >>"$FIX/tsan/run.log" 2>&1
  tc=$?
  set -e
  if [ "$tc" -eq 0 ] && [ "$(tail -n 1 "$FIX/tsan/run.log")" = "PASS once_ahead" ] &&
     ! grep -q 'ThreadSanitizer' "$FIX/tsan/run.log"; then
    echo "ok:   t_once_ahead passes built with ThreadSanitizer, without a report"
  else
    echo "FAIL: t_once_ahead under ThreadSanitizer (exit $tc):"; tail -n 20 "$FIX/tsan/run.log" | sed 's/^/      /'; fail=1
  fi
fi
exit "$fail" ) >"$J/asan.out" 2>&1 && echo 0 >"$J/asan.rc.tmp" || echo $? >"$J/asan.rc.tmp"; mv "$J/asan.rc.tmp" "$J/asan.rc"; } &
{ ( fail=0  # job guards
GK=$FIX/guards; rm -rf "$GK"; mkdir -p "$GK"
ngk=0; bgk=""; kinds=""; nstart=0
for kind in $(python3 tests/pica/make-capture-guards.py list); do
  kinds="$kinds $kind"; nstart=$((nstart + 1)); [ $((nstart % 8)) -ne 0 ] || wait
  ( case $kind in shot-last) sarg=3;; shot-end) sarg=4;; shot-past) sarg=9;; *) sarg="";; esac
  want=$(python3 tests/pica/make-capture-guards.py "$GK/$kind" "$kind")
  case $want in "pica: END "*) wrc=0;; "pica: STOP "*) wrc=3;; *) wrc=2;; esac
  set +e
  if [ -n "$sarg" ]; then
    "$PR" replay "$GK/$kind" "$sarg" "$GK/$kind-top.png" "$GK/$kind-bottom.png" >"$GK/$kind.got" 2>&1; grc=$?
  else
    "$PR" replay "$GK/$kind" >"$GK/$kind.got" 2>&1; grc=$?
  fi
  set -e
  if [ "$grc" -eq "$wrc" ] && [ "$(tail -n 1 "$GK/$kind.got")" = "$want" ] &&
     { [ "$kind" != shot-last ] || { [ -s "$GK/$kind-top.png" ] && [ -s "$GK/$kind-bottom.png" ]; }; }; then
    : >"$GK/$kind.ok"
  else
    echo "      $kind: exit $grc, want $wrc, last line [$(tail -n 1 "$GK/$kind.got")], want [$want]" >"$GK/$kind.bad"
  fi ) &
done
wait
for kind in $kinds; do
  if [ -e "$GK/$kind.ok" ]; then
    ngk=$((ngk + 1))
  else
    bgk="$bgk $kind"; cat "$GK/$kind.bad" 2>/dev/null || echo "      $kind: no result"
  fi
done
if [ "$ngk" -eq 31 ]; then
  echo "ok:   pica-replay's guards: place() at both ends, transfer overlap, FBINFO fields, row bounds, screenshot frame (31 recordings)"
else
  echo "FAIL: pica-replay guard recordings ($ngk of 31):$bgk"; fail=1
fi
# The PNG reader compares all 32 bits of the Adler-32 (the existing damaged file flips its last
# byte, this one its first).
genfix "$GK/png-base.png" python3 tests/pica/make-png.py "$GK/png-base.png" 4 4 336699FF CC9966FF
python3 tests/pica/corrupt-png.py "$GK/png-base.png" "$GK/png-adler-high.png" adler-high
set +e
"$PR" compare tests/pica/golden/clear-4x4.png "$GK/png-adler-high.png" 0 >"$GK/png-adler-high.txt" 2>&1; ahc=$?
set -e
if [ "$ahc" -eq 2 ] && grep -qx "pica-replay: FAIL $GK/png-adler-high.png: the Adler-32 checksum is missing or does not match" "$GK/png-adler-high.txt"; then
  echo "ok:   pica-replay refuses a PNG whose Adler-32 differs in its high half only"
else
  echo "FAIL: pica-replay read a PNG with a damaged high half of the Adler-32 (exit $ahc)"; fail=1
fi
# The check for multi-file `tail -N` in the test scripts sees any two or more arguments of a
# `tail -N` (quoted or not) outside comments; its control lines must be seen, and the legal forms
# must not be.
exit "$fail" ) >"$J/guards.out" 2>&1 && echo 0 >"$J/guards.rc.tmp" || echo $? >"$J/guards.rc.tmp"; mv "$J/guards.rc.tmp" "$J/guards.rc"; } &
{ ( fail=0  # job tail-multi
t=tail
tail_multi() { grep -vE '^[[:space:]]*#' | sed -E 's/[0-9]*[<>]+&?[^ ]*//g' | grep -E 'tail -[0-9]+( +("[^"]*"|[^ "|;&<>()]+)){2,}'; }
tm_ok=1
for bad in "$t -2 \$a \$b" "$t -2 \"\$a\" \$b" "$t -2 \$a \"\$b\"" "$t -2 \"\$a\" \"\$b\"" "x; $t -3 a b; y"; do
  printf '%s\n' "$bad" | tail_multi >/dev/null || { tm_ok=0; echo "      not seen: $bad"; }
done
for good in "$t -2 \$a" "$t -n 2 \$a \$b" "x | $t -2" "$t -2 \"\$a\"; fail=1" "$t -2 \$a 2>&1" "# $t -2 a b"; do
  printf '%s\n' "$good" | tail_multi >/dev/null && { tm_ok=0; echo "      seen: $good"; }
done
if [ "$tm_ok" -eq 1 ] && ! cat tests/run.sh tests/lib.sh tests/*/run.sh | tail_multi >/dev/null; then
  echo "ok:   no line of tests/run.sh, tests/lib.sh or tests/*/run.sh has a multi-file 'tail -N' (quoted or not); the check sees both forms"
else
  echo "FAIL: a test script has a multi-file 'tail -N' (use tail -n N), or the check cannot see one"; fail=1
fi

exit "$fail" ) >"$J/tail-multi.out" 2>&1 && echo 0 >"$J/tail-multi.rc.tmp" || echo $? >"$J/tail-multi.rc.tmp"; mv "$J/tail-multi.rc.tmp" "$J/tail-multi.rc"; } &
wait
pj_join tests
pj_join clear
pj_join replays
pj_join texcopy-alpha
pj_join savestate
pj_join glfail
pj_join screens
pj_join crop-height
pj_join triangle
pj_join combiner
pj_join cull
pj_join textured
pj_join textured-tc
pj_join border
pj_join fragment
pj_join w-buffer
pj_join repeats
pj_join equation
pj_join fog
pj_join w-buffer-fog
pj_join orient
pj_join mask
pj_join changes
pj_join digest-direct
pj_join digest-single
pj_join glcompat
pj_join png-upscale
pj_join digest-es31
pj_join capture-check
pj_join names
pj_join png-crc
pj_join edge
pj_join tail-lint
pj_join asan
pj_join guards
pj_join tail-multi
area_done pica
