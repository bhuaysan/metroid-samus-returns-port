#!/bin/sh
# Which test areas (tests/<area>/run.sh) a change needs: the fast stage's selection.
#
# Usage: <paths, one per line> | sh tools/test-areas.sh        (sh tools/test-areas.sh --all: every area)
# Prints the areas on one line, in tests/run.sh's order.
#
# It fails safe: a path no rule below names, or a change to the gate itself
# (the driver, the prelude, preflight, the hooks, this file, the guard), runs every area.
set -eu
ALL="romtool tools"  # tests/run.sh's order (tests/tools checks)
case "${1:-}" in
  --all) echo "$ALL"; exit 0 ;;
  "") ;;
  *) echo "usage: sh tools/test-areas.sh [--all] <paths" >&2; exit 2 ;;
esac

sel=" tools "
add() { for a in "$@"; do case "$sel" in *" $a "*) ;; *) sel="$sel$a " ;; esac; done; }
everything=0
while IFS= read -r p || [ -n "$p" ]; do
  [ -n "$p" ] || continue
  case "$p" in
    tests/run.sh|tests/lib.sh|tools/preflight.sh|tools/install-hooks.sh|tools/test-areas.sh|tools/guard-repo.sh)
      everything=1 ;;
    tests/tools/*|tools/*) add tools ;;
    tests/romtool/*|romtool/*|CMakeLists.txt) add romtool ;;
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
