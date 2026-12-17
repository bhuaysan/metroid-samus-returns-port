#!/bin/sh
# tests/pica: the PICA200 command processor (runtime/pica) on command lists we wrote by hand.
# Run by tests/run.sh, or alone: sh tests/pica/run.sh
. "$(dirname "$0")/../lib.sh"

# Each test, tests/pica/t_<name>.cpp and tests/pica/g_<name>.cpp, is built by CMake as
# $BUILD/pica/<name>; it must exit 0 with the last line "PASS <name>" and no FAIL. The g_ tests
# use a headless GL context; all run on Mesa's software renderer. No program at all is a failure.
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
    echo "FAIL: pica test $short (exit $prc):"
    printf '%s\n' "$out" | tail -n 5 | sed 's/^/      /'
    fail=1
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
    echo "FAIL: pica test $short on OpenGL ES 3.1 (exit $prc):"
    printf '%s\n' "$out" | tail -n 5 | sed 's/^/      /'
    fail=1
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

# The PNG reader refuses a wrong chunk CRC (each critical chunk) and a wrong Adler-32, including
# a difference in its high half, by name. The damaged files come from tests/pica/corrupt-png.py.
genfix "$FIX/png-base.png" python3 tests/pica/make-png.py "$FIX/png-base.png" 4 4 336699FF CC9966FF
nbad=0; bbad=""
for kind in crc-ihdr crc-idat crc-iend adler adler-high; do
  genfix "$FIX/png-$kind.png" python3 tests/pica/corrupt-png.py "$FIX/png-base.png" "$FIX/png-$kind.png" "$kind"
  case $kind in
    adler|adler-high) wantmsg='the Adler-32 checksum is missing or does not match' ;;
    *) wantmsg="a chunk's CRC does not match" ;;
  esac
  set +e
  "$PR" compare tests/pica/golden/clear-4x4.png "$FIX/png-$kind.png" 0 >"$FIX/png-$kind.txt" 2>&1; pk=$?
  set -e
  if [ "$pk" -eq 2 ] && grep -qx "pica-replay: FAIL $FIX/png-$kind.png: $wantmsg" "$FIX/png-$kind.txt"; then
    nbad=$((nbad + 1))
  else
    bbad="$bbad $kind"
  fi
done
if [ "$nbad" -eq 5 ]; then
  echo "ok:   pica-replay refuses a wrong chunk CRC (three chunks) and a wrong Adler-32 (both halves) by name"
else
  echo "FAIL: pica-replay read a PNG with a damaged checksum:$bbad"; fail=1
fi

# The subcommands whose tickets have not landed yet stop by name.
nstop=0; bstop=""
for sub in replay frames digest; do
  set +e
  out=$("$PR" "$sub" 2>&1); src=$?
  set -e
  if [ "$src" -eq 3 ] && printf '%s\n' "$out" | tail -n 1 | grep -qx "pica-replay: STOP $sub is not implemented"; then
    nstop=$((nstop + 1))
  else
    bstop="$bstop $sub"
  fi
done
if [ "$nstop" -eq 3 ]; then
  echo "ok:   pica-replay stops by name on the subcommands not yet imported"
else
  echo "FAIL: pica-replay unimplemented subcommands:$bstop"; fail=1
fi

# The four 3.2 calls are made only through glcompat (the extensions' on 3.1). pipeline.cpp's
# glCopyImageSubData call is in the unknown-alpha path, which no draw reaches (combiner_config()
# always leaves unknown_alpha and unknown_rgb false), so no test could tell its revert; this
# source check does.
direct=$(grep -nE '\bgl(CopyImageSubData|Enablei|Disablei|ColorMaski|IsEnabledi)\b' runtime/pica/replay/*.cpp |
         grep -v '^runtime/pica/replay/glcompat.cpp:' || true)
if [ -z "$direct" ] && grep -q 'glcompat::copy_image_sub_data' runtime/pica/replay/pipeline.cpp; then
  echo "ok:   runtime/pica/replay makes glCopyImageSubData, glEnablei, glDisablei and glColorMaski only through glcompat"
else
  echo "FAIL: a 3.2 call outside glcompat (OpenGL ES 3.1 has the extensions' only):"
  echo "$direct" | sed 's/^/      /'
  fail=1
fi

# png-upscale.py checks the integer nearest-neighbour rule of the load into a scaled buffer
# (runtime/pica/replay/targets.cpp, upscale()): pixel (X, Y) of a W x H image is pixel
# (floor((X + 0.5) w / W), floor((Y + 0.5) h / H)) of the w x h source. Both fixtures are
# synthetic PNGs written here.
genfix "$FIX/upscale-small.png" python3 tests/pica/make-png.py "$FIX/upscale-small.png" 2 2 112233FF 445566FF --pixel 0 1 AABBCCDD
genfix "$FIX/upscale-big.png" python3 - "$FIX/upscale-big.png" <<'PY'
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
PY
set +e
python3 tests/pica/png-upscale.py "$FIX/upscale-small.png" "$FIX/upscale-big.png" >"$FIX/upscale-same.txt" 2>&1; ups=$?
python3 tests/pica/png-upscale.py "$FIX/upscale-small.png" "$FIX/png-base.png" >"$FIX/upscale-bad.txt" 2>&1; upb=$?
set -e
if [ "$ups" -eq 0 ] && grep -qx 'png-upscale: SAME 4x4 from 2x2' "$FIX/upscale-same.txt" &&
   [ "$upb" -eq 1 ] && grep -q '^png-upscale: DIFFER ' "$FIX/upscale-bad.txt"; then
  echo "ok:   png-upscale.py accepts the nearest upscale and names a pixel that differs"
else
  echo "FAIL: png-upscale.py (same exit $ups, differ exit $upb):"
  cat "$FIX/upscale-same.txt" "$FIX/upscale-bad.txt" | sed 's/^/      /'; fail=1
fi

# tests/pica/glfail-shim.c is an LD_PRELOAD that leaves GL_INVALID_ENUM (0x0500) pending after
# the Nth glBindFramebuffer(GL_FRAMEBUFFER, ...), without a hook in the code under test.
SHIMDIR=$(mktemp -d /tmp/glfail.XXXXXX)
if cc -shared -fPIC -o "$SHIMDIR/glfail-shim.so" tests/pica/glfail-shim.c -ldl; then
  rm -f "$FIX/replay-glfail.png"
  set +e
  GLFAIL_NTH=1 LD_PRELOAD="$SHIMDIR/glfail-shim.so" LIBGL_ALWAYS_SOFTWARE=1 \
    "$PR" clear "$FIX/replay-glfail.png" 4 4 336699FF CC9966FF >"$FIX/replay-glfail.txt" 2>&1; grc=$?
  set -e
  if [ "$grc" -eq 2 ] &&
     [ "$(tail -n 1 "$FIX/replay-glfail.txt")" = "pica-replay: FAIL $FIX/replay-glfail.png: a GL call failed" ]; then
    echo "ok:   glfail-shim leaves a GL error pending and pica-replay clear fails by name"
  else
    echo "FAIL: glfail-shim / pica-replay clear GL failure (exit $grc):"
    sed 's/^/      /' "$FIX/replay-glfail.txt"; fail=1
  fi
else
  echo "FAIL: cannot build tests/pica/glfail-shim.c"; fail=1
fi
rm -rf "$SHIMDIR"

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

area_done pica
