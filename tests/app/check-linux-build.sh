#!/bin/sh
# tools/linux/build.sh with a stand-in podman: no image is made, pulled or run here. It checks
# --check without the image, --image's container build call, a build's names, out directory and
# player's mode, the source lists of msr-linux and msr-import (every app/linux/*.cpp is listed,
# unless named in HOST_ONLY below), and that no name of the other project remains in the imported
# files.
# Usage: sh tests/app/check-linux-build.sh <scratch dir>
. "$(dirname "$0")/../lib.sh"
T=${1:?usage: check-linux-build.sh <scratch dir>}
rm -rf "$T"; mkdir -p "$T/bin"; T=$(cd "$T" && pwd)
ROOT=$PWD
fail=0
verdict=0
trap 'rc=$?; if [ "$rc" -ne 0 ] && [ "$verdict" -eq 0 ]; then echo "FAIL: $0 stopped with exit $rc before its verdict"; fi' EXIT
ok() { echo "ok:   $1"; }
no() { echo "FAIL: $1"; fail=1; }

# The stand-in records the image names asked for, the container build's arguments and a run's
# arguments, and writes the last argument (the inner script) to a file.
cat >"$T/bin/podman" <<'STUB'
#!/bin/sh
case "${1:-}" in
  image)
    [ "${2:-}" = exists ] || exit 2
    printf '%s\n' "${3:-}" >>"${PODMAN_IMAGES:?}"
    [ "${PODMAN_HAS_IMAGE:-0}" = 1 ] && exit 0
    exit 1 ;;
  build)
    printf '%s\n' "$@" >"${PODMAN_BUILD_ARGS:?}"
    exit 0 ;;
  run)
    last=
    n=0
    for a in "$@"; do last=$a; n=$((n + 1)); done
    i=0
    for a in "$@"; do
      i=$((i + 1))
      [ "$i" -eq "$n" ] && break
      printf '%s\n' "$a"
    done >"${PODMAN_RUN_ARGS:?}"
    printf '%s' "$last" >"${PODMAN_SCRIPT:?}"
    exit 0 ;;
  *) exit 2 ;;
esac
STUB
chmod +x "$T/bin/podman"

images=$T/images
rargs=$T/run-args
script=$T/inner-script
bargs=$T/build-args
BUILD_SH=$ROOT/tools/linux/build.sh
IMAGE=localhost/msr-linux-arm64:12

# --check without the image: exit 3 and the default image named.
: >"$images"
set +e
out=$(PODMAN_IMAGES="$images" PODMAN_HAS_IMAGE=0 PATH="$T/bin:$PATH" \
      sh "$BUILD_SH" --check 2>&1); rc=$?
set -e
if [ "$rc" -eq 3 ] && printf '%s\n' "$out" | grep -qF "no image $IMAGE" &&
   grep -qxF "$IMAGE" "$images"; then
  ok "--check exits 3 without the image and names $IMAGE"
else
  no "--check without the image: rc $rc out [$out] images [$(tr '\n' '|' <"$images")]"
fi

# MSR_LINUX_IMAGE names another image in --check too.
: >"$images"
set +e
out=$(MSR_LINUX_IMAGE=localhost/msr-other:1 PODMAN_IMAGES="$images" PODMAN_HAS_IMAGE=0 \
      PATH="$T/bin:$PATH" sh "$BUILD_SH" --check 2>&1); rc=$?
set -e
if [ "$rc" -eq 3 ] && printf '%s\n' "$out" | grep -qF "no image localhost/msr-other:1" &&
   grep -qxF localhost/msr-other:1 "$images"; then
  ok "MSR_LINUX_IMAGE names the image --check looks for"
else
  no "MSR_LINUX_IMAGE: rc $rc out [$out] images [$(tr '\n' '|' <"$images")]"
fi

# --image makes the image through podman build with the Containerfile.
: >"$bargs"; : >"$images"
set +e
out=$(PODMAN_IMAGES="$images" PODMAN_BUILD_ARGS="$bargs" PATH="$T/bin:$PATH" \
      sh "$BUILD_SH" --image 2>&1); rc=$?
set -e
bad=""
for want in build --arch arm64 -t "$IMAGE" -f "$ROOT/tools/linux/Containerfile" \
            "$ROOT/tools/linux"; do
  grep -qxF -- "$want" "$bargs" || bad="$bad [$want]"
done
if [ "$rc" -eq 0 ] && [ -z "$bad" ]; then
  ok "--image runs podman build on the Containerfile with the image's name"
else
  no "--image: rc $rc missing$bad out [$out]"
fi

# A build with the image present passes this port's names, the out directory, MSR_JOBS and the
# player's mode, and names every source of the two programs.
rm -rf "$T/out"
: >"$images"; : >"$rargs"; : >"$script"
set +e
out=$(PODMAN_IMAGES="$images" PODMAN_RUN_ARGS="$rargs" PODMAN_SCRIPT="$script" \
      PODMAN_HAS_IMAGE=1 MSR_JOBS=2 PATH="$T/bin:$PATH" \
      sh "$BUILD_SH" "$T/out" 2>&1); rc=$?
set -e
bad=""
[ "$rc" -eq 0 ] || bad="$bad [exit $rc]"
[ -d "$T/out" ] || bad="$bad [no out directory]"
printf '%s\n' "$out" | grep -qxF "build-linux: $T/out/msr-linux $T/out/msr-import" ||
  bad="$bad [no build line]"
grep -qxF "$IMAGE" "$images" || bad="$bad [image not checked]"
for want in --rm --arch arm64 --security-opt label=disable -e MSR_JOBS=2 \
            -v "$ROOT:/src:ro" -v "$T/out:/out" -w /src "$IMAGE" sh -c; do
  grep -qxF -- "$want" "$rargs" || bad="$bad [podman arg $want]"
done
if [ "$rc" -eq 0 ] && [ -z "$bad" ]; then
  ok "a build passes $IMAGE, the out directory, MSR_JOBS and the mount"
else
  no "a build: $bad out [$out]"
fi

# The inner script's source lists, player's mode check and the two programs' names.
bad=""
for want in \
  app/jni/app.cpp app/jni/motion_core.cpp app/jni/input_core.cpp app/jni/shader_link.cpp \
  runtime/guest/title.cpp romtool/src/romtool.cpp \
  app/linux/import_main.cpp app/linux/import_cache.cpp \
  'runtime/pica/*.cpp' 'runtime/pica/replay/*.cpp' /replay/main.cpp /replay/live.cpp \
  -DMSR_PLAYER_MODE=1 -DROMTOOL_NO_MAIN \
  '-o /out/msr-linux' '-o /out/msr-import' \
  -lEGL -lGLESv2 -lgbm -ldrm -lasound -lpthread -lm \
  -static-libstdc++ -static-libgcc -Wl,--no-undefined \
  'player mode: a draw the renderer cannot make is left out'; do
  grep -qF -- "$want" "$script" || bad="$bad [$want]"
done
if [ -z "$bad" ]; then
  ok "the inner script builds msr-linux and msr-import with this branch's sources and checks the player's mode"
else
  no "the inner script lacks:$bad"
fi

# Every app/linux/*.cpp belongs to one of the two programs, unless named here as host-only.
HOST_ONLY=""
bad=""
for f in app/linux/*.cpp; do
  case " $HOST_ONLY " in *" $f "*) continue ;; esac
  grep -qF -- "$f" "$script" || bad="$bad $f"
done
if [ -z "$bad" ]; then
  ok "every app/linux/*.cpp is in the source list of msr-linux or msr-import"
else
  no "app/linux/*.cpp missing from the inner script:$bad"
fi

# No name of the other project remains in the imported files.
bad=""
for f in tools/linux/build.sh tools/linux/Containerfile; do
  [ -f "$f" ] || { bad="$bad $f"; continue; }
  grep -qiE 'okarina|oot3d' "$f" && bad="$bad $f"
done
if [ -z "$bad" ]; then
  ok "no name of the other project remains in build.sh or Containerfile"
else
  no "the other project's name remains in:$bad"
fi

verdict=1
exit "$fail"
