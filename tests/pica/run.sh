#!/bin/sh
# tests/pica: the PICA200 command processor (runtime/pica) on command lists we wrote by hand.
# Run by tests/run.sh, or alone: sh tests/pica/run.sh
. "$(dirname "$0")/../lib.sh"

# Each core test, tests/pica/t_<name>.cpp, is built by CMake as $BUILD/pica/t_<name>; it must
# exit 0 with the last line "PASS <name>" and no FAIL. No program at all is a failure too.
npica=0
for src in tests/pica/t_*.cpp; do
  [ -e "$src" ] || continue
  tname=$(basename "$src" .cpp); short=${tname#t_}; npica=$((npica + 1))
  set +e
  out=$(LIBGL_ALWAYS_SOFTWARE=1 "$BUILD/pica/$tname" 2>&1); prc=$?
  set -e
  if [ "$prc" -eq 0 ] && [ "$(printf '%s\n' "$out" | tail -n 1)" = "PASS $short" ] &&
     ! printf '%s\n' "$out" | grep -q 'FAIL'; then
    echo "ok:   pica test $short"
  else
    echo "FAIL: pica test $short (exit $prc):"
    printf '%s\n' "$out" | tail -n 5 | sed 's/^/      /'
    fail=1
  fi
done
[ "$npica" -gt 0 ] || { echo "FAIL: no pica test ran (tests/pica/t_*.cpp)"; fail=1; }

# The register-name table equals the generator's output from the saved 3dbrew page, and the
# comparison can fail on a renamed id. A missing page is a failure, never a skip: fetch it with
#   sh tools/fetch-reference.sh https://www.3dbrew.org/wiki/GPU/Internal_Registers
PAGE="private/reference/www.3dbrew.org/wiki_GPU_Internal_Registers"
if [ ! -f "$PAGE" ]; then
  echo "FAIL: pica-names: the saved page $PAGE is missing; fetch it with tools/fetch-reference.sh"
  fail=1
else
  if python3 tools/gen-pica-names.py | cmp -s - runtime/pica/pica_names.inc; then
    echo "ok:   pica_names.inc equals tools/gen-pica-names.py's output"
  else
    echo "FAIL: runtime/pica/pica_names.inc differs from python3 tools/gen-pica-names.py (hand edit, or a page change)"
    fail=1
  fi
  if python3 tools/gen-pica-names.py | sed 's/"TEXUNIT0_ADDR2"/"TEXUNIT0_ADDR9"/' 2>/dev/null |
     cmp -s - runtime/pica/pica_names.inc; then
    echo "FAIL: the names-table comparison cannot fail (a renamed id compares equal)"
    fail=1
  else
    echo "ok:   the names-table comparison fails on a renamed id"
  fi
fi

area_done pica
