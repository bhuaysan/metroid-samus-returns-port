#!/bin/sh
# tests/vkgl: runtime/vkgl, the Vulkan renderer's parts that need no GPU: the shaders
# (shader.h). Run by tests/run.sh, or alone: sh tests/vkgl/run.sh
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

area_done vkgl
