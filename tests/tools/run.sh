#!/bin/sh
# tests/tools: the gate's stages (guard, preflight, test selection, hooks, driver).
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
ta_case "romtool tools" "tests/romtool/run.sh"
ta_case "romtool tools" "romtool/src/romtool.cpp"
ta_case "$ALLA" "CMakeLists.txt"
ta_case "$ALLA" "README.md"
# The boundary and guest areas exist now; the pica rule still falls back to all present areas.
ta_case "boundary tools" "runtime/shared/boundary.h"
ta_case "boundary tools" "tests/boundary/run.sh"
ta_case "boundary tools" "app/jni/input.h"
ta_case "guest tools" "runtime/guest/loader.cpp"
ta_case "guest tools" "runtime/hle/svc.cpp"
ta_case "guest tools" "tests/guest/run.sh"
ta_case "guest tools" "tools/build-guest.sh"
ta_case "guest tools" "tools/run-guest.sh"
ta_case "$ALLA" "runtime/pica/draw.cpp"
ta_case "$ALLA" "tests/pica/run.sh"
ta_case "$ALLA" "tools/gen-pica-names.py"
if [ "$ta_ok" -eq 1 ]; then
  echo "ok:   the fast stage's area selection fails safe (21 cases)"
else
  echo "FAIL: tools/test-areas.sh selects the wrong areas"; fail=1
fi
# The same mapping with the remaining runtime areas in ALL (as their import tickets will add
# them).
FU=$FIX/test-areas-future; rm -rf "$FU"; mkdir -p "$FU/tools"
sed 's/^ALL="romtool boundary guest tools"/ALL="romtool pica boundary guest tools"/' tools/test-areas.sh >"$FU/tools/test-areas.sh"
taf() { printf '%s\n' "$@" | sh "$FU/tools/test-areas.sh"; }
TAFA="romtool pica boundary guest tools"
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
taf_case "romtool tools" "romtool/src/romtool.cpp"
taf_case "romtool tools" "tests/romtool/run.sh"
taf_case "pica guest tools" "runtime/pica/draw.cpp" "runtime/guest/loader.cpp"
taf_case "tools" ""
taf_case "$TAFA" "CMakeLists.txt"
taf_case "$TAFA" "runtime/other/new.cpp"
if [ "$taf_ok" -eq 1 ]; then
  echo "ok:   the runtime area mapping selects the named area once its ticket adds it (17 cases)"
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
cp tools/preflight.sh tools/test-areas.sh "$PF/tools/"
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
  *"ok:   build (build)"*"ok:   fixture tests"*"ok:   repository guard"*"time  full stage: "*"PREFLIGHT: PASS"*)
    if printf '%s\n' "$LAST_OUT" | grep -Eq 'romtool|pica|builder|guest|boundary|APK|ROM stage'; then
      echo "FAIL: preflight names an area that is not present: $LAST_OUT"; fail=1
    else
      echo "ok:   preflight's full stage builds first and names only present gates"
    fi ;;
  *) echo "FAIL: preflight full stage: $LAST_OUT"; fail=1 ;;
esac
want=$(printf 'cmake:-B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo\ncmake:--build build --parallel\ntests:\nguard')
[ "$(cat "$PF/log")" = "$want" ] || { echo "FAIL: preflight full stage order: $(cat "$PF/log" | tr '\n' ';')"; fail=1; }
printf 'tools/guard-repo.sh\n' >"$PF/paths"
: >"$PF/log"
expect 0 "preflight --fast builds, then runs the mapped areas and the guard" \
  env PATH="$PF/stub:$PATH" PF_LOG="$PF/log" FAST_PATHS="$PF/paths" sh "$PF/tools/preflight.sh" --fast
case "$LAST_OUT" in
  *"ok:   build (build)"*"ok:   fixture tests, areas: $ALLA"*"ok:   repository guard"*"time  fast stage: "*"PREFLIGHT: PASS"*)
    echo "ok:   preflight's fast stage configures no cache twice and takes its areas from the change" ;;
  *) echo "FAIL: preflight --fast: $LAST_OUT"; fail=1 ;;
esac
want=$(printf 'cmake:--build build --parallel\ntests:%s\nguard' "$ALLA")
[ "$(cat "$PF/log")" = "$want" ] || { echo "FAIL: preflight --fast order: $(cat "$PF/log" | tr '\n' ';')"; fail=1; }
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
expect 2 "preflight refuses an unknown argument" sh tools/preflight.sh --bogus
case "$LAST_OUT" in
  "usage: sh tools/preflight.sh [--fast]") echo "ok:   preflight names its usage and exits 2 on a wrong argument" ;;
  *) echo "FAIL: preflight wrong argument: $LAST_OUT"; fail=1 ;;
esac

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

# (7) The loop: run.sh and release.sh against stand-ins for gh, pi and git fetch; no network.
# A commit hook exports a relative GIT_INDEX_FILE; the scratch worktree must not inherit it.
unset GIT_INDEX_FILE GIT_DIR GIT_WORK_TREE GIT_PREFIX
LP=$FIX/loop; rm -rf "$LP"; mkdir -p "$LP/stub" "$LP/states" "$LP/repo/tools/loop"
cp tools/loop/run.sh tools/loop/release.sh tools/loop/prompt.md "$LP/repo/tools/loop/"
REAL_GIT=$(command -v git)
cat >"$LP/stub/git" <<STUB
#!/bin/sh
if [ "\${1:-}" = fetch ]; then
  printf '%s\n' "\$*" >>"\${FAKE_GIT_LOG:?}"
  exit 0
fi
exec "$REAL_GIT" "\$@"
STUB
cat >"$LP/stub/pi" <<'STUB'
#!/bin/sh
printf 'cwd=%s args=%s\n' "$PWD" "$*" >>"${FAKE_PI_LOG:?}"
if [ -n "${FAKE_EVENTS:-}" ]; then cat "$FAKE_EVENTS"; fi
exit "${FAKE_PI_EXIT:-0}"
STUB
cat >"$LP/stub/gh" <<'STUB'
#!/bin/sh
printf '%s\n' "$*" >>"${FAKE_GH_LOG:?}"
case "${1:-} ${2:-}" in
  "issue list")
    case "$*" in
      *"--label ready"*) printf '%s\n' "${FAKE_NEXT_TICKET:-}" ;;
      *"number,body,labels"*)
        if [ -n "${FAKE_ISSUES_JSON:-}" ]; then cat "$FAKE_ISSUES_JSON"; else printf '[]\n'; fi ;;
      *) echo "fake gh: unexpected issue list: $*" >&2; exit 1 ;;
    esac ;;
  "issue view")
    num=$3
    case "$*" in
      *"--json body"*) printf '%s\n' "${FAKE_ISSUE_BODY:-}" ;;
      *"--json labels"*) printf '%s\n' "${FAKE_ISSUE_LABELS:-}" ;;
      *"--json state"*)
        if [ -n "${FAKE_STATE_DIR:-}" ] && [ -f "$FAKE_STATE_DIR/$num" ]; then
          cat "$FAKE_STATE_DIR/$num"
        else
          printf 'OPEN\n'
        fi ;;
      *) echo "fake gh: unexpected issue view: $*" >&2; exit 1 ;;
    esac ;;
  "issue edit"|"issue comment")
    : ;;
  "pr list")
    [ -z "${FAKE_PR_NUMBER:-}" ] || printf '%s\n' "$FAKE_PR_NUMBER" ;;
  *)
    echo "fake gh: unexpected: $*" >&2; exit 1 ;;
esac
STUB
chmod +x "$LP/stub/git" "$LP/stub/pi" "$LP/stub/gh"

git -C "$LP/repo" init -q -b main
git -C "$LP/repo" config user.name test
git -C "$LP/repo" config user.email test@example.com
git -C "$LP/repo" config commit.gpgsign false
git -C "$LP/repo" add .
git -C "$LP/repo" commit -q -m base
LP_MAIN=$(git -C "$LP/repo" rev-parse HEAD)
echo remote-base >"$LP/repo/remote-base.txt"
git -C "$LP/repo" add remote-base.txt
git -C "$LP/repo" commit -q -m remote-base
LP_REMOTE=$(git -C "$LP/repo" rev-parse HEAD)
git -C "$LP/repo" update-ref refs/remotes/origin/main "$LP_REMOTE"
git -C "$LP/repo" reset -q --hard "$LP_MAIN"
printf '[]\n' >"$LP/empty-issues.json"

EV=$LP/events.jsonl
cat >"$EV" <<'JSONL'
{"type":"session","version":3,"id":"x"}
{"type":"message_end","message":{"role":"user","content":"hello"}}
{"type":"message_end","message":{"role":"assistant","usage":{"input":100,"output":10,"cacheRead":20,"cacheWrite":5,"totalTokens":135,"cost":{"input":0.0005,"output":0.001,"cacheRead":0.0002,"cacheWrite":0,"total":0.001}}}}
{"type":"message_end","message":{"role":"assistant","usage":{"input":200,"output":20,"cacheRead":30,"cacheWrite":0,"totalTokens":250,"cost":{"input":0.001,"output":0.0015,"cacheRead":0.0005,"cacheWrite":0,"total":0.002}}}}
{"type":"turn_end","message":{"role":"assistant","usage":{"input":999,"output":99,"cacheRead":99,"cacheWrite":0,"totalTokens":9999,"cost":{"input":9,"output":9,"cacheRead":9,"cacheWrite":0,"total":27}}},"toolResults":[]}
{"type":"agent_end","messages":[{"role":"assistant","usage":{"input":888,"output":88,"cacheRead":88,"cacheWrite":0,"totalTokens":8888,"cost":{"input":8,"output":8,"cacheRead":8,"cacheWrite":0,"total":24}}},{"role":"assistant","usage":{"input":777,"output":77,"cacheRead":77,"cacheWrite":0,"totalTokens":7777,"cost":{"input":7,"output":7,"cacheRead":7,"cacheWrite":0,"total":21}}}],"willRetry":false}
JSONL
: >"$LP/events-empty.jsonl"

loop_run() {
  (cd "$LP/repo" && env PATH="$LP/stub:$PATH" "$@" sh tools/loop/run.sh)
}

: >"$LP/dry-gh.log"; : >"$LP/dry-pi.log"; : >"$LP/dry-git.log"
LP_NEXT=$(printf '7\tTest ticket')
expect 0 "the loop dry run prints the next ticket" \
  loop_run DRY_RUN=1 PI=pi FAKE_NEXT_TICKET="$LP_NEXT" \
  FAKE_GH_LOG="$LP/dry-gh.log" FAKE_PI_LOG="$LP/dry-pi.log" FAKE_GIT_LOG="$LP/dry-git.log" \
  FAKE_ISSUES_JSON="$LP/empty-issues.json" FAKE_STATE_DIR="$LP/states"
case "$LAST_OUT" in
  *"loop: ticket #7: Test ticket"*"dry run: nothing started"*)
    if [ "$(wc -l <"$LP/dry-gh.log" | tr -d ' ')" -eq 1 ] &&
       grep -q -- '--label ready' "$LP/dry-gh.log" &&
       ! grep -Eq 'issue edit|issue comment|pr list' "$LP/dry-gh.log" &&
       [ ! -s "$LP/dry-pi.log" ] && [ ! -s "$LP/dry-git.log" ] &&
       [ ! -e "$LP/repo/runs" ] && [ ! -e "$LP/worktrees" ]; then
      echo "ok:   the dry run starts nothing (no edit, session, fetch or worktree)"
    else echo "FAIL: the dry run touched GitHub, git or the worktree"; fail=1; fi ;;
  *) echo "FAIL: loop dry run output: $LAST_OUT"; fail=1 ;;
esac

: >"$LP/pr-gh.log"; : >"$LP/pr-pi.log"; : >"$LP/pr-git.log"
LP_NEXT=$(printf '8\tSession with PR')
expect 0 "the loop runs one session with stand-ins" \
  loop_run DRY_RUN=0 MAX_TICKETS=1 PI=pi FAKE_NEXT_TICKET="$LP_NEXT" \
  FAKE_GH_LOG="$LP/pr-gh.log" FAKE_PI_LOG="$LP/pr-pi.log" FAKE_GIT_LOG="$LP/pr-git.log" \
  FAKE_ISSUES_JSON="$LP/empty-issues.json" FAKE_STATE_DIR="$LP/states" \
  FAKE_ISSUE_BODY="Ticket body" FAKE_ISSUE_LABELS="" FAKE_PR_NUMBER=41 FAKE_EVENTS="$EV"
LP_PR_RUN=$(ls -d "$LP/repo/runs"/*-8 2>/dev/null | tail -n 1 || true)
lp_ok=1
[ -n "$LP_PR_RUN" ] && [ -f "$LP_PR_RUN/summary.txt" ] || lp_ok=0
if [ -n "$LP_PR_RUN" ] && [ -f "$LP_PR_RUN/summary.txt" ] &&
   grep -qx 'ticket 8' "$LP_PR_RUN/summary.txt" &&
   grep -qx 'branch agent/8-session-with-pr' "$LP_PR_RUN/summary.txt" &&
   grep -qx 'outcome pr #41' "$LP_PR_RUN/summary.txt" &&
   grep -qx 'turns 2' "$LP_PR_RUN/summary.txt" &&
   grep -qx 'input_tokens 300' "$LP_PR_RUN/summary.txt" &&
   grep -qx 'output_tokens 30' "$LP_PR_RUN/summary.txt" &&
   grep -qx 'cache_read_tokens 50' "$LP_PR_RUN/summary.txt" &&
   grep -qx 'cost 0.003' "$LP_PR_RUN/summary.txt"; then :; else
  lp_ok=0; echo "      summary: $(cat "$LP_PR_RUN/summary.txt" 2>/dev/null)"
fi
if [ -n "$LP_PR_RUN" ] && [ ! -e "$LP_PR_RUN/events.jsonl" ] &&
   [ -f "$LP_PR_RUN/events.jsonl.gz" ] &&
   gzip -dc "$LP_PR_RUN/events.jsonl.gz" | cmp -s - "$EV"; then :; else
  lp_ok=0; echo "      events.jsonl was not compressed with gzip"
fi
if grep -qx 'fetch origin' "$LP/pr-git.log" &&
   [ "$(git -C "$LP/worktrees/8" rev-parse HEAD 2>/dev/null)" = "$LP_REMOTE" ] &&
   [ -f "$LP/worktrees/8/remote-base.txt" ] &&
   [ "$(git -C "$LP/worktrees/8" rev-parse --abbrev-ref HEAD 2>/dev/null)" = "agent/8-session-with-pr" ]; then :; else
  lp_ok=0; echo "      worktree did not start from fetched origin/main"
fi
if grep -q 'Closes #<ticket number>' "$LP_PR_RUN/prompt.txt" 2>/dev/null &&
   grep -q 'Ticket body' "$LP_PR_RUN/prompt.txt" 2>/dev/null &&
   grep -Fxq 'issue edit 8 --add-label in-progress --remove-label ready' "$LP/pr-gh.log"; then :; else
  lp_ok=0; echo "      prompt or in-progress label missing"
fi
if [ "$lp_ok" -eq 1 ]; then
  echo "ok:   a session with an open pull request is recorded as pr, with usage sums and compressed events"
else echo "FAIL: the loop's pr session recording"; fail=1; fi
if [ "$(grep -n 'issue list --state open --limit 1000 --json number,body,labels' "$LP/pr-gh.log" | cut -d: -f1)" -lt \
    "$(grep -n 'issue list --state open --label ready' "$LP/pr-gh.log" | cut -d: -f1)" ]; then
  echo "ok:   release.sh runs before the loop picks a ticket"
else echo "FAIL: release.sh did not run before the ticket pick"; fail=1; fi

: >"$LP/blocked-gh.log"; : >"$LP/blocked-pi.log"; : >"$LP/blocked-git.log"
LP_NEXT=$(printf '9\tSession without PR')
expect 0 "the loop records a session without a pull request" \
  loop_run DRY_RUN=0 MAX_TICKETS=1 PI=pi FAKE_NEXT_TICKET="$LP_NEXT" \
  FAKE_GH_LOG="$LP/blocked-gh.log" FAKE_PI_LOG="$LP/blocked-pi.log" FAKE_GIT_LOG="$LP/blocked-git.log" \
  FAKE_ISSUES_JSON="$LP/empty-issues.json" FAKE_STATE_DIR="$LP/states" \
  FAKE_ISSUE_BODY="No PR body" FAKE_ISSUE_LABELS="" FAKE_PR_NUMBER="" FAKE_EVENTS="$LP/events-empty.jsonl"
LP_BLOCKED_RUN=$(ls -d "$LP/repo/runs"/*-9 2>/dev/null | tail -n 1 || true)
if [ -n "$LP_BLOCKED_RUN" ] && [ -f "$LP_BLOCKED_RUN/summary.txt" ] &&
   grep -qx 'outcome blocked' "$LP_BLOCKED_RUN/summary.txt" &&
   grep -q 'issue edit 9 --add-label blocked' "$LP/blocked-gh.log" &&
   grep -q 'issue comment 9 ' "$LP/blocked-gh.log" &&
   grep -q 'issue edit 9 --remove-label in-progress' "$LP/blocked-gh.log"; then
  echo "ok:   a session without a pull request is recorded as blocked and labelled blocked"
else echo "FAIL: blocked session outcome: $(cat "$LP_BLOCKED_RUN/summary.txt" 2>/dev/null)"; fail=1; fi

printf 'CLOSED\n' >"$LP/states/1"
printf 'CLOSED\n' >"$LP/states/2"
printf 'OPEN\n' >"$LP/states/3"
printf 'OPEN\n' >"$LP/states/4"
cat >"$LP/issues.json" <<'JSON'
[
  {"number":101,"body":"Work\n\n## Blocked by #1, #2\n","labels":[]},
  {"number":102,"body":"Work\n\n## Blocked by #3\n","labels":[]},
  {"number":103,"body":"Work\n\nNo blocker line here.\n","labels":[]},
  {"number":104,"body":"Work\n\nBlocked by #1\n","labels":[{"name":"blocked"}]},
  {"number":105,"body":"Work\n\nBlocked by #1\n","labels":[{"name":"ready"}]},
  {"number":106,"body":"Work\n\nBlocked by #1, #4\n","labels":[]}
]
JSON
: >"$LP/release-gh.log"
expect 0 "release.sh runs with the stand-in gh" \
  env PATH="$LP/stub:$PATH" FAKE_GH_LOG="$LP/release-gh.log" \
  FAKE_ISSUES_JSON="$LP/issues.json" FAKE_STATE_DIR="$LP/states" \
  sh tools/loop/release.sh
if grep -Fxq 'issue edit 101 --add-label ready' "$LP/release-gh.log" &&
   ! grep -Eq 'issue edit (102|103|104|105|106) ' "$LP/release-gh.log" &&
   printf '%s\n' "$LAST_OUT" | grep -qx 'release: #101 ready' &&
   ! printf '%s\n' "$LAST_OUT" | grep -q '102\|103\|104\|105\|106'; then
  echo "ok:   release.sh releases closed-blocker tickets, leaves open-blocker, unlabelled-by-line and labelled tickets"
else echo "FAIL: release.sh edits: $(cat "$LP/release-gh.log")"; fail=1; fi

# (8) A git hook exports the local environment of its worktree (GIT_DIR, GIT_INDEX_FILE) to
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
