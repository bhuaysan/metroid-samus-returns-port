# The shared prelude of every tests/<area>/run.sh (sourced, never run on its own): the paths,
# the fixture writer, the trap for a stop without a verdict, and expect.
set -eu
cd "$(dirname "$0")/../.."

BUILD=${BUILD:-build}
FIX=$BUILD/fixtures
mkdir -p "$FIX"

# A fixture generator that fails (disk full, unwritable build/, a python error) must say which
# file it was writing: under `set -e` the script would otherwise stop with nothing on stdout.
# genfix <output path> <generator command...>: the path is the generator's own first argument.
genfix() {
  out=$1
  shift
  "$@" || { echo "FAIL: fixture write failed, exit $?: $out ($*)" >&2; exit 1; }
  [ -e "$out" ] || { echo "FAIL: fixture generator exited 0 but wrote nothing: $out" >&2; exit 1; }
}
# Whatever else ends the script early under `set -e`, it still names itself: a gate that stops
# without a verdict is a failure that says so.
verdict=0
trap 'rc=$?; if [ "$rc" -ne 0 ] && [ "$verdict" -eq 0 ]; then echo "FAIL: $0 stopped with exit $rc before its verdict (a command failed under set -e; see the lines above)"; fi' EXIT

fail=0
expect() { # expect <exit-code> <label> <cmd...>
  want=$1; label=$2; shift 2
  set +e
  out=$("$@" 2>&1); code=$?
  set -e
  if [ "$code" -ne "$want" ]; then
    echo "FAIL: $label (exit $code, want $want)"
    echo "$out" | sed 's/^/      /'
    fail=1
  else
    echo "ok:   $label"
  fi
  LAST_OUT=$out
}

# area_done <area>: the area's verdict line. tests/run.sh requires it: an area that exits 0
# without it is a failure there.
area_done() {
  verdict=1
  [ "$fail" -eq 0 ] && echo "AREA $1: PASS" || { echo "AREA $1: FAIL"; exit 1; }
}
