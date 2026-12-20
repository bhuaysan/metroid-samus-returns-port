#!/bin/sh
# preflight — the one definition of "this repository is green", in two stages.
#
#   sh tools/preflight.sh          the full stage: the CMake host build, every test area and the guard
#   sh tools/preflight.sh --fast   the fast stage, per commit: the CMake host build, the guard and the test areas
#                                  the staged change touches (tools/test-areas.sh).
#                                  FAST_PATHS=<file> reads the changed paths from that file
#                                  instead of the index.
#   sh tools/preflight.sh --since <commit>
#                                  the fast stage for a branch: the areas of everything that
#                                  changed since it left that commit, committed or staged.
#
# tools/install-hooks.sh wires both stages into git.
#
# Every gate is asserted twice: its exit code and its verdict line. A check that exits 0 with
# empty output is its own failure class. Each stage prints its time and the time of every gate.
#
# Exit: 0 green · 1 a gate failed · 2 a wrong argument or a missing prerequisite.
set -u
# The gate runs beside other work (the loop's sessions, a desktop). It starts itself again under
# nice, so every program it runs yields to interactive work. MSR_NICE=<n> sets the increment
# (default 10); 0 keeps the priority. MSR_NICED marks the second start, and a preflight inside one
# (tests/tools) is not lowered twice.
MSR_NICE=${MSR_NICE:-10}
case "$MSR_NICE" in
  '' | *[!0-9]*) echo "preflight: MSR_NICE must be a number from 0 to 19, not '$MSR_NICE'"; exit 2 ;;
esac
[ "$MSR_NICE" -le 19 ] || { echo "preflight: MSR_NICE must be a number from 0 to 19, not '$MSR_NICE'"; exit 2; }
if [ "$MSR_NICE" -gt 0 ] && [ -z "${MSR_NICED:-}" ] && command -v nice >/dev/null 2>&1; then
  MSR_NICED=$MSR_NICE exec nice -n "$MSR_NICE" sh "$0" "$@"
fi
cd "$(dirname "$0")/.."

MODE=full
from=""  # the commit --since starts from
case "${1:-}" in
  --fast) MODE=fast ;;
  --since)
    MODE=fast
    from=$(git merge-base "${2:-}" HEAD 2>/dev/null) ||
      { echo "preflight: --since needs a commit of this history, not '${2:-}'"; exit 2; } ;;
  "") ;;
  *) echo "usage: sh tools/preflight.sh [--fast | --since <commit>]"; exit 2 ;;
esac

BUILD=${BUILD:-build}
fail=0
skipped=""  # "; name" per block that was not run, printed in the verdict
times=""    # ", label N s" per gate, printed in the stage's time line
t_stage=$(date +%s)

say() { printf '%s\n' "$*"; }

took() { times="$times, $1 $(( $(date +%s) - $2 )) s"; }

gate() { # gate <label> <expected verdict substring> <command...>
  label=$1
  want=$2
  shift 2
  t0=$(date +%s)
  out=$("$@" 2>&1)
  code=$?
  took "$label" "$t0"
  gate_eval "$label" "$want" "$code" "$out"
}

gate_eval() { # gate_eval <label> <expected verdict substring> <exit code> <output>
  label=$1
  want=$2
  code=$3
  out=$4
  if [ "$code" -ne 0 ]; then
    say "FAIL: $label (exit $code)"
    printf '%s\n' "$out" | sed 's/^/      /'
    fail=1
  elif ! printf '%s' "$out" | grep -qF -- "$want"; then
    say "FAIL: $label ran but never printed \"$want\""
    fail=1
  else
    say "ok:   $label"
    # A part that was skipped is not covered. Say so here, or PREFLIGHT: PASS reads as
    # coverage the run did not have.
    # The verdict line names each one (up to the first colon), so it cannot read as coverage.
    printf '%s\n' "$out" | grep '^skip ' | sed 's/^/      /' || true
    # The fixture tests' time per area (tests/run.sh), so the slowest is visible here.
    printf '%s\n' "$out" | grep '^time  area ' | sed 's/^/      /' || true
    skipnames=$(printf '%s\n' "$out" | grep '^skip ' | sed -e 's/^skip  *//' -e 's/:.*//' | sed ':a;N;$!ba;s/\n/; /g')
    [ -z "$skipnames" ] || skipped="$skipped; $skipnames"
  fi
}

# 1. The host build gate: new code must compile warning-clean (the targets use -Werror). The
#    build runs before the test areas and the guard.
if ! command -v cmake >/dev/null 2>&1; then
  say "FAIL: cmake is not installed"
  exit 2
fi
log=$(mktemp)
trap 'rm -f "$log"' EXIT
t0=$(date +%s)
if [ ! -f "$BUILD/CMakeCache.txt" ]; then
  cmake -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo >"$log" 2>&1 ||
    { say "FAIL: cmake configure"; sed 's/^/      /' "$log"; exit 1; }
fi
# The compile jobs at once: tools/jobs.sh (half the cores, capped by the free memory; MSR_JOBS
# sets it). A bare --parallel is cores + 2 with Ninja.
jobs=$(sh tools/jobs.sh) || exit 2
if cmake --build "$BUILD" --parallel "$jobs" >"$log" 2>&1; then
  say "ok:   build ($BUILD, $jobs jobs)"
else
  say "FAIL: build"
  sed 's/^/      /' "$log"
  fail=1
fi
took build "$t0"

# 2. The gates. The fast stage runs the areas its change touches; the full stage all of them.
if [ "$MODE" = fast ]; then
  if [ -n "${FAST_PATHS:-}" ]; then
    areas=$(sh tools/test-areas.sh <"$FAST_PATHS")
  else
    # shellcheck disable=SC2086
    areas=$(git diff --cached --name-only --no-renames ${from:-} | sh tools/test-areas.sh)
  fi
  # shellcheck disable=SC2086
  gate "fixture tests, areas: $areas" "TESTS: PASS" sh tests/run.sh $areas
else
  gate "fixture tests" "TESTS: PASS" sh tests/run.sh
fi
gate "repository guard" "GUARD: ok" sh tools/guard-repo.sh

say "time  $MODE stage: $(( $(date +%s) - t_stage )) s (${times#, }; $jobs jobs, nice ${MSR_NICED:-0})"
if [ "$fail" -ne 0 ]; then
  say "PREFLIGHT: FAIL"
  exit 1
fi
if [ "$MODE" = fast ]; then
  # The fast stage covers only its areas.
  notrun=""
  for a in $(sh tools/test-areas.sh --all); do
    case " $areas " in *" $a "*) ;; *) notrun="$notrun $a" ;; esac
  done
  [ -z "$notrun" ] || skipped="; test areas${notrun}$skipped"
fi
if [ -n "$skipped" ]; then
  say "PREFLIGHT: PASS (skipped: ${skipped#; } — not checked, not green)"
else
  say "PREFLIGHT: PASS"
fi
