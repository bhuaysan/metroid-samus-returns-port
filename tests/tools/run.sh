#!/bin/sh
# tests/tools: the gate's stages (guard, preflight, test selection, hooks, driver). The unattended
# loop has its own area, tests/loop: this one runs itself a second time (7).
# Run by tests/run.sh, or alone: sh tests/tools/run.sh
. "$(dirname "$0")/../lib.sh"

ROOT=$PWD
FIX=$(cd "$FIX" && pwd)
guard_run() { (cd "$1" && sh "$ROOT/tools/guard-repo.sh"); }

# (1) The guard: a clean checkout passes; a staged file named like a dump is refused, and so is
# a staged file under the dump drop folder. A directory outside any work tree and a repository
# damaged to core.bare=true are refused with a named line.
GR=$FIX/guard-clean; rm -rf "$GR"; mkdir -p "$GR"; git -C "$GR" init -q
expect 0 "guard accepts a clean checkout" guard_run "$GR"
case "$LAST_OUT" in
  "GUARD: ok") echo "ok:   the guard prints its ok verdict" ;;
  *) echo "FAIL: guard clean output: $LAST_OUT"; fail=1 ;;
esac

NR=$(mktemp -d)
expect 1 "guard refuses to run outside a git work tree" guard_run "$NR"
rm -rf "$NR"
case "$LAST_OUT" in
  *"GUARD: not inside a git work tree"*"GUARD: FAILED"*)
    echo "ok:   the guard names the missing work tree and fails" ;;
  *) echo "FAIL: guard outside a work tree: $LAST_OUT"; fail=1 ;;
esac

GR=$FIX/guard-bare; rm -rf "$GR"; mkdir -p "$GR"; git -C "$GR" init -q
git -C "$GR" config core.bare true
expect 1 "guard refuses a repository whose core.bare is true" guard_run "$GR"
case "$LAST_OUT" in
  *"GUARD: not inside a git work tree"*"GUARD: FAILED"*)
    echo "ok:   the guard names a bare-damaged repository and fails" ;;
  *) echo "FAIL: guard bare repository: $LAST_OUT"; fail=1 ;;
esac

GR=$FIX/guard-dump; rm -rf "$GR"; mkdir -p "$GR"; git -C "$GR" init -q
: >"$GR/game.3ds"
git -C "$GR" add game.3ds
expect 1 "guard refuses a staged file named like a dump" guard_run "$GR"
case "$LAST_OUT" in
  *"GUARD: game data tracked: game.3ds"*"GUARD: FAILED"*)
    echo "ok:   the guard names the staged dump and fails" ;;
  *) echo "FAIL: guard staged dump: $LAST_OUT"; fail=1 ;;
esac

GR=$FIX/guard-drop; rm -rf "$GR"; mkdir -p "$GR/romfiles"; git -C "$GR" init -q
printf 'romfiles/\n' >"$GR/.gitignore"
: >"$GR/romfiles/renamed.bin"
git -C "$GR" add .gitignore
git -C "$GR" add -f romfiles/renamed.bin
expect 1 "guard refuses a staged file under romfiles/" guard_run "$GR"
case "$LAST_OUT" in
  *"GUARD: files under romfiles/ are tracked: romfiles/renamed.bin"*"GUARD: FAILED"*)
    echo "ok:   the guard covers the romfiles/ drop folder" ;;
  *) echo "FAIL: guard romfiles/ drop folder: $LAST_OUT"; fail=1 ;;
esac

# (2) The hooks: pre-commit runs the fast stage, pre-push the full one (the text install-hooks
# writes, printed instead of written: .git/hooks is shared by every worktree).
if sh tools/install-hooks.sh --print pre-commit | grep -qx 'exec sh tools/preflight.sh --fast' &&
   sh tools/install-hooks.sh --print pre-push | grep -qx 'exec sh tools/preflight.sh' &&
   ! sh tools/install-hooks.sh --print pre-merge >/dev/null 2>&1; then
  echo "ok:   the pre-commit hook runs preflight's fast stage, the pre-push hook its full stage"
else
  echo "FAIL: tools/install-hooks.sh does not write the two stages' hooks"; fail=1
fi

# (2b) Installed into a scratch checkout, the hook runs preflight --fast on a real commit.
IH=$FIX/install-hooks; rm -rf "$IH"; mkdir -p "$IH/tools"
cp tools/install-hooks.sh "$IH/tools/install-hooks.sh"
cat >"$IH/tools/preflight.sh" <<'STUB'
#!/bin/sh
set -eu
printf '%s|%s|%s\n' "$*" "${GIT_DIR-}" "${GIT_INDEX_FILE-}" >>"${IH_LOG:?}"
echo "PREFLIGHT: PASS"
STUB
chmod +x "$IH/tools/preflight.sh"
git -C "$IH" init -q
: >"$IH/a.txt"
git -C "$IH" add a.txt
ih_ok=1
( cd "$IH" && sh tools/install-hooks.sh ) >"$FIX/install-hooks.out" 2>&1 || ih_ok=0
[ -x "$IH/.git/hooks/pre-commit" ] && [ -x "$IH/.git/hooks/pre-push" ] || ih_ok=0
: >"$IH/log"
expect 0 "a commit runs preflight --fast" env IH_LOG="$IH/log" \
  git -C "$IH" -c user.name=test -c user.email=test@example.com -c commit.gpgsign=false commit -q -m test
[ "$(cat "$IH/log" 2>/dev/null)" = "--fast||" ] || ih_ok=0
if [ "$ih_ok" -eq 1 ]; then
  echo "ok:   install-hooks writes executable hooks that clear git's local environment before preflight --fast"
else
  echo "FAIL: install-hooks hooks: $(cat "$FIX/install-hooks.out" 2>/dev/null); log $(cat "$IH/log" 2>/dev/null)"; fail=1
fi

# (3) The driver's verdict over stub areas: a passing area alone passes (the control); an area
# that fails, an area that exits 0 without its verdict line and an unknown name each end the gate
# non-zero with its FAIL line and no PASS line.
expect 1 "tests/run.sh refuses an area it does not have" sh tests/run.sh nosuch-area
case "$LAST_OUT" in
  *"FAIL: tests/run.sh: no area named 'nosuch-area'"*"TESTS: FAIL"*) echo "ok:   the driver names the unknown area and fails" ;;
  *) echo "FAIL: the driver's answer to an unknown area: $LAST_OUT"; fail=1 ;;
esac
DS=$FIX/driver-stubs; rm -rf "$DS"; mkdir -p "$DS/good" "$DS/bad" "$DS/silent"
printf 'echo "ok:   stub"\necho "AREA good: PASS"\n' >"$DS/good/run.sh"
printf 'echo "FAIL: stub"\nexit 1\n' >"$DS/bad/run.sh"
printf 'echo "ok:   stub"\n' >"$DS/silent/run.sh"
drv_ok=1
drv() { # drv <want exit> <want line> <area...>
  w=$1; l=$2; shift 2
  set +e
  o=$(AREA_ROOT="$DS" AREA_LIST="good bad silent" sh tests/run.sh "$@" 2>&1); c=$?
  set -e
  if [ "$c" -ne "$w" ] || ! printf '%s\n' "$o" | grep -qx "$l"; then
    drv_ok=0; echo "      [$*]: exit $c, want $w with [$l]"
  fi
  if [ "$w" -ne 0 ] && printf '%s\n' "$o" | grep -q 'TESTS: PASS'; then
    drv_ok=0; echo "      [$*]: a PASS line although an area failed"
  fi
}
drv 0 "TESTS: PASS" good
drv 1 "TESTS: FAIL" good bad
drv 1 "FAIL: $DS/bad/run.sh exited 1" bad good
drv 1 "FAIL: $DS/silent/run.sh exited 0 without its verdict line" good silent
drv 1 "FAIL: tests/run.sh: no area named 'nosuch' (areas: good bad silent)" good nosuch
if [ "$drv_ok" -eq 1 ]; then
  echo "ok:   the driver fails a failing area, an area without its verdict and an unknown area, with no PASS line"
else
  echo "FAIL: tests/run.sh's verdict over stub areas"; fail=1
fi

# (4) The fast stage's selection fails safe, maps the runtime modules to their areas, and the
# area lists agree: tools/test-areas.sh, tests/run.sh and tests/<area>/run.sh.
ta() { printf '%s\n' "$@" | sh tools/test-areas.sh; }
ALLA=$(sh tools/test-areas.sh --all)
ta_ok=1
ta_case() { # ta_case <want> <path...>
  w=$1; shift
  g=$(ta "$@")
  [ "$g" = "$w" ] || { ta_ok=0; echo "      [$*] -> [$g], want [$w]"; }
}
ta_case "$ALLA" "nowhere/new-file.txt"
ta_case "$ALLA" "tests/lib.sh"
ta_case "$ALLA" "tools/preflight.sh"
ta_case "$ALLA" "tools/guard-repo.sh"
ta_case "tools" "tests/tools/run.sh"
ta_case "tools" ""
ta_case "loop tools" "tests/loop/run.sh"
ta_case "loop tools" "tools/loop/run.sh"
ta_case "romtool tools" "tests/romtool/run.sh"
ta_case "romtool tools" "romtool/src/romtool.cpp"
ta_case "$ALLA" "CMakeLists.txt"
ta_case "$ALLA" "README.md"
# The runtime areas exist now: each mapped rule selects its own area.
ta_case "boundary tools" "runtime/shared/boundary.h"
ta_case "boundary tools" "tests/boundary/run.sh"
ta_case "boundary tools" "app/jni/input.h"
ta_case "guest tools" "runtime/guest/loader.cpp"
ta_case "guest tools" "runtime/hle/svc.cpp"
ta_case "guest tools" "tests/guest/run.sh"
ta_case "guest tools" "tools/build-guest.sh"
ta_case "guest tools" "tools/run-guest.sh"
ta_case "pica tools" "runtime/pica/draw.cpp"
ta_case "pica tools" "tests/pica/run.sh"
ta_case "pica tools" "tools/gen-pica-names.py"
ta_case "app tools" "app/jni/chord.h"
ta_case "app tools" "tests/app/run.sh"
ta_case "vkgl tools" "runtime/vkgl/shader.cpp"
ta_case "vkgl tools" "tests/vkgl/t_shader.cpp"
ta_case "vkgl app tools" "app/jni/blit.h"
ta_case "vkgl app tools" "app/jni/interpolate.h"
ta_case "pica vkgl tools" "runtime/pica/combiner.cpp"
if [ "$ta_ok" -eq 1 ]; then
  echo "ok:   the fast stage's area selection fails safe (30 cases)"
else
  echo "FAIL: tools/test-areas.sh selects the wrong areas"; fail=1
fi
# The same mapping in a scratch copy of tools/test-areas.sh with the present ALL list.
FU=$FIX/test-areas-future; rm -rf "$FU"; mkdir -p "$FU/tools"
sed 's/^ALL="romtool pica vkgl boundary guest loop app tools"/ALL="romtool pica vkgl boundary guest loop app tools"/' tools/test-areas.sh >"$FU/tools/test-areas.sh"
taf() { printf '%s\n' "$@" | sh "$FU/tools/test-areas.sh"; }
TAFA="romtool pica vkgl boundary guest loop app tools"
taf_ok=1
taf_case() { # taf_case <want> <path...>
  w=$1; shift
  g=$(taf "$@")
  [ "$g" = "$w" ] || { taf_ok=0; echo "      [$*] -> [$g], want [$w]"; }
}
taf_case "boundary tools" "runtime/shared/boundary.h"
taf_case "boundary tools" "tests/boundary/run.sh"
taf_case "boundary tools" "app/jni/input.h"
taf_case "guest tools" "runtime/guest/loader.cpp"
taf_case "guest tools" "runtime/hle/svc.cpp"
taf_case "guest tools" "tests/guest/run.sh"
taf_case "guest tools" "tools/build-guest.sh"
taf_case "guest tools" "tools/run-guest.sh"
taf_case "pica tools" "runtime/pica/draw.cpp"
taf_case "pica tools" "tests/pica/run.sh"
taf_case "pica tools" "tools/gen-pica-names.py"
taf_case "app tools" "app/jni/chord.h"
taf_case "app tools" "tests/app/run.sh"
taf_case "romtool tools" "romtool/src/romtool.cpp"
taf_case "romtool tools" "tests/romtool/run.sh"
taf_case "pica guest tools" "runtime/pica/draw.cpp" "runtime/guest/loader.cpp"
taf_case "tools" ""
taf_case "$TAFA" "CMakeLists.txt"
taf_case "$TAFA" "runtime/other/new.cpp"
if [ "$taf_ok" -eq 1 ]; then
  echo "ok:   the runtime area mapping selects the named area once its ticket adds it (19 cases)"
else
  echo "FAIL: the runtime area mapping in tools/test-areas.sh"; fail=1
fi
drv=$(sed -n 's/^ALL="\(.*\)"$/\1/p' tests/run.sh)
dirs=$(for d in tests/*/run.sh; do a=${d#tests/}; a=${a%/run.sh}; echo "$a"; done | sort | tr '\n' ' ')
sorted=$(printf '%s\n' $ALLA | sort | tr '\n' ' ')
if [ -n "$drv" ] && [ "$ALLA" = "$drv" ] && [ "$dirs" = "$sorted" ]; then
  echo "ok:   test-areas.sh, tests/run.sh and tests/*/run.sh name the same $(printf '%s\n' $ALLA | wc -l) areas"
else
  echo "FAIL: the areas differ: test-areas.sh [$ALLA], tests/run.sh [$drv], directories [$dirs]"; fail=1
fi

# (5) preflight's two stages in a scratch checkout with stub gate scripts and a stub cmake:
# the host build runs before all present areas/the mapped areas and the guard, its failure is a
# failed gate, and the verdict names no area that is not present.
PF=$FIX/preflight; rm -rf "$PF"; mkdir -p "$PF/tools" "$PF/tests" "$PF/stub"
cp tools/preflight.sh tools/test-areas.sh tools/jobs.sh "$PF/tools/"
# The compile jobs are pinned (tools/jobs.sh's default depends on the machine's free memory), and
# the nice value is the one each case sets.
saved_jobs=${MSR_JOBS-unset}
export MSR_JOBS=3
cat >"$PF/tests/run.sh" <<'STUB'
#!/bin/sh
set -eu
printf 'tests:%s\n' "$*" >>"${PF_LOG:?}"
echo "AREA stub: PASS"
echo "TESTS: PASS"
STUB
cat >"$PF/tools/guard-repo.sh" <<'STUB'
#!/bin/sh
printf 'guard\n' >>"${PF_LOG:?}"
echo "GUARD: ok"
STUB
cat >"$PF/stub/cmake" <<'STUB'
#!/bin/sh
printf 'cmake:%s\n' "$*" >>"${PF_LOG:?}"
case "${1:-}" in
  -B)
    [ "${PF_CMAKE_CONFIGURE_FAIL:-0}" = 1 ] && { echo "stub configure failed"; exit 1; }
    mkdir -p "$2"; : >"$2/CMakeCache.txt"
    exit 0 ;;
  --build)
    [ "${PF_CMAKE_BUILD_FAIL:-0}" = 1 ] && { echo "stub build failed"; exit 1; }
    exit 0 ;;
  *) echo "unexpected cmake call: $*" >&2; exit 1 ;;
esac
STUB
chmod +x "$PF/tests/run.sh" "$PF/tools/guard-repo.sh" "$PF/stub/cmake"
: >"$PF/log"
expect 0 "preflight full stage builds, then runs the present areas and the guard" \
  env PATH="$PF/stub:$PATH" PF_LOG="$PF/log" sh "$PF/tools/preflight.sh"
case "$LAST_OUT" in
  *"ok:   build (build, 3 jobs)"*"ok:   fixture tests"*"ok:   repository guard"*"time  full stage: "*"PREFLIGHT: PASS"*)
    if printf '%s\n' "$LAST_OUT" | grep -Eq 'romtool|pica|vkgl|builder|guest|boundary|app|APK|ROM stage'; then
      echo "FAIL: preflight names an area that is not present: $LAST_OUT"; fail=1
    else
      echo "ok:   preflight's full stage builds first and names only present gates"
    fi ;;
  *) echo "FAIL: preflight full stage: $LAST_OUT"; fail=1 ;;
esac
want=$(printf 'cmake:-B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo\ncmake:--build build --parallel 3\ntests:\nguard')
[ "$(cat "$PF/log")" = "$want" ] || { echo "FAIL: preflight full stage order: $(cat "$PF/log" | tr '\n' ';')"; fail=1; }
printf 'tools/guard-repo.sh\n' >"$PF/paths"
: >"$PF/log"
expect 0 "preflight --fast builds, then runs the mapped areas and the guard" \
  env PATH="$PF/stub:$PATH" PF_LOG="$PF/log" FAST_PATHS="$PF/paths" sh "$PF/tools/preflight.sh" --fast
case "$LAST_OUT" in
  *"ok:   build (build, 3 jobs)"*"ok:   fixture tests, areas: $ALLA"*"ok:   repository guard"*"time  fast stage: "*"PREFLIGHT: PASS"*)
    echo "ok:   preflight's fast stage configures no cache twice and takes its areas from the change" ;;
  *) echo "FAIL: preflight --fast: $LAST_OUT"; fail=1 ;;
esac
want=$(printf 'cmake:--build build --parallel 3\ntests:%s\nguard' "$ALLA")
[ "$(cat "$PF/log")" = "$want" ] || { echo "FAIL: preflight --fast order: $(cat "$PF/log" | tr '\n' ';')"; fail=1; }
# --since: the areas of what a branch changed, committed or not.
git -C "$PF" init -q -b main
git -C "$PF" config user.name test; git -C "$PF" config user.email test@example.com
git -C "$PF" config commit.gpgsign false
echo build/ >"$PF/.gitignore"; git -C "$PF" add .gitignore tools tests; git -C "$PF" commit -q -m base
mkdir -p "$PF/runtime/pica" "$PF/runtime/guest"
echo a >"$PF/runtime/pica/a.cpp"; git -C "$PF" add runtime; git -C "$PF" commit -q -m work
echo b >"$PF/runtime/guest/b.cpp"; git -C "$PF" add runtime
: >"$PF/log"
expect 0 "preflight --since runs the areas a branch touches" \
  env PATH="$PF/stub:$PATH" PF_LOG="$PF/log" sh "$PF/tools/preflight.sh" --since HEAD~1
want=$(printf 'cmake:--build build --parallel 3\ntests:pica guest tools\nguard')
[ "$(cat "$PF/log")" = "$want" ] || { echo "FAIL: preflight --since ran: $(cat "$PF/log" | tr '\n' ';')"; fail=1; }
case "$LAST_OUT" in
  *"PREFLIGHT: PASS (skipped: test areas romtool vkgl boundary loop"*) echo "ok:   and names the areas it did not run" ;;
  *) echo "FAIL: preflight --since: $LAST_OUT"; fail=1 ;;
esac
expect 2 "preflight --since refuses a commit that does not exist" \
  env PATH="$PF/stub:$PATH" PF_LOG="$PF/log" sh "$PF/tools/preflight.sh" --since nowhere
: >"$PF/log"
expect 1 "preflight fails when the CMake build fails" \
  env PATH="$PF/stub:$PATH" PF_LOG="$PF/log" PF_CMAKE_BUILD_FAIL=1 sh "$PF/tools/preflight.sh"
case "$LAST_OUT" in
  *"FAIL: build"*"stub build failed"*"PREFLIGHT: FAIL"*)
    if printf '%s\n' "$LAST_OUT" | grep -q 'PREFLIGHT: PASS'; then
      echo "FAIL: failed build still printed PREFLIGHT: PASS"; fail=1
    else
      echo "ok:   a failed CMake build fails the stage"
    fi ;;
  *) echo "FAIL: preflight build failure: $LAST_OUT"; fail=1 ;;
esac
grep -q '^tests:' "$PF/log" && grep -q '^guard$' "$PF/log" ||
  { echo "FAIL: preflight skipped the gates after a build failure: $(cat "$PF/log" | tr '\n' ';')"; fail=1; }
rm -rf "$PF/build"
: >"$PF/log"
expect 1 "preflight fails when CMake configure fails" \
  env PATH="$PF/stub:$PATH" PF_LOG="$PF/log" PF_CMAKE_CONFIGURE_FAIL=1 sh "$PF/tools/preflight.sh"
case "$LAST_OUT" in
  *"FAIL: cmake configure"*"stub configure failed"*)
    if printf '%s\n' "$LAST_OUT" | grep -q 'PREFLIGHT: PASS'; then
      echo "FAIL: failed configure still printed PREFLIGHT: PASS"; fail=1
    else
      echo "ok:   a failed CMake configure fails the stage before the gates"
    fi ;;
  *) echo "FAIL: preflight configure failure: $LAST_OUT"; fail=1 ;;
esac
[ "$(cat "$PF/log")" = "cmake:-B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo" ] ||
  { echo "FAIL: preflight ran further gates after configure failed: $(cat "$PF/log" | tr '\n' ';')"; fail=1; }
# The priority: the preflight starts itself again under nice -n MSR_NICE (10 without it); its
# programs inherit it, the time line names it, and a wrong value is refused by name. The stub
# cmake prints its own nice value, compared with a run that keeps the priority.
cat >"$PF/stub/cmake" <<'STUB'
#!/bin/sh
case "${1:-}" in
  -B) mkdir -p "$2"; : >"$2/CMakeCache.txt" ;;
  --build) printf 'nice:%s\n' "$(nice)" >>"${PF_LOG:?}" ;;
esac
exit 0
STUB
: >"$PF/log"
expect 0 "preflight with MSR_NICE=0 keeps its priority" \
  env -u MSR_NICED PATH="$PF/stub:$PATH" PF_LOG="$PF/log" MSR_NICE=0 sh "$PF/tools/preflight.sh"
base=$(sed -n 's/^nice://p' "$PF/log")
case "$LAST_OUT" in
  *"time  full stage: "*"; 3 jobs, nice 0)"*) echo "ok:   the time line names 3 jobs and nice 0" ;;
  *) echo "FAIL: preflight MSR_NICE=0 time line: $LAST_OUT"; fail=1 ;;
esac
: >"$PF/log"
expect 0 "preflight lowers its priority by MSR_NICE" \
  env -u MSR_NICED PATH="$PF/stub:$PATH" PF_LOG="$PF/log" MSR_NICE=4 sh "$PF/tools/preflight.sh"
want=$((base + 4)); [ "$want" -le 19 ] || want=19
if [ "$(sed -n 's/^nice://p' "$PF/log")" = "$want" ]; then
  case "$LAST_OUT" in
    *"; 3 jobs, nice 4)"*) echo "ok:   the build runs 4 nice steps lower ($base -> $want) and the time line says so" ;;
    *) echo "FAIL: preflight MSR_NICE=4 time line: $LAST_OUT"; fail=1 ;;
  esac
else
  echo "FAIL: preflight MSR_NICE=4: the build ran at nice $(sed -n 's/^nice://p' "$PF/log"), want $want"; fail=1
fi
: >"$PF/log"
expect 0 "preflight without MSR_NICE lowers its priority by 10" \
  env -u MSR_NICED -u MSR_NICE PATH="$PF/stub:$PATH" PF_LOG="$PF/log" sh "$PF/tools/preflight.sh"
want=$((base + 10)); [ "$want" -le 19 ] || want=19
[ "$(sed -n 's/^nice://p' "$PF/log")" = "$want" ] &&
  printf '%s\n' "$LAST_OUT" | grep -q '; 3 jobs, nice 10)$' &&
  echo "ok:   the default is nice 10" ||
  { echo "FAIL: preflight default nice: $(cat "$PF/log" | tr '\n' ';') $LAST_OUT"; fail=1; }
for bad in x 20 -1; do
  expect 2 "preflight refuses MSR_NICE=$bad" env -u MSR_NICED MSR_NICE="$bad" sh "$PF/tools/preflight.sh"
  case "$LAST_OUT" in
    "preflight: MSR_NICE must be a number from 0 to 19, not '$bad'") ;;
    *) echo "FAIL: preflight MSR_NICE=$bad: $LAST_OUT"; fail=1 ;;
  esac
done
expect 2 "preflight refuses MSR_JOBS=0 before it builds" \
  env PATH="$PF/stub:$PATH" PF_LOG="$PF/log" MSR_JOBS=0 sh "$PF/tools/preflight.sh"
case "$LAST_OUT" in
  *"jobs: MSR_JOBS must be a positive number, not '0'"*) echo "ok:   preflight names a wrong MSR_JOBS and stops" ;;
  *) echo "FAIL: preflight MSR_JOBS=0: $LAST_OUT"; fail=1 ;;
esac
if [ "$saved_jobs" = unset ]; then unset MSR_JOBS; else MSR_JOBS=$saved_jobs; fi
expect 2 "preflight refuses an unknown argument" sh tools/preflight.sh --bogus
case "$LAST_OUT" in
  "usage: sh tools/preflight.sh [--fast | --since <commit>]") echo "ok:   preflight names its usage and exits 2 on a wrong argument" ;;
  *) echo "FAIL: preflight wrong argument: $LAST_OUT"; fail=1 ;;
esac

# (5b) tools/jobs.sh: MSR_JOBS as given, a wrong one refused by name; without it half the cores,
# no more than one job per 512 MiB of MemAvailable (a stand-in meminfo), at least 1.
cores=$(nproc)
half=$((cores / 2)); [ "$half" -ge 1 ] || half=1
JM=$FIX/jobs-meminfo; rm -rf "$JM"; mkdir -p "$JM"
printf 'MemTotal:       32000000 kB\nMemAvailable:   %s kB\n' 1048576 >"$JM/two"
printf 'MemTotal:       32000000 kB\nMemAvailable:   %s kB\n' 100000 >"$JM/tiny"
printf 'MemTotal:       32000000 kB\nMemAvailable:   %s kB\n' 1073741824 >"$JM/lots"
jobs_is() { # jobs_is <label> <want> <env...>
  label=$1; want=$2; shift 2
  got=$(env "$@" sh tools/jobs.sh 2>&1) && [ "$got" = "$want" ] &&
    echo "ok:   jobs.sh: $label ($got)" || { echo "FAIL: jobs.sh: $label: got '$got', want $want"; fail=1; }
}
jobs_is "MSR_JOBS=5 as given" 5 MSR_JOBS=5
jobs_is "2 GiB free allow 2 jobs" "$([ "$half" -lt 2 ] && echo "$half" || echo 2)" -u MSR_JOBS MSR_MEMINFO="$JM/two"
jobs_is "under 512 MiB free still 1 job" 1 -u MSR_JOBS MSR_MEMINFO="$JM/tiny"
jobs_is "plenty of memory: half the cores" "$half" -u MSR_JOBS MSR_MEMINFO="$JM/lots"
jobs_is "no meminfo: half the cores" "$half" -u MSR_JOBS MSR_MEMINFO="$JM/missing"
for bad in 0 x 2x 07 ""; do
  expect 2 "jobs.sh refuses MSR_JOBS='$bad'" env MSR_JOBS="$bad" sh tools/jobs.sh
  [ "$LAST_OUT" = "jobs: MSR_JOBS must be a positive number, not '$bad'" ] ||
    { echo "FAIL: jobs.sh MSR_JOBS='$bad' said: $LAST_OUT"; fail=1; }
done
# The builds of the gate take their number from it, none from nproc alone.
if grep -q 'xargs -P "$JOBS"' tests/guest/build.sh && grep -q 'tools/jobs.sh' tests/guest/build.sh &&
   grep -q '^jobs=${MSR_JOBS:-$(sh "$here/tools/jobs.sh")}$' tools/linux/build.sh &&
   grep -q 'cmake --build "$BUILD" --parallel "$jobs"' tools/preflight.sh; then
  echo "ok:   preflight, tests/guest/build.sh and tools/linux/build.sh take their jobs from tools/jobs.sh"
else
  echo "FAIL: a build of the gate does not take its jobs from tools/jobs.sh"; fail=1
fi

# (5c) ccache: CMakeLists.txt compiles through ccache when it is on the PATH (a stand-in here),
# with CCACHE_BASEDIR at the source directory and CCACHE_NOHASHDIR=1; -DMSR_CCACHE=OFF and a
# PATH without it compile directly. Configure only, in scratch directories.
CC_T=$FIX/cc-launcher; rm -rf "$CC_T"; mkdir -p "$CC_T/bin"
printf '#!/bin/sh\nexec "$@"\n' >"$CC_T/bin/ccache"; chmod +x "$CC_T/bin/ccache"
cc_conf() { # cc_conf <dir> <cmake args...>
  d=$1; shift
  cmake -S "$ROOT" -B "$d" -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo "$@" >"$d.log" 2>&1
}
if PATH="$CC_T/bin:$PATH" cc_conf "$CC_T/on" && grep -q -- "-- ccache: $CC_T/bin/ccache" "$CC_T/on.log" &&
   grep -q "CCACHE_BASEDIR=$ROOT CCACHE_NOHASHDIR=1 $CC_T/bin/ccache" "$CC_T/on/build.ninja"; then
  echo "ok:   with ccache on the PATH the host build compiles through it (base dir, no dir hash)"
else
  echo "FAIL: CMake with ccache on the PATH:"; tail -n 5 "$CC_T/on.log" | sed 's/^/      /'; fail=1
fi
if PATH="$CC_T/bin:$PATH" cc_conf "$CC_T/off" -DMSR_CCACHE=OFF && grep -q -- '-- ccache: not used' "$CC_T/off.log" &&
   ! grep -q CCACHE_BASEDIR "$CC_T/off/build.ninja"; then
  echo "ok:   -DMSR_CCACHE=OFF compiles without ccache"
else
  echo "FAIL: CMake with -DMSR_CCACHE=OFF still uses ccache"; fail=1
fi
if cc_conf "$CC_T/none" -DMSR_CCACHE_PROGRAM=MSR_CCACHE_PROGRAM-NOTFOUND &&
   grep -q -- '-- ccache: not used' "$CC_T/none.log" && ! grep -q CCACHE_BASEDIR "$CC_T/none/build.ninja"; then
  echo "ok:   without a ccache program the host build compiles directly"
else
  echo "FAIL: CMake without a ccache program"; tail -n 5 "$CC_T/none.log" | sed 's/^/      /'; fail=1
fi
rm -rf "$CC_T"

# (6) fetch-reference: only https URLs on the allow-list, no redirect to another host, saved
# pages under private/reference/, one SOURCES.md line per URL. A stand-in named curl in PATH
# answers the download, so these tests never touch the network.
for h in 3dbrew.org www.3dbrew.org problemkaputt.de developer.arm.com www.khronos.org \
         registry.khronos.org docs.mesa3d.org man7.org www.kernel.org; do
  grep -qx "$h" docs/reference/ALLOWED-HOSTS || { echo "FAIL: ALLOWED-HOSTS lacks $h"; fail=1; }
done
FR=$FIX/fetch-ref; rm -rf "$FR"; mkdir -p "$FR/tools" "$FR/docs/reference" "$FR/stub"
cp tools/fetch-reference.sh "$FR/tools/fetch-reference.sh"
cp docs/reference/ALLOWED-HOSTS "$FR/docs/reference/ALLOWED-HOSTS"
cp docs/reference/SOURCES.md "$FR/docs/reference/SOURCES.md"
cat >"$FR/stub/curl" <<'STUB'
#!/bin/sh
# Stand-in for curl in tests/tools: writes FAKE_BODY, prints code and redirect.
body=; hdr=; url=
while [ $# -gt 0 ]; do
  case "$1" in
    -o) body=$2; shift 2 ;;
    -D) hdr=$2; shift 2 ;;
    -w|--proto|--max-time) shift 2 ;;
    -*) shift ;;
    *) url=$1; shift ;;
  esac
done
printf '%s\n' "$url" >>"${FAKE_LOG:-/dev/null}"
if [ -n "$hdr" ]; then
  printf 'HTTP/1.1 %s X\r\n' "${FAKE_CODE:-200}" >"$hdr"
  [ -z "${FAKE_REDIRECT:-}" ] || printf 'Location: %s\r\n' "$FAKE_REDIRECT" >>"$hdr"
fi
if [ -n "$body" ]; then printf '%s' "${FAKE_BODY:-}" >"$body"; fi
printf '%s' "${FAKE_CODE:-200}"
if [ -n "${FAKE_REDIRECT:-}" ]; then printf ' %s' "$FAKE_REDIRECT"; fi
printf '\n'
STUB
chmod +x "$FR/stub/curl"

FR_URL=https://www.3dbrew.org/wiki/Test_Page
FR_BODY='<html>saved reference page</html>'
: >"$FR/curl.log"
expect 0 "fetch-reference accepts a host on the list through the stand-in" \
  env PATH="$FR/stub:$PATH" FAKE_LOG="$FR/curl.log" FAKE_CODE=200 FAKE_BODY="$FR_BODY" \
  sh "$FR/tools/fetch-reference.sh" "$FR_URL"
FR_SAVED=$LAST_OUT
if [ -f "$FR/$FR_SAVED" ] && [ "$(cat "$FR/$FR_SAVED")" = "$FR_BODY" ] &&
   printf '%s\n' "$FR_SAVED" | grep -q '^private/reference/www\.3dbrew\.org/'; then
  echo "ok:   fetch-reference saves the page under private/reference/<host>/<file>"
else
  echo "FAIL: fetch-reference saved path/content: [$FR_SAVED]"; fail=1
fi
FR_HASH=$(sha256sum "$FR/$FR_SAVED" | awk '{print $1}')
FR_LINE=$(grep -F "$FR_URL" "$FR/docs/reference/SOURCES.md" || true)
if [ "$(printf '%s\n' "$FR_LINE" | grep -Fc "$FR_URL")" -eq 1 ] &&
   printf '%s\n' "$FR_LINE" | grep -qF "$(date +%Y-%m-%d)" &&
   printf '%s\n' "$FR_LINE" | grep -qF "$FR_HASH"; then
  echo "ok:   fetch-reference appends URL, date and sha256 to SOURCES.md"
else
  echo "FAIL: SOURCES.md line missing URL/date/sha256: [$FR_LINE]"; fail=1
fi

: >"$FR/curl.log"
expect 0 "fetch-reference does not fetch an already listed URL without --refresh" \
  env PATH="$FR/stub:$PATH" FAKE_LOG="$FR/curl.log" FAKE_CODE=200 FAKE_BODY=changed \
  sh "$FR/tools/fetch-reference.sh" "$FR_URL"
if [ "$LAST_OUT" = "$FR_SAVED" ] && [ "$(tr -d ' ' <"$FR/curl.log" | wc -l)" -eq 0 ] &&
   [ "$(grep -Fc "$FR_URL" "$FR/docs/reference/SOURCES.md")" -eq 1 ] &&
   [ "$(cat "$FR/$FR_SAVED")" = "$FR_BODY" ]; then
  echo "ok:   a second fetch of a listed URL adds no line and downloads nothing"
else
  echo "FAIL: second fetch changed something: [$LAST_OUT]"; fail=1
fi

expect 0 "fetch-reference refetches a listed URL only with --refresh" \
  env PATH="$FR/stub:$PATH" FAKE_LOG="$FR/curl.log" FAKE_CODE=200 FAKE_BODY=refreshed \
  sh "$FR/tools/fetch-reference.sh" --refresh "$FR_URL"
FR_HASH=$(sha256sum "$FR/$FR_SAVED" | awk '{print $1}')
if [ "$(cat "$FR/$FR_SAVED")" = refreshed ] &&
   [ "$(grep -Fc "$FR_URL" "$FR/docs/reference/SOURCES.md")" -eq 1 ] &&
   grep -F "$FR_URL" "$FR/docs/reference/SOURCES.md" | grep -qF "$FR_HASH"; then
  echo "ok:   --refresh updates the saved page and its one SOURCES.md line"
else
  echo "FAIL: --refresh did not update page/source line"; fail=1
fi

FR_BEFORE=$(wc -l <"$FR/docs/reference/SOURCES.md" | tr -d ' ')
: >"$FR/curl.log"
expect 1 "fetch-reference refuses a host not on the list" \
  env PATH="$FR/stub:$PATH" FAKE_LOG="$FR/curl.log" \
  sh "$FR/tools/fetch-reference.sh" https://example.org/x
case "$LAST_OUT" in
  *"fetch-reference: STOP host not allowed: example.org"*) echo "ok:   the refusal names the host" ;;
  *) echo "FAIL: disallowed host output: $LAST_OUT"; fail=1 ;;
esac
if [ "$(tr -d ' ' <"$FR/curl.log" | wc -l)" -eq 0 ] &&
   [ "$(wc -l <"$FR/docs/reference/SOURCES.md" | tr -d ' ')" -eq "$FR_BEFORE" ]; then
  echo "ok:   a refused host is never downloaded or listed"
else
  echo "FAIL: a refused host touched the download log or SOURCES.md"; fail=1
fi

expect 1 "fetch-reference refuses http://" \
  env PATH="$FR/stub:$PATH" FAKE_LOG="$FR/curl.log" \
  sh "$FR/tools/fetch-reference.sh" http://www.3dbrew.org/x
[ "$(tr -d ' ' <"$FR/curl.log" | wc -l)" -eq 0 ] && echo "ok:   http:// is refused before any download" ||
  { echo "FAIL: http:// reached the downloader"; fail=1; }

expect 1 "fetch-reference refuses an allowed host only in the path" \
  env PATH="$FR/stub:$PATH" FAKE_LOG="$FR/curl.log" \
  sh "$FR/tools/fetch-reference.sh" "https://example.org/https://www.3dbrew.org/x"
case "$LAST_OUT" in
  *"fetch-reference: STOP host not allowed: example.org"*) echo "ok:   the path does not make a host allowed" ;;
  *) echo "FAIL: path-only host output: $LAST_OUT"; fail=1 ;;
esac
expect 1 "fetch-reference refuses an allowed host only in the query" \
  env PATH="$FR/stub:$PATH" FAKE_LOG="$FR/curl.log" \
  sh "$FR/tools/fetch-reference.sh" "https://example.org/?u=https://www.3dbrew.org/x"
case "$LAST_OUT" in
  *"fetch-reference: STOP host not allowed: example.org"*) echo "ok:   the query does not make a host allowed" ;;
  *) echo "FAIL: query-only host output: $LAST_OUT"; fail=1 ;;
esac

: >"$FR/curl.log"
expect 1 "fetch-reference refuses a redirect to a host not on the list" \
  env PATH="$FR/stub:$PATH" FAKE_LOG="$FR/curl.log" FAKE_CODE=302 \
  FAKE_REDIRECT=https://example.org/elsewhere FAKE_BODY= \
  sh "$FR/tools/fetch-reference.sh" https://www.3dbrew.org/redirect
case "$LAST_OUT" in
  *"fetch-reference: STOP host not allowed: example.org"*) echo "ok:   the redirect refusal names the target host" ;;
  *) echo "FAIL: redirect output: $LAST_OUT"; fail=1 ;;
esac
if [ "$(tr -d ' ' <"$FR/curl.log" | wc -l)" -eq 1 ] &&
   [ "$(wc -l <"$FR/docs/reference/SOURCES.md" | tr -d ' ')" -eq "$FR_BEFORE" ]; then
  echo "ok:   the disallowed redirect is not followed and adds no source line"
else
  echo "FAIL: the redirect target was fetched or listed: $(cat "$FR/curl.log")"; fail=1
fi

# (7) A git hook exports the local environment of its worktree (GIT_DIR, GIT_INDEX_FILE) to
# every test. Running the tools area under those variables must not re-initialise the scratch
# repository; its core.bare and core.worktree stay as they were. The inner run sets
# HOOK_ENV_CHILD=1 so this test does not recurse into itself.
if [ "${HOOK_ENV_CHILD:-0}" != 1 ]; then
  HE=$FIX/hook-env; rm -rf "$HE"; mkdir -p "$HE/main"
  git -C "$HE/main" init -q
  git -C "$HE/main" config user.name test
  git -C "$HE/main" config user.email test@example.com
  git -C "$HE/main" config commit.gpgsign false
  : >"$HE/main/a.txt"
  git -C "$HE/main" add a.txt
  git -C "$HE/main" commit -q -m base
  git -C "$HE/main" worktree add -q -b hook-env "$HE/wt"
  HE_DIR=$(git -C "$HE/wt" rev-parse --absolute-git-dir)
  HE_INDEX=$(git -C "$HE/wt" rev-parse --git-path index)
  cfg_val() { git -C "$HE/main" config --local --get "$1" || echo '<unset>'; }
  bare_before=$(cfg_val core.bare)
  worktree_before=$(cfg_val core.worktree)
  expect 0 "the tools area runs under a linked worktree's hook environment" \
    env GIT_DIR="$HE_DIR" GIT_INDEX_FILE="$HE_INDEX" HOOK_ENV_CHILD=1 sh tests/run.sh tools
  if printf '%s\n' "$LAST_OUT" | grep -qx 'AREA tools: PASS' &&
     printf '%s\n' "$LAST_OUT" | grep -qx 'TESTS: PASS'; then
    :
  else
    echo "FAIL: the tools area under hook variables printed no verdict"; fail=1
  fi
  bare_after=$(cfg_val core.bare)
  worktree_after=$(cfg_val core.worktree)
  if [ "$bare_after" = "$bare_before" ] && [ "$worktree_after" = "$worktree_before" ]; then
    echo "ok:   the scratch repository's core.bare and core.worktree are unchanged"
  else
    echo "FAIL: the scratch repository changed: core.bare $bare_before -> $bare_after, core.worktree $worktree_before -> $worktree_after"; fail=1
  fi
fi

area_done tools
