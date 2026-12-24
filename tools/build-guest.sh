#!/bin/sh
# Build the 32-bit guest process (runtime/guest + runtime/hle) with the NDK.
# Usage: sh tools/build-guest.sh [out-dir]      default out-dir: build/guest
# Prints "GUEST BUILD: PASS" and the path, or fails. ANDROID_NDK overrides the NDK location.
#
# The three link facts that are load-bearing:
#   -static                 the device has no 32-bit libraries at all
#   androideabi34           a static executable for an older API level aborts at start
#   --image-base=0x60000000 the loader must sit above 0x40000000, outside the guest range
set -eu
cd "$(dirname "$0")/.."
OUT=${1:-build/guest}
NDK=${ANDROID_NDK:-$HOME/Tools/android-sdk/ndk/27.2.12479018}
CXX=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/armv7a-linux-androideabi34-clang++
[ -x "$CXX" ] || { echo "GUEST BUILD: FAIL - no NDK compiler at $CXX"; exit 2; }
mkdir -p "$OUT"
"$CXX" -std=c++20 -O2 -g -marm -fno-exceptions -fno-rtti -Wall -Wextra -Werror \
  -Wno-c99-designator \
  -static -Wl,--image-base=0x60000000 \
  -o "$OUT/guest" \
  runtime/guest/main.cpp runtime/guest/loader.cpp runtime/guest/patch.cpp \
  runtime/guest/trap.cpp runtime/guest/title.cpp runtime/guest/entry.s \
  runtime/hle/svc.cpp runtime/hle/handles.cpp runtime/hle/svc_memory.cpp \
  runtime/hle/svc_reslimit.cpp runtime/hle/svc_sync.cpp runtime/hle/svc_handles.cpp \
  runtime/hle/threads.cpp runtime/hle/ipc_gsp.cpp runtime/hle/svc_ipc.cpp \
  runtime/hle/ipc_srv.cpp runtime/hle/ipc_apt.cpp runtime/hle/ipc_fs.cpp \
  runtime/hle/ipc_dsp.cpp runtime/hle/ipc_cfg.cpp runtime/hle/ipc_hid.cpp \
  runtime/hle/ipc_ndm.cpp runtime/hle/ipc_nfc.cpp runtime/hle/ipc_y2r.cpp runtime/hle/state.cpp \
  runtime/hle/state_memory.cpp runtime/hle/capture.cpp \
  runtime/hle/capture_shape.cpp
echo "GUEST BUILD: PASS $OUT/guest"
