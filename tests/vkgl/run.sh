#!/bin/sh
# tests/vkgl: runtime/vkgl, the Vulkan renderer: its shaders (shader.h), and on lavapipe, Mesa's
# software Vulkan driver, the renderer's GL tests and pica-replay linked against it (vkgl.cmake).
# Run by tests/run.sh, or alone: sh tests/vkgl/run.sh
. "$(dirname "$0")/../lib.sh"

# tests/vkgl/t_<name>.cpp is built as $BUILD/vkgl/t_<name> where the NDK's glslang is there
# (runtime/vkgl/shader.cmake); it must exit 0 with the last line "PASS <name>" and no FAIL. It
# writes every module into the directory it is given, and spirv-val ($SPIRV_VAL, or on PATH)
# checks each for Vulkan 1.1.
if [ ! -x "$BUILD/vkgl/t_shader" ] &&
   ! grep -q 'vkgl_t_shader' "$BUILD/Makefile" "$BUILD/build.ninja" 2>/dev/null; then
  echo "skip vkgl: no NDK glslang (runtime/vkgl/shader.cmake), no shader targets built"
  area_done vkgl
  exit 0
fi

val=${SPIRV_VAL:-$(command -v spirv-val || true)}
for src in tests/vkgl/t_*.cpp; do
  tname=$(basename "$src" .cpp); short=${tname#t_}
  spv=$FIX/vkgl/$short; rm -rf "$spv"; mkdir -p "$spv"
  set +e
  out=$("$BUILD/vkgl/$tname" "$spv" 2>&1); prc=$?
  set -e
  if [ "$prc" -eq 0 ] && [ "$(printf '%s\n' "$out" | tail -n 1)" = "PASS $short" ] &&
     ! printf '%s\n' "$out" | grep -q 'FAIL'; then
    echo "ok:   vkgl test $short"
  else
    echo "FAIL: vkgl test $short (exit $prc):"; printf '%s\n' "$out" | tail -8 | sed 's/^/      /'; fail=1
  fi
  if [ -z "$val" ]; then
    echo "skip vkgl test $short: spirv-val not found (SPIRV_VAL or PATH), modules not validated"
    continue
  fi
  n=0; bad=0
  for m in "$spv"/*.spv; do
    [ -e "$m" ] || continue
    n=$((n + 1))
    if ! why=$("$val" --target-env vulkan1.1 "$m" 2>&1); then
      bad=$((bad + 1))
      [ "$bad" -gt 3 ] || { echo "FAIL: spirv-val $m:"; echo "$why" | sed 's/^/      /'; }
    fi
  done
  if [ "$n" -gt 0 ] && [ "$bad" -eq 0 ]; then
    echo "ok:   spirv-val: the $n modules of vkgl test $short are valid for Vulkan 1.1"
  else
    echo "FAIL: spirv-val: $bad of $n modules of vkgl test $short are not valid"; fail=1
  fi
done

# Every tests/pica/g_*.cpp (and tests/app/g_blit.cpp) again as $BUILD/pica-vk/g_*, pica_gl on vkgl,
# and pica-replay-vk, whose lines and images over the synthetic recordings of
# tests/pica/make-capture.py equal pica-replay's on llvmpipe's GL. No test is left out.
if [ ! -x "$BUILD/pica-replay-vk" ] &&
   ! grep -q 'pica-replay-vk' "$BUILD/Makefile" "$BUILD/build.ninja" 2>/dev/null; then
  echo "skip vkgl GL tests: no Vulkan targets built (runtime/vkgl/vkgl.cmake)"
  area_done vkgl
  exit 0
fi
export VKGL_DEVICE=llvmpipe
out=$("$BUILD/pica-vk/g_guards" 2>&1) || true
if printf '%s\n' "$out" | grep -q '^vkgl: eglInitialize:'; then
  echo "skip vkgl GL tests: no lavapipe Vulkan device ($(printf '%s\n' "$out" | grep -m 1 '^vkgl:'))"
  area_done vkgl
  exit 0
fi

W=$FIX/vkgl/gl; rm -rf "$W"; mkdir -p "$W"
for src in tests/pica/g_*.cpp tests/app/g_blit.cpp tests/vkgl/g_*.cpp; do basename "$src" .cpp; done >"$W/names"
# Each in a directory of its own: g_once writes g_once.state where it runs, and tests/pica runs the
# same program on GL at the same time from the repository's root.
# shellcheck disable=SC2016
xargs -P "$(sh tools/jobs.sh)" -I{} sh -c 'mkdir "$2/$3.dir" && cd "$2/$3.dir" || exit 1
  "$1/pica-vk/$3" >"$2/$3.out" 2>&1; echo $? >"$2/$3.rc"' \
  sh "$(cd "$BUILD" && pwd)" "$(cd "$W" && pwd)" {} <"$W/names"
nvk=0
while read -r tname; do
  short=${tname#g_}; nvk=$((nvk + 1))
  prc=$(cat "$W/$tname.rc" 2>/dev/null || echo none)
  if [ "$prc" = 0 ] && [ "$(tail -n 1 "$W/$tname.out")" = "PASS $short" ] &&
     ! grep -q 'FAIL' "$W/$tname.out"; then
    echo "ok:   pica test $short on Vulkan"
  else
    echo "FAIL: pica test $short on Vulkan (exit $prc):"; tail -5 "$W/$tname.out" | sed 's/^/      /'; fail=1
  fi
done <"$W/names"
[ "$nvk" -gt 1 ] || { echo "FAIL: no GL test ran on Vulkan"; fail=1; }

# One recording of each kind, replayed by both: the same lines (screen and memory checksums, the
# exit status) but the renderer's name, and the same screen images.
both() { # both <dir> <tag> <pica-replay arguments...>
  d=$1; tag=$2; shift 2
  for r in gl vk; do
    bin="$BUILD/pica-replay"; [ $r = gl ] || bin="$BUILD/pica-replay-vk"
    rc=0; LIBGL_ALWAYS_SOFTWARE=1 "$bin" "$@" >"$d/$tag-$r.all" 2>&1 || rc=$?
    grep -v 'GL_RENDERER' "$d/$tag-$r.all" >"$d/$tag-$r.got" || true
    echo "exit $rc" >>"$d/$tag-$r.got"
    for s in top bottom; do
      [ ! -f "$d/$s.png" ] || mv "$d/$s.png" "$d/$tag-$r-$s.png"
    done
  done
  cmp -s "$d/$tag-gl.got" "$d/$tag-vk.got" || return 1
  for s in top bottom; do
    [ ! -f "$d/$tag-gl-$s.png" ] || cmp -s "$d/$tag-gl-$s.png" "$d/$tag-vk-$s.png" || return 1
  done
}
# Three recordings are not bit for bit the same, by rounding the two drivers may each do: their depth
# word differs by 1 in 2^24 (0.1 lands halfway between two D24 values), and fog, read at that depth,
# by 1 in 255 in places (measured on lavapipe and llvmpipe, Mesa 26). For these alone the checksums
# are left out and the screens compared within 1 per channel.
rounds() { # rounds <dir> <kind>
  case $2 in fragment|fog|w-buffer-fog) ;; *) return 1 ;; esac
  both "$1" near replay "$1" 3 "$1/top.png" "$1/bottom.png" && return 0
  for r in gl vk; do grep -v 'crc32' "$1/near-$r.got" >"$1/near-$r.rest" || true; done
  cmp -s "$1/near-gl.rest" "$1/near-vk.rest" || return 1
  for s in top bottom; do
    "$BUILD/pica-replay" compare "$1/near-gl-$s.png" "$1/near-vk-$s.png" 1 >/dev/null 2>&1 || return 1
  done
}
kinds=$(python3 tests/pica/make-capture.py x list 2>&1 | sed -n 's/.*{\(.*\)}.*/\1/p' | tr ',' ' ')
nkind=0
for kind in $kinds; do
  d=$W/rec-$kind; nkind=$((nkind + 1))
  genfix "$d" python3 tests/pica/make-capture.py "$d" "$kind" >"$W/rec-$kind.want"
  if both "$d" digest digest "$d" && both "$d" replay replay "$d" 3 "$d/top.png" "$d/bottom.png"; then
    echo "ok:   pica-replay-vk equals pica-replay on the $kind recording"
  elif rounds "$d" "$kind"; then
    echo "ok:   pica-replay-vk is within 1 of pica-replay on the $kind recording (rounding)"
  else
    echo "FAIL: pica-replay-vk differs from pica-replay on the $kind recording:"
    for t in digest replay; do diff "$d/$t-gl.got" "$d/$t-vk.got" 2>/dev/null | head -4 | sed 's/^/      /'; done
    fail=1
  fi
done
[ "$nkind" -gt 0 ] || { echo "FAIL: no recording kind found (tests/pica/make-capture.py)"; fail=1; }

area_done vkgl
