#!/bin/sh
# The test gate: runs one script per area, tests/<area>/run.sh.
#
# A thin driver over one script per area, each on the shared prelude
# tests/lib.sh. Usage: sh tests/run.sh [area...]; no area runs all of them.
# Each area ends with "AREA <area>: PASS"; an area that fails, or exits 0 without that line,
# fails the gate. The verdict line below is what tools/preflight.sh looks for.
#
# The areas run at once (AREA_SERIAL=1: one after the other); their output is printed in the
# order above, each area's block with a "time  area <name>: <s> s" line, so the slowest area
# (the floor of the stage) is visible.
set -eu
cd "$(dirname "$0")/.."

# A git hook exports its local repository environment (GIT_DIR, GIT_INDEX_FILE, ...) to
# everything it starts. A fixture repository created by `git init` would then re-initialise
# the hook's repository instead (found when it made core.bare true). Clear every variable
# `git rev-parse --local-env-vars` names before any area runs.
for v in $(git rev-parse --local-env-vars); do unset "$v"; done

# The area list is ordered: runtime areas before tools, and tools last because it tests this
# driver. An area is added here only by the ticket that brings its first real tests; no empty
# passing area is listed. Each runtime area owns its files under $FIX/<area> (or its build/
# subdirectory), so the areas stay independent when run at once.
ALL="romtool pica vkgl boundary guest loop app tools"
# The driver's own test (tests/tools) runs it over stub areas: AREA_ROOT holds <area>/run.sh
# in place of tests/, AREA_LIST names them in place of ALL.
[ -z "${AREA_LIST:-}" ] || ALL=$AREA_LIST
ROOT=${AREA_ROOT:-tests}
[ "$#" -gt 0 ] || set -- $ALL

tmp=$(mktemp -d)
pids=""
trap 'rc=$?; [ -z "$pids" ] || kill $pids 2>/dev/null || true; rm -rf "$tmp"; exit $rc' EXIT
trap 'exit 130' INT TERM HUP

# The areas are independent: each writes its own files under build/fixtures, and what two share
# they only read.
run_area() {  # <area>: its output in $tmp/<area>.out, exit code in .rc, seconds in .sec
  t0=$(date +%s)
  # (a background job starts with SIGINT and SIGQUIT ignored; keep them default for the area)
  env --default-signal=INT,QUIT sh "$ROOT/$1/run.sh" >"$tmp/$1.out" 2>&1 </dev/null && rc=0 || rc=$?
  echo "$rc" >"$tmp/$1.rc"
  echo "$(($(date +%s) - t0))" >"$tmp/$1.sec"
}
t_all=$(date +%s)
fail=0
todo=""
for a in "$@"; do
  case " $ALL " in
    *" $a "*) todo="$todo $a" ;;
    *) echo "FAIL: tests/run.sh: no area named '$a' (areas: $ALL)"; fail=1 ;;
  esac
done
if [ -z "${AREA_SERIAL:-}" ]; then
  for a in $todo; do run_area "$a" & pids="$pids $!"; done
fi
for a in $todo; do
  if [ -n "${AREA_SERIAL:-}" ]; then
    run_area "$a"
  else
    while [ ! -e "$tmp/$a.sec" ]; do sleep 0.2; done
  fi
  cat "$tmp/$a.out"
  rc=$(cat "$tmp/$a.rc")
  echo "time  area $a: $(cat "$tmp/$a.sec") s"
  if [ "$rc" -ne 0 ]; then
    echo "FAIL: $ROOT/$a/run.sh exited $rc"; fail=1
  elif ! grep -qx "AREA $a: PASS" "$tmp/$a.out"; then
    echo "FAIL: $ROOT/$a/run.sh exited 0 without its verdict line"; fail=1
  fi
done

echo "time  all areas: $(($(date +%s) - t_all)) s"
[ "$fail" -eq 0 ] && echo "TESTS: PASS" || { echo "TESTS: FAIL"; exit 1; }
