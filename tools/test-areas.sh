#!/bin/sh
# Which test areas (tests/<area>/run.sh) a change needs: the fast stage's selection.
#
# Usage: <paths, one per line> | sh tools/test-areas.sh        (sh tools/test-areas.sh --all: every area)
# Prints the areas on one line, in tests/run.sh's order.
#
# Runtime areas follow the module layout: a path under runtime/<module> maps to the area whose
# import ticket brought its first real tests, and an area enters ALL only with those tests. A
# rule may name an area before its ticket has added it to ALL; add() then falls back to every
# present area, so nothing is silently skipped while the area does not exist yet.
#
# It fails safe: a path no rule below names, or a change to the gate itself or the host build
# (the driver, the prelude, preflight, the hooks, this file, the guard, CMakeLists.txt), runs
# every area. A rule lists every area that reads the path.
set -eu
ALL="romtool pica vkgl boundary guest loop app tools"  # tests/run.sh's order (tests/tools checks)
case "${1:-}" in
  --all) echo "$ALL"; exit 0 ;;
  "") ;;
  *) echo "usage: sh tools/test-areas.sh [--all] <paths" >&2; exit 2 ;;
esac

sel=" tools "
everything=0
add() {
  for a in "$@"; do
    case " $ALL " in
      *" $a "*) case "$sel" in *" $a "*) ;; *) sel="$sel$a " ;; esac ;;
      *) everything=1 ;;  # not an area yet: fail safe over the areas that do exist
    esac
  done
}
while IFS= read -r p || [ -n "$p" ]; do
  [ -n "$p" ] || continue
  case "$p" in
    tests/run.sh|tests/lib.sh|tools/preflight.sh|tools/install-hooks.sh|tools/test-areas.sh|\
    tools/guard-repo.sh|tools/jobs.sh|CMakeLists.txt)
      everything=1 ;;
    tests/romtool/*|romtool/*) add romtool ;;
    # Runtime areas, ready for their import tickets (only areas actually in ALL are selected).
    runtime/shared/*|tests/boundary/*|app/jni/input.h) add boundary ;;
    # tests/vkgl compiles the shader texts of these files too.
    app/jni/blit.h|app/jni/interpolate.h|app/jni/app.cpp|tests/app/*.cpp|tests/app/*.h) add app vkgl ;;
    runtime/pica/vsh.*|runtime/pica/combiner.*|runtime/pica/texunit.*|runtime/pica/fog.*|\
    runtime/pica/lighting.*|runtime/pica/replay/targets.cpp|runtime/pica/replay/vshader.*|\
    tests/pica/*.cpp|tests/pica/*.h) add pica vkgl ;;
    runtime/vkgl/*|tests/vkgl/*|tools/build-glslang.sh) add vkgl tools ;;
    app/*|tests/app/*) add app ;;
    runtime/guest/*|runtime/hle/*|tests/guest/*|tools/build-guest.sh|tools/run-guest.sh) add guest ;;
    runtime/pica/*|tests/pica/*|tools/gen-pica-names.py) add pica ;;
    tests/loop/*|tools/loop/*) add loop ;;
    tests/tools/*|tools/*) add tools ;;
    *) everything=1 ;;
  esac
done
if [ "$everything" -eq 1 ]; then
  echo "$ALL"
  exit 0
fi
out=""
for a in $ALL; do case "$sel" in *" $a "*) out="$out $a" ;; esac; done
echo "${out# }"
