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
if [ "$ta_ok" -eq 1 ]; then
  echo "ok:   the fast stage's area selection fails safe (21 cases)"
else
  echo "FAIL: tools/test-areas.sh selects the wrong areas"; fail=1
fi
# The same mapping in a scratch copy of tools/test-areas.sh with the present ALL list.
FU=$FIX/test-areas-future; rm -rf "$FU"; mkdir -p "$FU/tools"
sed 's/^ALL="romtool pica boundary guest tools"/ALL="romtool pica boundary guest tools"/' tools/test-areas.sh >"$FU/tools/test-areas.sh"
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

# (7) The loop's driver against stand-ins for gh, git fetch/push and the sandbox; no network.
# A commit hook exports a relative GIT_INDEX_FILE; the scratch clones must not inherit it.
unset GIT_INDEX_FILE GIT_DIR GIT_WORK_TREE GIT_PREFIX
LP=$FIX/loop; rm -rf "$LP"; mkdir -p "$LP/stub" "$LP/states" "$LP/repo/tools/loop" "$LP/import"
cp tools/loop/run.sh tools/loop/release.sh tools/loop/prompt.md tools/loop/review.md \
  tools/loop/rework.md tools/loop/review-hints.sh tools/loop/publish-check.py \
  tools/loop/plan.md tools/loop/plan-check.py tools/loop/stop-line.sh tools/loop/milestone.sh \
  tools/loop/report.py tools/loop/retro.md tools/loop/start.sh "$LP/repo/tools/loop/"
for s in tdd diagnosing-bugs codebase-design code-review to-tickets retro writing-for-agents; do
  mkdir -p "$LP/skills/$s"; echo "The skill $s" >"$LP/skills/$s/SKILL.md"
done
REAL_GIT=$(command -v git)
# The driver's own traffic with GitHub is `git fetch` and `git push`; its local fetches start
# with an option (-C, -c) and run for real.
cat >"$LP/stub/git" <<STUB
#!/bin/sh
case "\${1:-}" in
  fetch) printf '%s\n' "\$*" >>"\${FAKE_LOG:?}/git"; exit 0 ;;
  push) printf '%s\n' "\$*" >>"\${FAKE_LOG:?}/git"
    for a in "\$@"; do :; done
    "$REAL_GIT" log -1 --format=%s "\${a%%:*}" >"\$FAKE_LOG/pushed"
    # FAKE_MOVE_MAIN: somebody else's merge arrives with the fetch after the push.
    [ -z "\${FAKE_MOVE_MAIN:-}" ] || "$REAL_GIT" update-ref refs/remotes/origin/main HEAD
    exit 0 ;;
esac
exec "$REAL_GIT" "\$@"
STUB
# The sandbox: a session is a script, run in the clone with $OUT for /out. $FAKE_SESSION does
# the work, $FAKE_REWORK repairs; review n gives word n of $FAKE_VERDICTS (default: pass).
cat >"$LP/stub/sandbox.sh" <<'STUB'
#!/bin/sh
set -eu
printf '%s\n' "$*" | head -n 1 >>"$FAKE_LOG/sandbox"
tree=$1 OUT=""; shift
while [ "$1" != -- ]; do
  case "$1" in
    --out) OUT=$2; shift 2 ;;
    --ro) [ "$3" != /in ] || export IN="$2"; shift 3 ;;
    *) shift ;;
  esac
done
shift
export OUT
cd "$tree"
case "$1" in
  pi) case "$OUT" in
        *-review/out)
          echo x >>"$FAKE_LOG/reviews"
          n=$(wc -l <"$FAKE_LOG/reviews")
          v=$(echo "${FAKE_VERDICTS:-pass}" | cut -d ' ' -f "$n")
          if [ -n "$v" ] && [ "$v" != silent ]; then echo "$v" >"$OUT/verdict"; echo "Reason $n" >"$OUT/review.md"; fi ;;
        *-rework/out) sh "$FAKE_REWORK" ;;
        *-retro/out) ls -R "$IN" >"$FAKE_LOG/in-retro"; echo "Vorschlag eins" >"$OUT/retro.md" ;;
        *-plan/out) echo x >>"$FAKE_LOG/plans"; sh "$FAKE_PLAN" ;;
        *) if [ -n "${FAKE_SESSION:-}" ]; then sh "$FAKE_SESSION"; fi ;;
      esac
      if [ -n "${FAKE_EVENTS:-}" ]; then cat "$FAKE_EVENTS"; fi ;;
  git) shift 5; exec git bundle create -q "$OUT/branch.bundle" "$@" ;;
  sh) if [ "$2" = -c ]; then  # the game
        echo x >>"$FAKE_LOG/plays"
        [ ! -f next-stop ] || FAKE_STOP=$(cat next-stop)
        printf '%s\n' "${FAKE_BUILD:-GUEST BUILD: PASS build/guest/guest}" "guest: enter" "${FAKE_STOP:-}"
        exit 3
      fi
      git log -1 --format=%s >>"$FAKE_LOG/preflight"
      # FAKE_RED: the subject of the one commit that is not green.
      [ "$(git log -1 --format=%s)" != "${FAKE_RED:-}" ] || { echo "PREFLIGHT: FAIL"; exit 1; }
      printf '%s\n' "${FAKE_PREFLIGHT:-PREFLIGHT: PASS}" ;;
esac
STUB
cat >"$LP/stub/gh" <<'STUB'
#!/bin/sh
printf '%s\n' "$*" >>"${FAKE_LOG:?}/gh"
next=""
for a in "$@"; do
  [ "$next" != 1 ] || cat "$a" >>"$FAKE_LOG/public"
  next=""; [ "$a" != --body-file ] || next=1
done
case "${1:-} ${2:-}" in
  "repo view") echo owner ;;
  "issue list")
    case "$*" in
      *"number,title,author,labels,milestone"*)
        if [ -s "$FAKE_LOG/created" ]; then printf '%s\n' "${FAKE_READY_AFTER:-[]}"
        else printf '%s\n' "${FAKE_READY:-[]}"; fi ;;
      *"--state all"*) cat "$FAKE_TICKETS" ;;
      *"number,body,labels,author,milestone"*)
        if [ -n "${FAKE_ISSUES_JSON:-}" ]; then cat "$FAKE_ISSUES_JSON"; else printf '[]\n'; fi ;;
      *) echo "fake gh: unexpected issue list: $*" >&2; exit 1 ;;
    esac ;;
  "issue view")
    num=$3
    case "$*" in
      *"--json body,comments"*)
        if [ -n "${FAKE_LONG:-}" ]; then
          head -c "$FAKE_LONG" /dev/zero | tr '\0' x | jq -Rs '{body: ., comments: []}'; exit 0
        fi
        printf '%s\n' '{"body":"Ticket body","comments":[
          {"author":{"login":"owner"},"body":"Owner comment"},
          {"author":{"login":"stranger"},"body":"Stranger comment"}]}' ;;
      *"--json state"*)
        if [ -n "${FAKE_STATE_DIR:-}" ] && [ -f "$FAKE_STATE_DIR/$num" ]; then
          cat "$FAKE_STATE_DIR/$num"
        else
          printf 'OPEN\n'
        fi ;;
      *) echo "fake gh: unexpected issue view: $*" >&2; exit 1 ;;
    esac ;;
  "issue edit"|"issue comment"|"pr create"|"pr comment") : ;;
  "issue create")
    echo x >>"$FAKE_LOG/created"
    echo "https://github.com/owner/repo/issues/$((199 + $(wc -l <"$FAKE_LOG/created")))" ;;
  "pr merge") exit "${FAKE_MERGE_EXIT:-0}" ;;
  "pr list") echo 41 ;;
  *)
    echo "fake gh: unexpected: $*" >&2; exit 1 ;;
esac
STUB
chmod +x "$LP/stub/git" "$LP/stub/gh"

git -C "$LP/repo" init -q -b main
git -C "$LP/repo" config user.name test
git -C "$LP/repo" config user.email test@example.com
git -C "$LP/repo" config commit.gpgsign false
echo runs/ >"$LP/repo/.gitignore"
git -C "$LP/repo" add .
git -C "$LP/repo" commit -q -m base
LP_MAIN=$(git -C "$LP/repo" rev-parse HEAD)
echo remote-base >"$LP/repo/remote-base.txt"
echo rules >"$LP/repo/AGENTS.md"
mkdir -p "$LP/repo/tests/area"; echo old >"$LP/repo/tests/area/t_old.c"
git -C "$LP/repo" add remote-base.txt AGENTS.md tests
git -C "$LP/repo" commit -q -m remote-base
git -C "$LP/repo" update-ref refs/remotes/origin/main HEAD
LP_REMOTE=$(git -C "$LP/repo" rev-parse HEAD)
git -C "$LP/repo" reset -q --hard "$LP_MAIN"
# A stand-in for the game image: 4 KiB that no program holds.
python3 -c 'import hashlib,sys
sys.stdout.buffer.write(b"".join(hashlib.sha256(b"image %d" % i).digest() for i in range(128)))' >"$LP/import/code.elf"
IMAGE_WORDS=$(python3 -c 'import struct,sys
print(", ".join("0x%08x" % w for w in struct.unpack("<4I", open(sys.argv[1], "rb").read()[1001:1017])))' "$LP/import/code.elf")

EV=$LP/events.jsonl
cat >"$EV" <<'JSONL'
{"type":"session","version":3,"id":"x"}
{"type":"message_end","message":{"role":"user","content":"hello"}}
{"type":"message_end","message":{"role":"assistant","usage":{"input":100,"output":10,"cacheRead":20,"cacheWrite":5,"totalTokens":135,"cost":{"input":0.0005,"output":0.001,"cacheRead":0.0002,"cacheWrite":0,"total":0.001}}}}
{"type":"message_end","message":{"role":"assistant","usage":{"input":200,"output":20,"cacheRead":30,"cacheWrite":0,"totalTokens":250,"cost":{"input":0.001,"output":0.0015,"cacheRead":0.0005,"cacheWrite":0,"total":0.002}}}}
{"type":"turn_end","message":{"role":"assistant","usage":{"input":999,"output":99,"cacheRead":99,"cacheWrite":0,"totalTokens":9999,"cost":{"input":9,"output":9,"cacheRead":9,"cacheWrite":0,"total":27}}},"toolResults":[]}
{"type":"agent_end","messages":[{"role":"assistant","usage":{"input":888,"output":88,"cacheRead":88,"cacheWrite":0,"totalTokens":8888,"cost":{"input":8,"output":8,"cacheRead":8,"cacheWrite":0,"total":24}}},{"role":"assistant","usage":{"input":777,"output":77,"cacheRead":77,"cacheWrite":0,"totalTokens":7777,"cost":{"input":7,"output":7,"cacheRead":7,"cacheWrite":0,"total":21}}}],"willRetry":false}
JSONL

# ready <number> <title> [author]: what GitHub answers for the label `ready`.
ready() { printf '[{"number":%s,"title":"%s","author":{"login":"%s"},"labels":[{"name":"ready"}],"milestone":null}]' "$1" "$2" "${3:-owner}"; }
# loop_run <case> <VAR=value...>: one call of the driver; its logs are $LP/<case>/{gh,git,...}.
loop_run() {
  LOG=$LP/$1; shift
  mkdir -p "$LOG"; : >"$LOG/created"; : >"$LOG/plans"; : >"$LOG/plays"
  : >"$LOG/reviews"; : >"$LOG/gh"; : >"$LOG/git"; : >"$LOG/sandbox"; : >"$LOG/preflight"; : >"$LOG/public"
  (cd "$LP/repo" && env PATH="$LP/stub:$PATH" FAKE_LOG="$LOG" SANDBOX="$LP/stub/sandbox.sh" \
    IMPORT="$LP/import" OKARINA= SKILLS="$LP/skills" RETRY_WAITS= NET_WAITS= FAKE_STATE_DIR="$LP/states" MERGE_WAIT=0 PLAN=0 DRY_RUN=0 MAX_TICKETS=1 "$@" \
    sh tools/loop/run.sh)
}
# last_run <ticket>: the directory of its latest run.
last_run() { ls -d "$LP/repo/runs"/*-"$1" 2>/dev/null | tail -n 1; }
# check <label> <command...>: one condition on what a case left behind.
check() {
  label=$1; shift
  if "$@"; then echo "ok:   $label"; else echo "FAIL: $label"; fail=1; fi
}
has() { grep -Fq -- "$2" "$1"; }
lacks() { ! grep -Fq -- "$2" "$1"; }
no_pr() { [ ! -s "$LP/$1/git" ] || lacks "$LP/$1/git" push; }

expect 0 "the loop dry run prints the next ticket" \
  loop_run dry DRY_RUN=1 FAKE_READY="$(ready 7 'Test ticket')"
case "$LAST_OUT" in
  *"loop: ticket #7: Test ticket"*"dry run: nothing started"*)
    if ! grep -Eq 'issue edit|issue comment|pr ' "$LP/dry/gh" && [ ! -s "$LP/dry/sandbox" ] &&
       [ ! -s "$LP/dry/git" ] && [ ! -e "$LP/repo/runs" ] && [ ! -e "$LP/worktrees" ]; then
      echo "ok:   the dry run starts nothing (no edit, session, fetch or clone)"
    else echo "FAIL: the dry run touched GitHub, git or the clones"; fail=1; fi ;;
  *) echo "FAIL: loop dry run output: $LAST_OUT"; fail=1 ;;
esac

expect 0 "the loop runs with a stranger's ready ticket" \
  loop_run stranger FAKE_READY="$(ready 6 'Do this' stranger)"
check "a ticket by anyone but the owner is never started" test ! -s "$LP/stranger/sandbox"

cat >"$LP/session-pr" <<'S'
echo work >work.txt; git add work.txt; git commit -q -m "Add the work"
echo pr >"$OUT/outcome"; echo "The title" >"$OUT/title"; echo "Change, evidence, risk" >"$OUT/body.md"
mkdir -p private/reference/host; echo page >private/reference/host/page
ln -s /etc/passwd private/reference/host/link
S
expect 0 "the loop runs one session with stand-ins" \
  loop_run pr FAKE_READY="$(ready 8 'Session with PR')" FAKE_SESSION="$LP/session-pr" FAKE_EVENTS="$EV"
R=$(last_run 8)
check "a session with a pull request is recorded with the usage of every session and their sum" \
  sh -c 'printf "%s\n" "ticket 8" "branch agent/8-session-with-pr" "outcome pr #41" "verdict pass" \
    "rework 0" "protected no" "merged no" "verdicts pass,pass" "turns 6" "input_tokens 900" \
    "output_tokens 90" "cache_read_tokens 150" "cost 0.009" "session 1-work seconds [0-9]* exit 0 turns 2 cost 0.003" \
    "session 2-review seconds [0-9]* exit 0 turns 2 cost 0.003" |
    while IFS= read -r l; do grep -qx "$l" "$1" || exit 1; done' _ "$R/summary.txt"
check "the session's events are kept compressed" \
  sh -c '[ ! -e "$1/events.jsonl" ] && gzip -dc "$1/events.jsonl.gz" | cmp -s - "$2"' _ "$R/1-work" "$EV"
check "the driver fetches, tests the session's commit and pushes its branch" \
  sh -c 'grep -qx "fetch --prune origin" "$1/git" && grep -qx "Add the work" "$1/preflight" &&
    grep -q "^push .*refs/loop/.*:refs/heads/agent/8-session-with-pr$" "$1/git"' _ "$LP/pr"
check "the pull request carries the session's title and text and closes the ticket" \
  sh -c 'grep -q "pr create --head agent/8-session-with-pr --base main --title The title" "$1/gh" &&
    grep -qx "Closes #8" "$1/public" && grep -q "Change, evidence, risk" "$1/public"' _ "$LP/pr"
check "the prompt holds the ticket and the owner's comment, not a stranger's" \
  sh -c 'grep -q "Ticket body" "$1" && grep -q "Owner comment" "$1" && ! grep -q "Stranger" "$1"' _ "$R/1-work/prompt.txt"
check "the clones and the loop's ref are gone after the pull request" \
  sh -c '[ -z "$(ls "$1")" ] && [ -z "$(git -C "$2" for-each-ref refs/loop)" ]' _ "$LP/worktrees" "$LP/repo"
check "a page the session saved is kept, a link in its place is not" \
  sh -c '[ -f "$1/page" ] && [ ! -e "$1/link" ] && [ ! -L "$1/link" ]' _ "$LP/repo/private/reference/host"
check "release.sh runs before the loop picks a ticket" \
  sh -c '[ "$(grep -n "number,body,labels,author" "$1" | cut -d: -f1)" -lt "$(grep -n "title,author,labels,milestone" "$1" | head -n 1 | cut -d: -f1)" ]' \
  _ "$LP/pr/gh"
check "each kind of session gets its skills, and no other" \
  sh -c 'grep -q -- "--skill /skills/tdd --skill /skills/diagnosing-bugs --skill /skills/codebase-design --mode" "$1/sandbox" &&
    grep -q -- "--ro $2/code-review /skills/code-review --net\|--no-skills .*--skill /skills/code-review --mode" "$1/sandbox" &&
    ! grep -q "/skills/retro\|/skills/to-tickets" "$1/sandbox"' _ "$LP/pr" "$LP/skills"

check "the reviewer gets the rules, the ticket and the pull request's text" \
  sh -c 'grep -q "/out/verdict" "$1" && grep -q "Ticket body" "$1" && grep -q "Change, evidence, risk" "$1"' \
  _ "$R/2-review/prompt.txt"
check "the verdict is posted and the maintainer merges: the switch is off" \
  sh -c 'grep -q "Review by the loop: pass" "$1/public" && grep -q "merge switch is off" "$1/public" &&
    ! grep -q "pr merge" "$1/gh" && ! grep -q "needs-human" "$1/gh"' _ "$LP/pr"

# The lists of lines a reviewer must settle, on a change with one line of each kind.
cat >"$LP/session-hints" <<'S'
mkdir -p runtime docs/titles
cat >runtime/x.cpp <<'C'
constexpr unsigned kSite = 0x00123458u;
// The names are the 3dbrew table.
// As round 214 decided.
constexpr unsigned kSize = 0x00400000;
constexpr unsigned kHeap = 0x14000000, kMask = 0x0FFF0FFF;
C
echo "site 0x00123458" >docs/titles/t.md
git add -A
S
cat "$LP/session-pr" >>"$LP/session-hints"
expect 0 "the loop runs a change with suspicious lines" \
  loop_run hints FAKE_READY="$(ready 37 'Hints')" FAKE_SESSION="$LP/session-hints"
check "the reviewer gets the address, the source and the leftover, with file and line" \
  sh -c 'grep -q "runtime/x.cpp:1: constexpr" "$1" && grep -q "runtime/x.cpp:2: // The names" "$1" &&
    grep -q "runtime/x.cpp:3: // As round" "$1" && grep -q "addresses of a game (1)" "$1"' _ "$(last_run 37)/2-review/prompt.txt"
check "and the memory address, but no mask or small size" \
  sh -c 'grep -q "runtime/x.cpp:5: constexpr" "$1" && grep -q "Memory addresses and sizes (1)" "$1"' \
  _ "$(last_run 37)/2-review/prompt.txt"

# The reviewer's verdicts, the repairs and the merge.
cat >"$LP/rework" <<'S'
git log -1 --format=%s >>"$FAKE_LOG/rework"; echo more >>work.txt; git commit -qam "Repair"
echo pr >"$OUT/outcome"; echo "New title" >"$OUT/title"; echo "New text" >"$OUT/body.md"
S
# reviewed <case> <ticket> <VAR=value...>: one ticket whose work session ends as a pull request.
reviewed() {
  c=$1 t=$2; shift 2
  expect 0 "the loop runs the case '$c'" loop_run "$c" FAKE_READY="$(ready "$t" "Case $t")" \
    FAKE_SESSION="$LP/session-pr" FAKE_REWORK="$LP/rework" "$@"
  R=$(last_run "$t")
}
merged() { grep -q "pr merge 41 --squash --match-head-commit" "$LP/$1/gh"; }
not_merged() { ! grep -q "pr merge" "$LP/$1/gh"; }
to_maintainer() { grep -q "issue edit $2 --add-label needs-human --remove-label in-progress" "$LP/$1/gh"; }

reviewed on 20 MERGE=1
check "with the switch on, a passed pull request is merged at the tested commit" merged on
check "and its ticket is not handed to the maintainer" lacks "$LP/on/gh" needs-human
check "and the merge is recorded" grep -qx "merged yes" "$R/summary.txt"

reviewed fixed 21 MERGE=1 FAKE_VERDICTS="fix pass pass"
check "a fix starts a repair on the same commits, then two reviews pass it" \
  sh -c 'grep -qx "Add the work" "$1/rework" && grep -qx "verdicts fix,pass,pass" "$2/summary.txt" &&
    grep -qx "rework 1" "$2/summary.txt"' _ "$LP/fixed" "$R"
check "the repaired commits are tested before they are merged" grep -qx Repair "$LP/fixed/preflight"
check "the repair sees the review, and the next reviewer sees it too" \
  sh -c 'grep -q "Reason 1" "$1/3-rework/prompt.txt" && grep -q "Reason 1" "$1/4-review/prompt.txt"' _ "$R"
check "the pull request has the repaired text, and is merged" \
  sh -c 'grep -q "pr create .*--title New title" "$1/gh" && grep -q "New text" "$1/public" && grep -q "pr merge" "$1/gh"' _ "$LP/fixed"

reviewed second 35 MERGE=1 FAKE_VERDICTS="pass human"
check "one pass alone merges nothing" not_merged second
check "and the second reviewer is not told of the first one's pass" lacks "$R/3-review/prompt.txt" "Reason 1"
reviewed reset 36 MERGE=1 FAKE_VERDICTS="pass fix pass fix pass human"
check "a pass from before a repair does not count after it" \
  sh -c 'grep -qx "verdicts pass,fix,pass,fix,pass,human" "$1/summary.txt" && ! grep -q "pr merge" "$2/gh"' _ "$R" "$LP/reset"

reviewed limit 22 MERGE=1 FAKE_VERDICTS="fix fix fix pass"
check "after two repairs the ticket goes to the maintainer, unmerged" \
  sh -c 'grep -qx "verdicts fix,fix,fix" "$1/summary.txt" && grep -qx "rework 2" "$1/summary.txt" &&
    grep -q "Faults are left after 2 repair" "$2/public"' _ "$R" "$LP/limit"
check "and is not merged" not_merged limit
check "and is labelled" to_maintainer limit 22

for v in human silent PASS; do
  reviewed "v-$v" 23 MERGE=1 FAKE_VERDICTS="$v"
  check "the verdict '$v' is not merged" not_merged "v-$v"
  check "the verdict '$v' goes to the maintainer, with a pull request" \
    sh -c 'grep -q "issue edit 23 --add-label needs-human" "$1/gh" && grep -q "pr create" "$1/gh"' _ "$LP/v-$v"
done

echo 'echo blocked >"$OUT/outcome"; echo "Point 1 cannot be done" >"$OUT/body.md"' >"$LP/rework-blocked"
reviewed giveup 24 MERGE=1 FAKE_VERDICTS="fix pass" FAKE_REWORK="$LP/rework-blocked"
check "a repair that gives up goes to the maintainer with its reason" \
  sh -c 'grep -q "Point 1 cannot be done" "$1/public" && ! grep -q "pr merge" "$1/gh" && [ "$(wc -l <"$1/reviews")" -eq 1 ]' _ "$LP/giveup"
check "and is labelled" to_maintainer giveup 24

echo 'echo red >red.txt; git add red.txt; git commit -qm Red; echo pr >"$OUT/outcome"; echo t >"$OUT/body.md"' >"$LP/rework-red"
reviewed redfix 25 MERGE=1 FAKE_VERDICTS="fix pass" FAKE_REWORK="$LP/rework-red" FAKE_RED=Red
check "a repair that is not green is not pushed; the tested commits before it are" \
  sh -c '[ "$(cat "$1/pushed")" = "Add the work" ] && ! grep -q "pr merge" "$1/gh"' _ "$LP/redfix"

# protect <case> <ticket> <shell text>: a session that also does <shell text> before its commit.
protect() {
  { echo "$3"; cat "$LP/session-pr"; } | sed 's/git add work.txt/git add -A/' >"$LP/session-$1"
  reviewed "$1" "$2" MERGE=1 FAKE_SESSION="$LP/session-$1"
  check "$4" sh -c 'grep -q "protected files changed" "$1/public" && ! grep -q "pr merge" "$1/gh" &&
    grep -q "add-label needs-human" "$1/gh"' _ "$LP/$1"
}
protect prules 26 'echo x >>AGENTS.md' "a change to AGENTS.md is never merged by the driver"
protect phosts 27 'mkdir -p docs/reference; echo x >docs/reference/ALLOWED-HOSTS' "nor one to the allow-list"
protect ploop 28 'echo x >>tools/loop/release.sh' "nor one to the loop"
protect pgate 29 'echo x >tools/preflight.sh' "nor one to a gate script"
protect pmove 30 'git mv tools/loop/release.sh other.sh' "nor one that moves a protected file away"
protect ptest 31 'git rm -q tests/area/t_old.c' "nor one that deletes a test"

reviewed noreview 32 MERGE=1 FAKE_MERGE_EXIT=1
check "a merge GitHub refuses goes to the maintainer" \
  sh -c 'grep -q "The merge failed" "$1/public" && grep -qx "merged no" "$2/summary.txt"' _ "$LP/noreview" "$R"
check "and is labelled" to_maintainer noreview 32

reviewed moved 33 MERGE=1 FAKE_MOVE_MAIN=1
check "nothing is merged when main moved since the tests" \
  sh -c 'grep -q "origin/main moved" "$1/public" && ! grep -q "pr merge" "$1/gh"' _ "$LP/moved"
git -C "$LP/repo" update-ref refs/remotes/origin/main "$LP_REMOTE"

expect 1 "a merge switch that is neither 0 nor 1 stops the loop" \
  loop_run badswitch MERGE=yes FAKE_READY="$(ready 34 'Bad switch')"

git -C "$LP/repo" update-ref refs/remotes/origin/agent/8-session-with-pr "$LP_MAIN"
expect 0 "the loop runs a ticket again" \
  loop_run again FAKE_READY="$(ready 8 'Session with PR')" FAKE_SESSION="$LP/session-pr"
check "a second attempt gets its own branch name" has "$LP/again/git" ":refs/heads/agent/8-session-with-pr-2"

expect 0 "the loop records a session without an outcome" \
  loop_run silent FAKE_READY="$(ready 9 'Session without outcome')"
check "a session without an outcome is blocked, with a comment" \
  sh -c 'grep -qx "outcome blocked" "$1/summary.txt" && grep -q "ended without an outcome" "$2/public" &&
    grep -q "issue edit 9 --add-label blocked --remove-label in-progress" "$2/gh"' _ "$(last_run 9)" "$LP/silent"

# A prompt longer than one argument may be: the stand-in gh repeats the ticket's text.
expect 0 "the loop runs a ticket with a very long text" \
  loop_run long FAKE_READY="$(ready 38 'Long')" FAKE_LONG=200000 FAKE_SESSION="$LP/session-pr"
check "the session gets it as a file" \
  sh -c 'grep -q "Read the file /in/prompt.txt" "$1/sandbox" && grep -q "outcome pr" "$2/summary.txt" &&
    [ "$(wc -c <"$2/in/prompt.txt")" -gt 120000 ]' _ "$LP/long" "$(last_run 38)"

cat >"$LP/session-human" <<'S'
echo needs-human >"$OUT/outcome"; echo "The page X is missing" >"$OUT/body.md"
S
expect 0 "the loop records a session that needs the maintainer" \
  loop_run human FAKE_READY="$(ready 10 'Needs a page')" FAKE_SESSION="$LP/session-human"
check "its reason is posted and the label set" \
  sh -c 'grep -q "The page X is missing" "$1/public" && grep -q "issue edit 10 --add-label needs-human" "$1/gh"' _ "$LP/human"

# What must never go out.
cat >"$LP/session-leak" <<S
echo "{ $IMAGE_WORDS }" >t.c; git add t.c; git commit -q -m one; git rm -q t.c; git commit -q -m two
echo x >x; git add x; git commit -q -m three; echo pr >"\$OUT/outcome"; echo body >"\$OUT/body.md"
S
expect 0 "the loop handles a commit with bytes of the image" \
  loop_run leak FAKE_READY="$(ready 11 'Leak')" FAKE_SESSION="$LP/session-leak"
check "bytes of the image stop the push, even when a later commit removes them" no_pr leak
check "such a ticket goes to the maintainer" has "$LP/leak/gh" "issue edit 11 --add-label needs-human"

cat >"$LP/session-leak-text" <<S
echo blocked >"\$OUT/outcome"; echo "I saw $IMAGE_WORDS" >"\$OUT/body.md"
S
expect 0 "the loop handles a reason with bytes of the image" \
  loop_run leaktext FAKE_READY="$(ready 12 'Leak in text')" FAKE_SESSION="$LP/session-leak-text"
check "a reason with bytes of the image is not posted" lacks "$LP/leaktext/public" "I saw"

echo "a secret of this machine" >"$LP/secret"
cat >"$LP/session-link" <<S
echo blocked >"\$OUT/outcome"; ln -s "$LP/secret" "\$OUT/body.md"
S
expect 0 "the loop handles a link in place of the text" \
  loop_run link FAKE_READY="$(ready 13 'Link')" FAKE_SESSION="$LP/session-link"
check "a link in /out is not followed" lacks "$LP/link/public" "a secret"

for verdict in "PREFLIGHT: FAIL" "PREFLIGHT: PASS (skipped: x — not checked, not green)"; do
  expect 0 "the loop handles '$verdict' on the fresh clone" \
    loop_run red FAKE_READY="$(ready 14 'Red')" FAKE_SESSION="$LP/session-pr" FAKE_PREFLIGHT="$verdict" \
    FAKE_REWORK="$LP/rework"
  check "'$verdict' is not pushed and blocks the ticket" \
    sh -c '! grep -q push "$1/git" && grep -q "issue edit 14 --add-label blocked" "$1/gh"' _ "$LP/red"
done

(flock 9; loop_run locked FAKE_READY="$(ready 15 'Locked')" >"$LP/locked.out" 2>&1 || true) 9>"$LP/repo/runs/.lock"
check "a second loop does not start" \
  sh -c 'grep -q "STOP another loop is running" "$1/locked.out" && [ ! -s "$1/locked/sandbox" ]' _ "$LP"

expect 1 "the loop stops without the game image" \
  loop_run noimage IMPORT="$LP/none" FAKE_READY="$(ready 16 'No image')"
check "and names what is missing" sh -c 'case "$1" in *"STOP no imported game image"*) ;; *) exit 1 ;; esac' _ "$LAST_OUT"

# The planner: what stops the game, and what an empty list starts.
ARB="guest: STOP unimplemented svc 0x21 CreateAddressArbiter at site 0x00113fe0"
ticket_json() { # ticket_json <number> <state> <title> <body> [label]
  jq -n --argjson n "$1" --arg s "$2" --arg t "$3" --arg b "$4" --arg l "${5:-}" \
    '{number:$n,state:$s,title:$t,body:$b,author:{login:"owner"},labels:(if $l == "" then [] else [{name:$l}] end)}'
}
{ ticket_json 28 OPEN "Import map" "CreateAddressArbiter and everything else" needs-human
  ticket_json 18 OPEN "Threads and arbiter" "Switch \`CreateAddressArbiter\` on."
  ticket_json 17 CLOSED "Kernel memory" "done"; } | jq -s . >"$LP/covered.json"
jq 'map(select(.number != 18))' "$LP/covered.json" >"$LP/open.json"
jq '. + [{number:19,state:"OPEN",title:"Waits",body:"x",author:{login:"owner"},labels:[{name:"in-progress"}]}]' \
  "$LP/covered.json" >"$LP/waiting.json"

# proposal <file> <title> <more text>: a script line that writes one valid proposal.
proposal() {
  cat <<S
mkdir -p "\$OUT/tickets"; cat >"\$OUT/tickets/$1.md" <<'T'
# $2

## Source
The files runtime/hle/svc_handles.cpp at the reference commit, and the line the game ended with.

## What comes
The address arbiter: create, signal, wait with and without a time limit. ${4:-}

## What stays out
Every other kernel call and every service.

$3

## Done when
\`cmake --build build && sh tests/run.sh guest\` is green with no skipped tests.
T
S
}
{ echo 'cat "$IN/stop.txt" >"$FAKE_LOG/in-stop"; cat "$IN/tickets.md" >"$FAKE_LOG/in-tickets"; cat "$IN/map.md" >"$FAKE_LOG/in-map"'
  proposal 1 "Add the address arbiter" "" "The rest is proposal 2."
  proposal 2 "Add the second part of it" "## Blocked by proposal 1"
  proposal 3 "Change the loop for it" "" "Also edit tools/loop/run.sh."
  proposal 4 "A fourth ticket too many" ""; } >"$LP/plan-good"

# planned <case> <VAR=value...>: one call of the driver with the planner on and a clean history.
planned() {
  c=$1; shift
  rm -f "$LP/repo/runs/"*.tsv "$LP/repo/runs/asked.txt"
  expect 0 "the loop runs the case '$c'" loop_run "$c" PLAN=1 FAKE_STOP="$ARB" FAKE_PLAN="$LP/plan-good" "$@"
}
planned covered FAKE_TICKETS="$LP/covered.json" FAKE_READY="$(ready 40 'Work')" FAKE_SESSION="$LP/session-pr"
check "a line an open ticket names starts no planner, and the work goes on" \
  sh -c '[ ! -s "$1/plans" ] && [ "$(wc -l <"$1/plays")" -eq 1 ] && grep -q "pr create" "$1/gh"' _ "$LP/covered"
expect 0 "the loop runs again on the same main" loop_run samemain PLAN=1 FAKE_STOP="$ARB" FAKE_TICKETS="$LP/covered.json" \
  FAKE_READY="$(ready 41 'Work')" FAKE_SESSION="$LP/session-pr"
check "the game starts once per state of main" test ! -s "$LP/samemain/plays"

planned newline FAKE_TICKETS="$LP/open.json" FAKE_READY="$(ready 42 'Work')" FAKE_READY_AFTER="$(ready 200 'Add the address arbiter')" \
  FAKE_SESSION="$LP/session-pr"
check "a line no ticket names starts the planner; the import map does not count as one" \
  test "$(wc -l <"$LP/newline/plans")" -eq 1
check "the planner gets the line without its call site, the tickets and the map" \
  sh -c '[ "$(cat "$1/in-stop")" = "guest: STOP unimplemented svc 0x21 CreateAddressArbiter" ] &&
    grep -q "#17 Kernel memory" "$1/in-tickets" && ! grep -q "Import map" "$1/in-tickets" && grep -q "everything else" "$1/in-map"' \
  _ "$LP/newline"
check "at most three tickets are created" test "$(grep -c 'issue create' "$LP/newline/gh")" -eq 3
check "the first is ready, the second waits for it, the third changes the loop and waits for the maintainer" \
  sh -c 'grep -q "title Add the address arbiter .*--label planned --label ready" "$1/gh" &&
    grep "title Add the second part" "$1/gh" | grep -q -- "--label planned$" && grep -q "## Blocked by #200" "$1/public" &&
    grep -q "title Change the loop for it .*--label planned --label needs-human" "$1/gh"' _ "$LP/newline"
check "each ticket has its whole text" \
  test "$(grep -c '^The address arbiter: create' "$LP/newline/public")" -eq 3
check "a text names another proposal by its title, not by a number nobody knows" \
  sh -c 'grep -q "The rest is \"Add the second part of it\"\." "$1" && ! grep -q "proposal [0-9]" "$1"' _ "$LP/newline/public"
check "the loop takes a new ticket at once" grep -q "issue edit 200 --add-label in-progress" "$LP/newline/gh"
expect 0 "the loop runs again with the same line" loop_run sameline PLAN=1 FAKE_STOP="$ARB" FAKE_TICKETS="$LP/open.json" \
  FAKE_PLAN="$LP/plan-good" FAKE_READY="$(ready 43 'Work')" FAKE_SESSION="$LP/session-pr"
check "the same line on the same main is not planned twice" test ! -s "$LP/sameline/plans"

planned empty FAKE_TICKETS="$LP/covered.json"
check "an empty list starts the planner too" test "$(wc -l <"$LP/empty/plans")" -eq 1
planned wait FAKE_TICKETS="$LP/waiting.json"
check "but not while a pull request waits for its merge" test ! -s "$LP/wait/plans"

echo 'echo 17 >"$OUT/covered"; mkdir -p "$OUT/tickets"; ln -s /etc/passwd "$OUT/tickets/1.md"' >"$LP/plan-bad"
planned badplan FAKE_TICKETS="$LP/open.json" FAKE_PLAN="$LP/plan-bad"
check "a link is no proposal, and a closed ticket covers nothing" \
  sh -c '[ ! -s "$1/created" ] && [ ! -e "$2/runs/covered.tsv" ]' _ "$LP/badplan" "$LP/repo"
echo 'echo 18 >"$OUT/covered"' >"$LP/plan-covered"
planned told FAKE_STOP="guest: STOP something else" FAKE_TICKETS="$LP/covered.json" FAKE_PLAN="$LP/plan-covered"
rm -f "$LP/repo/runs/asked.txt"
expect 0 "the loop runs after the planner named a ticket" loop_run told2 PLAN=1 FAKE_STOP=x FAKE_TICKETS="$LP/covered.json" \
  FAKE_PLAN="$LP/plan-covered" FAKE_READY="$(ready 44 'Work')" FAKE_SESSION="$LP/session-pr"
check "a ticket the planner named covers the line from then on" test ! -s "$LP/told2/plans"

sed "s/site, /&/; s/^The address arbiter.*/{ $IMAGE_WORDS }/" "$LP/plan-good" >"$LP/plan-leak"
planned leakplan FAKE_TICKETS="$LP/open.json" FAKE_PLAN="$LP/plan-leak"
check "a proposal with bytes of the image is not created, nor one that waits for it" test ! -s "$LP/leakplan/created"

main_now=$(git -C "$LP/repo" rev-parse refs/remotes/origin/main)
for i in 1 2 3; do printf 'c%s\tt\tguest: STOP x\n' "$i"; done >"$LP/repo/runs/frontier.tsv"
printf '%s\tt\tguest: STOP x\n' "$main_now" >>"$LP/repo/runs/frontier.tsv"
expect 1 "the loop stops without progress" loop_run stall PLAN=1 STALL_LIMIT=3 FAKE_TICKETS="$LP/covered.json" \
  FAKE_READY="$(ready 45 'Work')"
check "and says so before it starts a session" \
  sh -c 'case "$1" in *"STOP no progress: 3 more states"*) [ ! -s "$2/sandbox" ] ;; *) exit 1 ;; esac' _ "$LAST_OUT" "$LP/stall"
expect 0 "one state less goes on" loop_run nostall PLAN=1 STALL_LIMIT=4 FAKE_TICKETS="$LP/covered.json" \
  FAKE_STOP=x FAKE_PLAN="$LP/plan-covered" FAKE_READY="$(ready 45 'Work')" FAKE_SESSION="$LP/session-pr"
rm -f "$LP/repo/runs/"*.tsv
expect 1 "the loop stops when main does not build" loop_run nobuild PLAN=1 FAKE_BUILD="GUEST BUILD: FAIL" \
  FAKE_TICKETS="$LP/covered.json" FAKE_READY="$(ready 46 'Work')"
rm -f "$LP/repo/runs/"*.tsv "$LP/repo/runs/asked.txt"

# Commits that are not green get a repair, and a model API that fails is asked again.
cat >"$LP/session-red" <<'S'
echo red >red.txt; git add red.txt; git commit -qm Red; echo pr >"$OUT/outcome"; echo t >"$OUT/title"; echo body >"$OUT/body.md"
S
expect 0 "the loop runs a session whose commits are red" \
  loop_run redwork FAKE_READY="$(ready 47 'Red work')" FAKE_SESSION="$LP/session-red" FAKE_REWORK="$LP/rework-blocked" FAKE_RED=Red
cat >"$LP/rework-add" <<'S'
echo more >more.txt; git add more.txt; git commit -qm "Make it green"
echo pr >"$OUT/outcome"; echo t2 >"$OUT/title"; echo body2 >"$OUT/body.md"
S
expect 0 "the loop runs it with a repair that helps" \
  loop_run redfixed FAKE_READY="$(ready 48 'Red work')" FAKE_SESSION="$LP/session-red" FAKE_REWORK="$LP/rework-add" FAKE_RED=Red
R=$(last_run 48)
check "the repair gets the end of the driver's log, and its green commits are reviewed and pushed" \
  sh -c 'grep -q "    PREFLIGHT: FAIL" "$1/2-rework/prompt.txt" && grep -qx "verdicts pass,pass" "$1/summary.txt" &&
    grep -qx "rework 1" "$1/summary.txt" && [ "$(cat "$2/pushed")" = "Make it green" ]' _ "$R" "$LP/redfixed"
check "a repair that fails blocks the ticket, unpushed" \
  sh -c '! grep -q push "$1/git" && grep -q "issue edit 47 --add-label blocked" "$1/gh"' _ "$LP/redwork"

printf '%s\n' '{"type":"message_end","message":{"role":"assistant","stopReason":"error","errorMessage":"503"}}' >"$LP/api-down"
cat >"$LP/session-api" <<'S'
echo x >>"$FAKE_LOG/tries"
[ "$(wc -l <"$FAKE_LOG/tries")" -gt 2 ] || { echo half >half.txt; cat "$FAKE_LOG/../api-down"; exit 0; }
[ ! -e half.txt ] || exit 9
S
cat "$LP/session-pr" >>"$LP/session-api"
expect 0 "the loop runs while the model API fails twice" \
  loop_run api RETRY_WAITS="0 0 0" FAKE_READY="$(ready 49 'API')" FAKE_SESSION="$LP/session-api"
check "the third try, in a new clone, does the work" \
  sh -c '[ "$(wc -l <"$1/tries")" -eq 3 ] && grep -q "^outcome pr" "$2/summary.txt"' _ "$LP/api" "$(last_run 49)"
expect 1 "the loop stops when the model API never answers" \
  loop_run apidown RETRY_WAITS="0" FAKE_READY="$(ready 50 'API')" FAKE_EVENTS="$LP/api-down"
check "and gives the ticket back" has "$LP/apidown/gh" "issue edit 50 --add-label ready --remove-label in-progress"
{ cat "$EV"; cat "$LP/api-down"; } >"$LP/api-half"
expect 0 "the loop goes on after a session that broke off twice" \
  loop_run apihalf RETRY_WAITS="0 0 0" FAKE_READY="$(ready 51 'API')" FAKE_EVENTS="$LP/api-half"
check "such a session is tried once more, then its ticket is blocked" \
  sh -c '[ "$(grep -c "^session" "$1/summary.txt")" -eq 2 ] && grep -qx "outcome blocked" "$1/summary.txt"' _ "$(last_run 51)"

# A milestone, with a GitHub that remembers (fake-gh.py) and real branches in a bare repository.
MS=$FIX/milestone; rm -rf "$MS"; mkdir -p "$MS/gh" "$MS/bin" "$MS/log"
printf '#!/bin/sh\nexec python3 -I "%s/tests/tools/fake-gh.py" "$@"\n' "$ROOT" >"$MS/bin/gh"; chmod +x "$MS/bin/gh"
git -C "$LP/repo" update-ref -d refs/remotes/origin/agent/8-session-with-pr
git clone -q --bare "$LP/repo" "$MS/gh/origin.git"
git clone -q "$MS/gh/origin.git" "$MS/repo"
git -C "$MS/repo" config user.name test; git -C "$MS/repo" config user.email test@example.com
issue() { # issue <number> <title> <body> <milestone or null> <label or empty>
  jq -n --argjson n "$1" --arg t "$2" --arg b "$3" --argjson m "$4" --arg l "$5" \
    '{number:$n,title:$t,body:$b,state:"OPEN",author:{login:"owner"},comments:[],
      milestone:(if $m then {number:$m} else null end),labels:(if $l == "" then [] else [{name:$l}] end)}'
}
{ issue 5 "Outside every milestone" "x" null ready
  issue 18 "Threads and arbiter" "Switch CreateAddressArbiter on." 1 ready
  issue 19 "Services" "## Blocked by #18" 1 ""
  issue 22 "A renderer part" "x" 2 ready
  issue 23 "Blocked elsewhere" "## Blocked by #18" 2 ""
  issue 28 "Import map" "everything" null needs-human; } | jq -s '{issues: ., prs: [], milestones: [
  {number:1,title:"Kernel calls",state:"open",description:"The kernel.\n\nGoal: the run ends with /^guest: STOP GetServiceHandle/\r\n"},
  {number:2,title:"Renderer",state:"open",description:"Goal: tickets"},
  {number:3,title:"Later",state:"open",description:"Not cut yet."}]}' >"$MS/gh/state.json"
# The work of #19 gets the game past the arbiter. Every session notes what its origin/main has.
cat >"$MS/work" <<'S'
n=$(git branch --show-current | sed 's/agent\/\([0-9]*\)-.*/\1/')
echo "$n: $(git ls-tree --name-only origin/main | grep '^work-' | tr '\n' ' ')" >>"$FAKE_LOG/bases"
echo "$n" >"work-$n.txt"; [ "$n" != 19 ] || echo "guest: STOP GetServiceHandle 'APT:U'" >next-stop
git add .; git commit -q -m "Work on $n"
echo pr >"$OUT/outcome"; echo "Title $n" >"$OUT/title"; echo "Change, evidence, risk" >"$OUT/body.md"
S
{ echo 'cp "$IN/milestone.md" "$FAKE_LOG/in-milestone"'; proposal 1 "Add the missing kernel call" ""; } >"$MS/plan"
# mile <case> [milestone] <VAR=value...>: one call of start.sh.
mile() {
  M=$MS/log/$1 which=""; shift
  case "${1:-}" in [0-9]*) which=$1; shift ;; esac
  mkdir -p "$M"; : >"$M/reviews"; : >"$MS/gh/log"
  (cd "$MS/repo" && env PATH="$MS/bin:$PATH" FAKE_GH="$MS/gh" FAKE_LOG="$M" SANDBOX="$LP/stub/sandbox.sh" IMPORT="$LP/import" \
    OKARINA= SKILLS="$LP/skills" RETRY_WAITS= NET_WAITS= MERGE_WAIT=0 NO_INHIBIT=1 FAKE_SESSION="$MS/work" FAKE_PLAN="$MS/plan" \
    FAKE_STOP="$ARB" FAKE_EVENTS="$EV" "$@" sh tools/loop/start.sh $which)
}
state() { jq -e "$1" "$MS/gh/state.json" >/dev/null; }
report_of() { ls "$MS/repo/runs/reports/"*-milestone-"$1".md | tail -n 1; }
on_branch() { git -C "$MS/gh/origin.git" ls-tree --name-only "$1" | grep -qx "$2"; }

MS_MAIN=$(git -C "$MS/gh/origin.git" rev-parse main)
expect 0 "start.sh works through the first milestone" mile first
check "its tickets are done in order, each on the work before it, with the planned one last" \
  sh -c 'printf "%s\n" "18: " "19: work-18.txt " "29: work-18.txt work-19.txt " | sed "s/^29/$2/" | cmp -s - "$1"' \
  _ "$MS/log/first/bases" "$(tail -n 1 "$MS/log/first/bases" | cut -d: -f1)"
check "they are closed, though nothing reached main" \
  state '[.issues[] | select(.milestone.number == 1) | .state] == ["CLOSED","CLOSED","CLOSED"]'
check "the driver merged into the milestone's branch only" \
  sh -c '[ "$(git -C "$1/gh/origin.git" rev-parse main)" = "$2" ]' _ "$MS" "$MS_MAIN"
check "and the branch holds the work" on_branch milestone/1-kernel-calls work-19.txt
check "a ready ticket outside the milestone is left alone, and so is one of another" \
  state '[.issues[] | select(.number == 5 or .number == 22 or .number == 23) | .state + (.labels | map(.name) | join(","))] == ["OPENready","OPENready","OPEN"]'
check "the planner was asked once, for this milestone, and its ticket belongs to it" \
  sh -c '[ "$(wc -l <"$1/plans")" -eq 1 ] && grep -q "^# Kernel calls" "$1/in-milestone" && grep -q "#19 Services (OPEN)" "$1/in-milestone"' _ "$MS/log/first"
check "one pull request to main is open and names the tickets and the goal" \
  state '[.prs[] | select(.base == "main")] | length == 1 and (.[0] | .state == "OPEN" and .head == "milestone/1-kernel-calls"
    and (.body | contains("- #18 Threads") and contains("GetServiceHandle") and contains("nobody reviewed the sum")))'
R1=$(report_of 1)
check "the report says in German what is done, what it cost and what to do" \
  sh -c 'grep -q "Kernel calls: fertig" "$1" && grep -q "3 erledigt, 0 offen" "$1" && grep -q "mergen" "$1" && grep -q "^| #18 Threads" "$1" &&
    grep -q "zuletzt mit: .guest: STOP GetServiceHandle" "$1" && grep -q "Kosten: 0.0[0-9] USD" "$1" && grep -q "Vorschlag eins" "$1"' _ "$R1"
check "the last session got the report, the reviews and the events" \
  sh -c 'grep -q "report.md" "$1" && grep -q "review.md" "$1" && grep -q "1-work.events.jsonl.gz" "$1"' _ "$MS/log/first/in-retro"
check "the report is not published" sh -c '! grep -rq "erledigt" "$1"' _ "$MS/gh/state.json"

expect 0 "a second start waits for the merge" mile second
check "and starts nothing" sh -c 'case "$1" in *"waits for your merge"*) [ ! -e "$2/sandbox" ] ;; *) exit 1 ;; esac' _ "$LAST_OUT" "$MS/log/second"
FAKE_GH=$MS/gh "$MS/bin/gh" pr merge "$(jq '.prs[] | select(.base == "main") | .number' "$MS/gh/state.json")" --merge x

expect 0 "after the merge the next milestone starts" mile third FAKE_VERDICTS="human pass pass"
check "the merged one is closed on the way" state '.milestones[0].state == "closed"'
check "a goal that is the tickets needs no run of the game, and nothing is planned" \
  sh -c '[ ! -e "$1/plays" ] && [ ! -e "$1/plans" ]' _ "$MS/log/third"
check "a ticket without a pass is not merged; the loop does the rest and stops" \
  state '[.issues[] | select(.milestone.number == 2) | .state + (.labels | map(.name) | join(","))] == ["OPENneeds-human","CLOSED"]'
check "the report says what waits for the maintainer" \
  sh -c 'grep -q "Renderer: angehalten" "$1" && grep -q "#22 A renderer part.*braucht dich" "$1" && grep -q "Urteil der Prüfer: human" "$1"' _ "$(report_of 2)"
check "no pull request to main is opened before the end" state '[.prs[] | select(.base == "main")] | length == 1'

# The maintainer merges the pull request; meanwhile main moves.
FAKE_GH=$MS/gh "$MS/bin/gh" pr merge "$(jq '.prs[] | select(.head | startswith("agent/22")) | .number' "$MS/gh/state.json")" --squash
git clone -q "$MS/gh/origin.git" "$MS/else"; echo x >"$MS/else/main-moved.txt"
git -C "$MS/else" add .; git -C "$MS/else" -c user.name=x -c user.email=x@example.com commit -qm moved; git -C "$MS/else" push -q origin main
expect 0 "the next start goes on from there" mile fourth
check "the ticket behind the maintainer's merge is closed" state '.issues[] | select(.number == 22) | .state == "CLOSED" and .labels == []'
check "main is merged into the milestone's branch" on_branch milestone/2-renderer main-moved.txt
check "and its pull request is open" state '[.prs[] | select(.base == "main" and .state == "OPEN")] | length == 1'

expect 1 "a milestone without a goal does not start" mile nogoal 3
check "and says what is missing" sh -c 'case "$1" in *"has no line '"'Goal: ...'"'"*) ;; *) exit 1 ;; esac' _ "$LAST_OUT"
expect 1 "nor one that does not exist" mile none 9
expect 2 "start.sh refuses an argument that is no number" mile word 7x

# A driver that died: one ticket in progress with a pull request, one without. And a stop by hand.
jq '.milestones += [{number:4,title:"Crash",state:"open",description:"Goal: tickets"}]
  | .issues += [.issues[0] | .number = 91, .number = 92 | .milestone = {number:4} | .labels = [{name:"in-progress"}]]
  | .prs += [{number:93,title:"t",body:"b",head:"agent/91-x",base:"milestone/4-crash",state:"OPEN",comments:[]}]' \
  "$MS/gh/state.json" >"$MS/s" && mv "$MS/s" "$MS/gh/state.json"
touch "$MS/repo/runs/STOP"
expect 0 "a start after a crash, with runs/STOP" mile crash 4
check "a ticket left in progress starts again, or waits with its pull request" \
  state '[.issues[] | select(.milestone.number == 4) | .labels[0].name] == ["needs-human","ready"]'
check "runs/STOP ends the loop before a ticket, once, with a report" \
  sh -c '[ ! -e "$1/repo/runs/STOP" ] && [ ! -e "$1/log/crash/sandbox" ] && grep -q "Warum angehalten:.*runs/STOP" "$2"' _ "$MS" "$(report_of 4)"

# plan-check.py on its own: each refusal.
mkdir -p "$LP/p"
refused() { # refused <label> <text in the reason> <sed script on a good proposal>
  rm -f "$LP/p/"*; OUT=$LP/p sh -c "$(proposal 1 'Add the address arbiter' '')"; mv "$LP/p/tickets/1.md" "$LP/p/1.md"; rmdir "$LP/p/tickets"
  sed -i "$3" "$LP/p/1.md"
  got=$(python3 -I tools/loop/plan-check.py "$LP/p" "$LP/covered.json" 2>&1)
  case "$got" in *"$2"*) echo "ok:   plan-check $1" ;; *) echo "FAIL: plan-check $1: $got"; fail=1 ;; esac
}
refused "accepts a good proposal" '"title": "Add the address arbiter"' ''
refused "refuses a title that exists, whatever its case" "has this title already" '1s/.*/# THREADS, and Arbiter/'
refused "refuses a closed ticket's title" "has this title already" '1s/.*/# Kernel memory/'
refused "refuses a file without a title" "the first line is not a title" '1d'
refused "refuses a proposal without its limits" "'## What stays out' is missing" '/^## What stays out/d'
refused "refuses a proposal without a check command" "no check command" 's/`cmake.*`/It/'
refused "refuses an unknown blocker" "#999, which is no ticket" 's/^## What comes/## Blocked by #999\n\n&/'
refused "refuses a blocker that was not accepted" "proposal 2, which was not accepted" 's/^## What comes/## Blocked by proposal 2\n\n&/'

stop_line() { printf '%b' "$1" >"$LP/run.log"; sh tools/loop/stop-line.sh "$LP/run.log" "$2"; }
check "stop-line cuts the call site" test "$(stop_line "a\n$ARB\n" 3)" = "guest: STOP unimplemented svc 0x21 CreateAddressArbiter"
check "stop-line cuts the frame" test "$(stop_line "pica: STOP blend 7 frame 12\n" 3)" = "pica: STOP blend 7"
check "stop-line names a run without a STOP line" test "$(stop_line "guest: enter\n" 137)" = "no STOP line, exit 137: guest: enter"

printf 'CLOSED\n' >"$LP/states/1"
printf 'CLOSED\n' >"$LP/states/2"
printf 'OPEN\n' >"$LP/states/3"
printf 'OPEN\n' >"$LP/states/4"
cat >"$LP/issues.json" <<'JSON'
[
  {"number":101,"author":{"login":"owner"},"body":"Work\n\n## Blocked by #1, #2\n","labels":[]},
  {"number":102,"author":{"login":"owner"},"body":"Work\n\n## Blocked by #3\n","labels":[]},
  {"number":103,"author":{"login":"owner"},"body":"Work\n\nNo blocker line here.\n","labels":[]},
  {"number":104,"author":{"login":"owner"},"body":"Work\n\nBlocked by #1\n","labels":[{"name":"blocked"}]},
  {"number":105,"author":{"login":"owner"},"body":"Work\n\nBlocked by #1\n","labels":[{"name":"ready"}]},
  {"number":106,"author":{"login":"owner"},"body":"Work\n\nBlocked by #1, #4\n","labels":[]},
  {"number":107,"author":{"login":"stranger"},"body":"Work\n\nBlocked by #1\n","labels":[]}
]
JSON
mkdir -p "$LP/release"
expect 0 "release.sh runs with the stand-in gh" \
  env PATH="$LP/stub:$PATH" FAKE_LOG="$LP/release" \
  FAKE_ISSUES_JSON="$LP/issues.json" FAKE_STATE_DIR="$LP/states" \
  sh tools/loop/release.sh
if grep -Fxq 'issue edit 101 --add-label ready' "$LP/release/gh" &&
   ! grep -Eq 'issue edit (102|103|104|105|106|107) ' "$LP/release/gh" &&
   printf '%s\n' "$LAST_OUT" | grep -qx 'release: #101 ready' &&
   ! printf '%s\n' "$LAST_OUT" | grep -q '102\|103\|104\|105\|106\|107'; then
  echo "ok:   release.sh releases the owner's closed-blocker tickets and leaves every other one"
else echo "FAIL: release.sh edits: $(cat "$LP/release/gh")"; fail=1; fi

# (7b) The check of what becomes public, on its own.
publish_check() { printf '%b\n' "$1" | python3 -I tools/loop/publish-check.py "$LP/import/code.elf"; }
expect 0 "publish-check passes ordinary text and zeros" \
  publish_check "+  set(g, 0x234, 0x00400000);\n+0x00000000, 0x00000000, 0x00000000, 0x00000000"
expect 1 "publish-check refuses four words of the image" publish_check "+{ $IMAGE_WORDS }"
expect 1 "publish-check refuses them one per line" publish_check "+$(echo "$IMAGE_WORDS" | sed 's/, /,\\n+/g')"
expect 1 "publish-check refuses a hex string of the image" \
  publish_check "+$(python3 -c 'import sys; print(open(sys.argv[1], "rb").read()[77:97].hex(" "))' "$LP/import/code.elf")"
check "and does not print the bytes" sh -c 'case "$1" in *"PUBLISH: STOP 16 bytes"*) ;; *) exit 1 ;; esac' _ "$LAST_OUT"
expect 1 "publish-check refuses a binary file" publish_check "Binary files /dev/null and b/x.png differ"
blob=$(printf 'a\0b' | git hash-object --stdin)
printf '100644 blob %s\tx.bin\n' "$blob" >"$LP/public-files"
binary() { # binary <blob> <more lines before the last one>
  printf 'diff --git a/x.bin b/x.bin\nnew file mode 100644\nindex %040d..%s\n%bBinary files /dev/null and b/x.bin differ\n' 0 "$1" "${2:-}" |
    python3 -I tools/loop/publish-check.py "$LP/import/code.elf" "$LP/public-files"
}
expect 0 "publish-check passes a binary file that is public already" binary "$blob"
expect 1 "but no other one" binary "$(echo other | git hash-object --stdin)"
expect 1 "nor one whose index line is not git's own" binary "$blob" "x\n"
expect 0 "publish-check passes a removed line, which is public already" publish_check "-{ $IMAGE_WORDS }"

# (7c) The sandbox itself, for real. The model API is a small server here.
SB=$FIX/sandbox; rm -rf "$SB"; mkdir -p "$SB/tree" "$SB/out" "$SB/pi" "$SB/ro"; echo fact >"$SB/ro/fact"
echo '{"deepseek":{"type":"api_key","key":"test-key-0001"}}' >"$SB/pi/auth.json"
echo '{"defaultProvider":"deepseek","defaultModel":"m","packages":["npm:x"]}' >"$SB/pi/settings.json"
box() { PI_HOME="$SB/pi" sh tools/loop/sandbox.sh "$@"; }
expect 5 "the sandbox returns the command's exit code" box "$SB/tree" -- sh -c 'exit 5'
mkfifo "$SB/open"
expect 0 "the sandbox's command gets no input that never ends" \
  sh -c 'exec timeout 10 sh tools/loop/sandbox.sh "$1" -- cat <>"$2"' _ "$SB/tree" "$SB/open"
expect 0 "the sandbox writes its tree and /out" \
  box --out "$SB/out" "$SB/tree" -- sh -c 'echo a >a && echo b >/out/b'
check "and both are there afterwards" test -f "$SB/tree/a" -a -f "$SB/out/b"
expect 0 "the sandbox hides what lies next to the tree and in the home directory" \
  box "$SB/tree" -- sh -c '[ "$(ls -A ..)" = tree ] && [ ! -e "$HOME/.config" ] && [ ! -e "$HOME/.ssh" ]'
expect 0 "the sandbox keeps --ro read-only" \
  box --ro "$SB/ro" /run/fact "$SB/tree" -- sh -c 'grep -q fact /run/fact/fact && ! touch /run/fact/x 2>/dev/null'
expect 0 "the sandbox has no network without --net" \
  box "$SB/tree" -- python3 -c 'import os; assert os.listdir("/sys/class/net") == ["lo"] if os.path.isdir("/sys/class/net") else open("/proc/net/dev").read().count(":") == 1'

cat >"$SB/api.py" <<'PY'
import http.server, json, sys
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"])).decode()
        out = f"{self.path} {self.headers['Authorization']} {body}".encode()
        open(sys.argv[1] + ".log", "wb").write(out)
        self.send_response(200); self.end_headers(); self.wfile.write(b"streamed answer")
s = http.server.HTTPServer(("127.0.0.1", 0), H)
open(sys.argv[1] + ".tmp", "w").write(str(s.server_port))
import os; os.rename(sys.argv[1] + ".tmp", sys.argv[1])
s.serve_forever()
PY
python3 "$SB/api.py" "$SB/port" & api=$!
i=0; while [ ! -f "$SB/port" ] && [ "$i" -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
expect 0 "a session reaches the model API and nothing that is not listed" \
  env MODEL_UPSTREAM="http://127.0.0.1:$(cat "$SB/port")" PI_HOME="$SB/pi" \
  sh tools/loop/sandbox.sh --net "$SB/tree" -- sh -c '
    [ "$(curl -sS -d question -H "Authorization: Bearer mine" http://127.0.0.1:3128/model/chat/completions)" = "streamed answer" ] || exit 11
    ! curl -sSf -d x http://127.0.0.1:3128/model/other 2>/dev/null || exit 12
    ! curl -sS https://github.com 2>/dev/null || exit 13
    ! grep -rq "test-key-0001" "$HOME/.pi" /proc/self/environ || exit 14
    ! grep -q "packages" "$HOME/.pi/agent/settings.json" || exit 15'
kill "$api" 2>/dev/null || true
check "the proxy adds the key outside the sandbox" \
  sh -c '[ "$(cat "$1")" = "/chat/completions Bearer test-key-0001 question" ]' _ "$SB/port.log"
check "the proxy names the refused host" \
  sh -c 'case "$1" in *"netproxy: STOP host not allowed: '"'github.com:443'"'"*) ;; *) exit 1 ;; esac' _ "$LAST_OUT"
check "a tunnel needs a listed host and port 443" python3 - <<'PY'
import sys
sys.dont_write_bytecode = True
sys.path.insert(0, "tools/loop")
from netproxy import read_hosts, tunnel_target as t
h = read_hosts("docs/reference/ALLOWED-HOSTS")
assert t("www.3dbrew.org:443", h) == ("www.3dbrew.org", 443) and t("WWW.3dbrew.org:443", h)
for bad in ("www.3dbrew.org:80", "www.3dbrew.org", "x.www.3dbrew.org:443", "www.3dbrew.org.evil.example:443",
            "127.0.0.1:443", ":443", "user@www.3dbrew.org:443"):
    assert t(bad, h) is None, bad
PY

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
