#!/bin/sh
# msr-linux and msr-import for the RG DS Plus under BananaOS: cross-built for aarch64 glibc in an
# arm64 Debian 12 container, libstdc++ and libgcc linked in, so the programs need only the
# device's libEGL, libGLESv2, libdrm and libgbm (Mesa) and libasound (alsa-lib). The guest is not
# built here: it is the NDK build, build/guest/guest, unchanged.
# ASSUMPTION: Debian 12's glibc is 2.36 and the RG DS Plus's BananaOS 0.5.0 has glibc 2.41, so
# binaries linked against 2.36 load there; flips if the device's glibc is older than Debian 12's
# or a program built this way fails to load on the device.
#
# Usage (from the repository root):
#   sh tools/linux/build.sh [out-dir]        build <out-dir>/msr-linux and msr-import
#                                            (default build/linux-arm64)
#   sh tools/linux/build.sh --image          make the container image (once; needs the network)
#   sh tools/linux/build.sh --check          exit 3 when the image is missing (the gate's skip)
# The image is localhost/msr-linux-arm64:12 (tools/linux/Containerfile); podman runs the arm64
# container through the host's qemu-aarch64 binfmt.
# MSR_LINUX_IMAGE names another image; MSR_JOBS sets the compile jobs (default: tools/jobs.sh, at most 4).
set -eu
IMAGE=${MSR_LINUX_IMAGE:-localhost/msr-linux-arm64:12}
here=$(cd "$(dirname "$0")/../.." && pwd)
command -v podman >/dev/null 2>&1 || { echo "build-linux: no podman" >&2; exit 3; }
case "${1:-}" in
  --image)
    exec podman build --arch arm64 -t "$IMAGE" -f "$here/tools/linux/Containerfile" "$here/tools/linux" ;;
  --check)
    podman image exists "$IMAGE" || { echo "build-linux: no image $IMAGE" >&2; exit 3; }
    exit 0 ;;
esac
podman image exists "$IMAGE" || { echo "build-linux: no image $IMAGE (sh tools/linux/build.sh --image)" >&2; exit 3; }
out=${1:-build/linux-arm64}
case "$out" in
  /*) outdir=$out ;;
  *) outdir="$here/$out" ;;
esac
mkdir -p "$outdir"
jobs=${MSR_JOBS:-$(sh "$here/tools/jobs.sh")}
case "$jobs" in ''|*[!0-9]*|0) jobs=1 ;; esac
[ "$jobs" -le 4 ] || jobs=4
# The sources the APK's library has (app/build.sh) without Android's: the core, runtime/pica and
# its replay library without its two programs, runtime/guest/title.cpp, and the Linux glue in
# place of app_android.cpp, audio.cpp (audio_alsa.cpp in its place), input.cpp (evdev.cpp in its
# place, the portable input_core.cpp kept), motion.cpp, import.cpp and shaders.cpp (its JNI; the
# links themselves, shader_link.cpp, are built, with prelink.cpp and prelink_run.cpp in place of
# the JNI).
# MSR_PLAYER_MODE: msr-linux is the device's release build, so it is built in the player's mode
# (app.cpp): a renderer's draw STOP leaves that draw out, tells it once per kind (log line, a log
# in <files>/logs, a line over the game) and the game plays on. A guest STOP still ends the run.
# The host tools keep the hard STOP.
# shellcheck disable=SC2016
podman run --rm --arch arm64 --security-opt label=disable -e MSR_JOBS="$jobs" \
  -v "$here:/src:ro" -v "$outdir:/out" \
  -w /src "$IMAGE" sh -c '
set -eu
jobs=${MSR_JOBS:-1}
PICA=$(ls runtime/pica/*.cpp runtime/pica/replay/*.cpp | grep -v -e "/replay/main.cpp$" -e "/replay/live.cpp$")
mkdir -p /tmp/o
pids=""
n=0
st=0
for f in app/jni/app.cpp app/jni/motion_core.cpp app/jni/input_core.cpp app/linux/evdev.cpp app/linux/main.cpp app/linux/kms.cpp app/linux/platform_linux.cpp \
         app/linux/drm_ops.cpp app/linux/cli.cpp app/linux/standins.cpp app/linux/audio_alsa.cpp \
         app/linux/alsa_ops.cpp app/linux/text.cpp app/linux/message.cpp app/linux/message_show.cpp \
         app/jni/shader_link.cpp app/linux/prelink.cpp app/linux/prelink_run.cpp \
         runtime/guest/title.cpp $PICA; do
  o=/tmp/o/$(echo "$f" | tr / _).o
  g++ -std=c++20 -O2 -Wall -Wextra -Werror -Wno-format-truncation -fno-exceptions -fno-rtti \
    -I app/jni -I app/linux -I runtime/pica -I runtime/pica/replay -I runtime/guest \
    -I /usr/include/libdrm \
    -DMSR_PLAYER_MODE=1 -c "$f" -o "$o" &
  pids="$pids $!"
  n=$((n + 1))
  if [ "$n" -ge "$jobs" ]; then
    for p in $pids; do wait "$p" || st=1; done
    pids=""
    n=0
  fi
done
for p in $pids; do wait "$p" || st=1; done
[ "$st" -eq 0 ]
g++ -o /out/msr-linux /tmp/o/*.o -static-libstdc++ -static-libgcc -Wl,--no-undefined \
  -lEGL -lGLESv2 -lgbm -ldrm -lasound -lpthread -lm
# The program'"'"'s mode, by the line only that mode'"'"'s code logs at a run'"'"'s start (app.cpp).
grep -q "player mode: a draw the renderer cannot make is left out" /out/msr-linux ||
  { echo "build-linux: msr-linux is not the player'"'"'s mode" >&2; exit 1; }
# msr-import, the helper of the BananaOS launcher (app/linux/import_cache.h): romcore without
# the main of romtool, as the APK has it.
mkdir -p /tmp/i
pids=""
n=0
st=0
for f in app/linux/import_main.cpp app/linux/import_cache.cpp romtool/src/romtool.cpp; do
  g++ -std=c++20 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti -DROMTOOL_NO_MAIN \
    -I app/linux -I romtool/src -c "$f" -o /tmp/i/$(basename "$f").o &
  pids="$pids $!"
  n=$((n + 1))
  if [ "$n" -ge "$jobs" ]; then
    for p in $pids; do wait "$p" || st=1; done
    pids=""
    n=0
  fi
done
for p in $pids; do wait "$p" || st=1; done
[ "$st" -eq 0 ]
g++ -o /out/msr-import /tmp/i/*.o -static-libstdc++ -static-libgcc -Wl,--no-undefined -lpthread
/out/msr-import 2>&1 | head -n 1
# It loads and runs on arm64 glibc: its usage, and its named refusal of a device without KMS.
/out/msr-linux --help | head -n 1
/out/msr-linux --files /tmp --image c --romfs /r:0:1 --card /dev/null 2>&1 | head -n 1
'
echo "build-linux: $out/msr-linux $out/msr-import"
