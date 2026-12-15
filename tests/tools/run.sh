#!/bin/sh
# tests/tools: the gate's stages (guard, preflight, test selection, hooks, driver).
# Run by tests/run.sh, or alone: sh tests/tools/run.sh
. "$(dirname "$0")/../lib.sh"

ROOT=$PWD
FIX=$(cd "$FIX" && pwd)
guard_run() { (cd "$1" && sh "$ROOT/tools/guard-repo.sh"); }

# (1) The guard: a clean checkout passes; a staged file named like a dump is refused, and so is
# a staged file under the dump drop folder.
GR=$FIX/guard-clean; rm -rf "$GR"; mkdir -p "$GR"; git -C "$GR" init -q
expect 0 "guard accepts a clean checkout" guard_run "$GR"
case "$LAST_OUT" in
  "GUARD: ok") echo "ok:   the guard prints its ok verdict" ;;
  *) echo "FAIL: guard clean output: $LAST_OUT"; fail=1 ;;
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
printf '%s\n' "$*" >>"${IH_LOG:?}"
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
[ "$(cat "$IH/log" 2>/dev/null)" = "--fast" ] || ih_ok=0
if [ "$ih_ok" -eq 1 ]; then
  echo "ok:   install-hooks writes executable hooks and a commit runs preflight --fast"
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

# (4) The fast stage's selection fails safe, and the area lists agree: tools/test-areas.sh,
# tests/run.sh and the directories tests/<area>/run.sh.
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
ta_case "romtool tools" "tests/romtool/run.sh"
ta_case "romtool tools" "romtool/src/romtool.cpp"
ta_case "romtool tools" "CMakeLists.txt"
ta_case "$ALLA" "README.md"
if [ "$ta_ok" -eq 1 ]; then
  echo "ok:   the fast stage's area selection fails safe (10 cases)"
else
  echo "FAIL: tools/test-areas.sh selects the wrong areas"; fail=1
fi
drv=$(sed -n 's/^ALL="\(.*\)"$/\1/p' tests/run.sh)
dirs=$(for d in tests/*/run.sh; do a=${d#tests/}; a=${a%/run.sh}; echo "$a"; done | sort | tr '\n' ' ')
sorted=$(printf '%s\n' $ALLA | sort | tr '\n' ' ')
if [ -n "$drv" ] && [ "$ALLA" = "$drv" ] && [ "$dirs" = "$sorted" ]; then
  echo "ok:   test-areas.sh, tests/run.sh and tests/*/run.sh name the same $(printf '%s\n' $ALLA | wc -l) areas"
else
  echo "FAIL: the areas differ: test-areas.sh [$ALLA], tests/run.sh [$drv], directories [$dirs]"; fail=1
fi

# (5) preflight's two stages in a scratch checkout with stub gate scripts: the full stage runs all
# present areas and the guard, the fast stage runs the mapped areas and the guard, and its verdict
# names no area that is not present.
PF=$FIX/preflight; rm -rf "$PF"; mkdir -p "$PF/tools" "$PF/tests"
cp tools/preflight.sh tools/test-areas.sh "$PF/tools/"
cat >"$PF/tests/run.sh" <<'STUB'
#!/bin/sh
set -eu
printf 'args:%s\n' "$*" >>"${PF_LOG:?}"
echo "AREA stub: PASS"
echo "TESTS: PASS"
STUB
cat >"$PF/tools/guard-repo.sh" <<'STUB'
#!/bin/sh
echo "GUARD: ok"
STUB
chmod +x "$PF/tests/run.sh" "$PF/tools/guard-repo.sh"
: >"$PF/log"
expect 0 "preflight full stage runs the present areas and the guard" env PF_LOG="$PF/log" sh "$PF/tools/preflight.sh"
case "$LAST_OUT" in
  *"ok:   fixture tests"*"ok:   repository guard"*"time  full stage: "*"PREFLIGHT: PASS"*)
    if printf '%s\n' "$LAST_OUT" | grep -Eq 'romtool|pica|builder|guest|boundary|APK|ROM stage'; then
      echo "FAIL: preflight names an area that is not present: $LAST_OUT"; fail=1
    else
      echo "ok:   preflight's full stage prints its verdict and names only present areas"
    fi ;;
  *) echo "FAIL: preflight full stage: $LAST_OUT"; fail=1 ;;
esac
[ "$(cat "$PF/log")" = "args:" ] || { echo "FAIL: preflight full stage did not run tests/run.sh without area names: $(cat "$PF/log")"; fail=1; }
printf 'tools/guard-repo.sh\n' >"$PF/paths"
: >"$PF/log"
expect 0 "preflight --fast runs the mapped areas and the guard" env PF_LOG="$PF/log" FAST_PATHS="$PF/paths" sh "$PF/tools/preflight.sh" --fast
case "$LAST_OUT" in
  *"ok:   fixture tests, areas: $ALLA"*"ok:   repository guard"*"time  fast stage: "*"PREFLIGHT: PASS"*)
    echo "ok:   preflight's fast stage takes its areas from the change and prints its verdict" ;;
  *) echo "FAIL: preflight --fast: $LAST_OUT"; fail=1 ;;
esac
[ "$(cat "$PF/log")" = "args:$ALLA" ] || { echo "FAIL: preflight --fast did not run the mapped areas: $(cat "$PF/log")"; fail=1; }
expect 2 "preflight refuses an unknown argument" sh tools/preflight.sh --bogus
case "$LAST_OUT" in
  "usage: sh tools/preflight.sh [--fast]") echo "ok:   preflight names its usage and exits 2 on a wrong argument" ;;
  *) echo "FAIL: preflight wrong argument: $LAST_OUT"; fail=1 ;;
esac

area_done tools
