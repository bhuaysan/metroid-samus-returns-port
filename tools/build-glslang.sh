#!/bin/sh
# Build glslang for the device from the NDK's shaderc: <out-dir>/libglslang.a (docs/vulkan.md),
# the same sources runtime/vkgl/shader.cmake builds for the host. Nothing of it is copied into
# the repository.
# Usage: sh tools/build-glslang.sh <out-dir>      ANDROID_NDK overrides the NDK location.
# Prints "GLSLANG BUILD: PASS <out-dir>/libglslang.a", or fails.
#
# What links runtime/vkgl/shader.cpp with it takes, on the NDK's aarch64 clang++:
#   -isystem "$NDK/sources/third_party/shaderc/third_party/glslang" \
#   runtime/vkgl/shader.cpp "<out-dir>/libglslang.a"
#
# An object newer than its source is kept, as long as the compiler and the flags are the same; the
# compiles run in parallel (tools/jobs.sh, MSR_JOBS).
set -eu
cd "$(dirname "$0")/.."
ROOT=$(pwd)
[ $# -eq 1 ] || { echo "usage: sh tools/build-glslang.sh <out-dir>" >&2; exit 2; }
mkdir -p "$1"
OUT=$(cd "$1" && pwd)
NDK=${ANDROID_NDK:-$HOME/Tools/android-sdk/ndk/27.2.12479018}
BIN=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin
CXX=$BIN/aarch64-linux-android34-clang++
SRC=$NDK/sources/third_party/shaderc/third_party/glslang
[ -x "$CXX" ] || { echo "GLSLANG BUILD: FAIL - no NDK compiler at $CXX"; exit 2; }
[ -f "$SRC/glslang/Public/ShaderLang.h" ] || { echo "GLSLANG BUILD: FAIL - no glslang at $SRC"; exit 2; }

FLAGS="-std=c++17 -O2 -w -fPIC -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections \
-DGLSLANG_OSINCLUDE_UNIX"
stamp="$CXX $FLAGS $SRC"
if [ ! -f "$OUT/stamp" ] || [ "$(cat "$OUT/stamp")" != "$stamp" ]; then
  rm -rf "$OUT/obj" "$OUT/libglslang.a"
  printf '%s\n' "$stamp" >"$OUT/stamp"
fi
mkdir -p "$OUT/obj" "$OUT/include/glslang"
if [ ! -f "$OUT/include/glslang/build_info.h" ] ||
   [ "$SRC/CHANGES.md" -nt "$OUT/include/glslang/build_info.h" ]; then
  python3 -I -W ignore::DeprecationWarning "$SRC/build_info.py" "$SRC" -i "$SRC/build_info.h.tmpl" \
    -o "$OUT/include/glslang/build_info.h"
fi

# Keep archive members in byte order within each source glob, independent of the
# build host's locale. Their order affects the final layout of libmsr.so.
export LC_ALL=C
set --
todo="$OUT/todo"
: >"$todo"
for f in "$SRC"/glslang/GenericCodeGen/*.cpp "$SRC"/glslang/MachineIndependent/*.cpp \
         "$SRC"/glslang/MachineIndependent/preprocessor/*.cpp \
         "$SRC"/glslang/OSDependent/Unix/ossource.cpp "$SRC"/OGLCompilersDLL/InitializeDll.cpp \
         "$SRC"/SPIRV/GlslangToSpv.cpp "$SRC"/SPIRV/InReadableOrder.cpp "$SRC"/SPIRV/Logger.cpp \
         "$SRC"/SPIRV/SpvBuilder.cpp "$SRC"/SPIRV/SpvPostProcess.cpp "$SRC"/SPIRV/doc.cpp \
         "$SRC"/SPIRV/disassemble.cpp; do
  [ -f "$f" ] || { echo "GLSLANG BUILD: FAIL - no source $f"; exit 1; }
  o=$OUT/obj/$(basename "$f" .cpp).o
  set -- "$@" "$o"
  [ -f "$o" ] && [ "$o" -nt "$f" ] || printf '%s\0%s\0' "$o" "$f" >>"$todo"
done
if [ -s "$todo" ]; then
  # An object is complete or absent: written beside and renamed.
  # shellcheck disable=SC2016
  xargs -0 -n 2 -P "$(sh "$ROOT/tools/jobs.sh")" sh -c '
    "$0" $1 -I "$2" -I "$3" -c -o "$4.part" "$5" && mv "$4.part" "$4"
  ' "$CXX" "$FLAGS" "$SRC" "$OUT/include" <"$todo" ||
    { echo "GLSLANG BUILD: FAIL - a source does not compile"; exit 1; }
fi
# An earlier build may have cached the same objects in a different order.
# Replacing members in place would keep that order. Reuse the objects instead.
lib=$OUT/libglslang.a
members=$(printf '%s\n' "$@" | sed 's|.*/||')
if [ -s "$todo" ] || [ ! -f "$lib" ] ||
   [ "$("$BIN/llvm-ar" t "$lib")" != "$members" ]; then
  rm -f "$lib"
  "$BIN/llvm-ar" rcs "$lib" "$@"
fi
rm -f "$todo"
echo "GLSLANG BUILD: PASS $OUT/libglslang.a"
