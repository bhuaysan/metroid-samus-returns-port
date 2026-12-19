#!/bin/sh
# One t_app case (run by tests/app/run.sh): run-case.sh <case> <scratch dir>. Its output goes to
# <scratch dir>/<case>.txt and its exit code to <scratch dir>/<case>.rc.
c=$1; TA=$2
timeout -s KILL 60 "${BUILD:-build}/app/t_app" "$c" "$TA" "${BUILD:-build}/app/fake_guest" >"$TA/$c.txt" 2>&1
echo "$?" >"$TA/$c.rc"
