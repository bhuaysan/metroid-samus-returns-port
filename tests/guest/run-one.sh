#!/bin/sh
# Runs one synthetic C guest test program and keeps its log and exit code for run.sh.
# Usage (from the repository root, FIX and BUILD set): sh tests/guest/run-one.sh <name>
set -eu
cd "$(dirname "$0")/../.."
BUILD=${BUILD:-build}
FIX=${FIX:-$BUILD/fixtures}
tname=$1
out=$FIX/guest-$tname.txt
rm -f "$FIX/guest-$tname.rc"
savedir=$FIX/guest-save-$tname
sh tests/guest/save_dir.sh "tests/guest/$tname.c" "$savedir"
sh tools/run-guest.sh "$FIX/guest/$tname.elf" 30 "$FIX/guest/guest" \
  --romfs "$FIX/guest/romfs.bin:0x1000:0x1800" --save-dir "$savedir" >"$out" 2>&1 || rc=$?
echo "${rc:-0}" >"$FIX/guest-$tname.rc"
