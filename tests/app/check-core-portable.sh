#!/bin/sh
# The app's core without Android: app/jni/shader_link.cpp is compiled for the host with only
# the include paths the core needs (app/jni, runtime/pica, its replay, runtime/guest, romtool/src)
# and none of Android's or tests/app/fake's, and the headers it pulls in are listed: the check fails when
# the core does not compile so, or when any header it includes is an Android one (a path through
# android/ or aaudio/, a jni.h, a native window header) - also one that a later include path or a
# directory beside the source would have found. What the core needs of Android it asks through
# app_log.h, which the platform implements.
# Usage: sh tests/app/check-core-portable.sh <scratch dir> [<core source>]
#   Prints "CORE PORTABLE CHECK: PASS <n> headers" or "CORE PORTABLE CHECK: FAIL <why>".
set -eu
cd "$(dirname "$0")/../.."
OUT=${1:?usage: check-core-portable.sh <scratch dir> [<core source>]}
SRC=${2:-app/jni/shader_link.cpp}
CXX=${CXX:-c++}
mkdir -p "$OUT"
FLAGS="-std=c++20 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -DROMTOOL_NO_MAIN \
-I app/jni -I runtime/pica -I runtime/pica/replay -I runtime/guest -I romtool/src"

# shellcheck disable=SC2086
if ! $CXX $FLAGS -M -MT core "$SRC" >"$OUT/core.d" 2>"$OUT/core-deps.txt"; then
  echo "CORE PORTABLE CHECK: FAIL a header of $SRC is not found without Android's include paths:"
  sed 's/^/  /' "$OUT/core-deps.txt" | head -n 5
  exit 1
fi
tr ' \\' '\n\n' <"$OUT/core.d" | grep -v -e '^$' -e '^core:$' >"$OUT/core-headers.txt"
bad=$(grep -E '(^|/)(android|aaudio)/|(^|/)jni\.h$|native_window' "$OUT/core-headers.txt" || true)
if [ -n "$bad" ]; then
  echo "CORE PORTABLE CHECK: FAIL $SRC includes an Android header:"
  echo "$bad" | sed 's/^/  /'
  exit 1
fi
# shellcheck disable=SC2086
if ! $CXX $FLAGS -fsyntax-only "$SRC" 2>"$OUT/core-compile.txt"; then
  echo "CORE PORTABLE CHECK: FAIL $SRC does not compile without Android:"
  sed 's/^/  /' "$OUT/core-compile.txt" | head -n 8
  exit 1
fi
echo "CORE PORTABLE CHECK: PASS $(($(wc -l <"$OUT/core-headers.txt") - 1)) headers"
