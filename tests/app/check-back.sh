#!/bin/sh
# Host check of the BACK decision: Java is not run on the host, so this reads the sources. BACK
# during a run must move the task to the back (not finish), reach Main through the API 33
# callback (the manifest opts in, or the system ignores the callback) and onBackPressed.
# Usage: sh tests/app/check-back.sh      Prints "BACK CHECK: PASS" or the first failing claim.
set -eu
cd "$(dirname "$0")/../.."
M=${MAIN_JAVA:-app/src/dev/msr/app/Main.java}
X=${MANIFEST:-app/AndroidManifest.xml}
fail() { echo "BACK CHECK: FAIL $1"; exit 1; }
grep -q 'android:enableOnBackInvokedCallback="true"' "$X" || fail "the manifest does not opt in to OnBackInvokedCallback"
grep -q 'registerOnBackInvokedCallback(' "$M" || fail "Main registers no OnBackInvokedCallback"
grep -q 'void onBackPressed()' "$M" || fail "Main has no onBackPressed for API < 33"
# the body of back(): from its signature to the first closing brace at column 4
body=$(awk '/private void back\(\)/ {on=1} on {print} on && /^    }$/ {exit}' "$M")
[ -n "$body" ] || fail "cannot cut back() out of Main.java"
echo "$body" | grep -q 'moveTaskToBack(true)' || fail "back() does not move the task to the back during a run"
echo "$body" | grep -q 'running(run)' || fail "back() does not look at the run"
# only the no-run branch may finish, after the moveTaskToBack branch
[ "$(echo "$body" | grep -c 'finish()')" = 1 ] || fail "back() must finish only when no run goes on"
echo "$body" | awk '/moveTaskToBack/ {m=NR} /finish\(\)/ {f=NR} END {exit !(m && f && m < f)}' || fail "finish() comes before moveTaskToBack in back()"
echo "BACK CHECK: PASS"
