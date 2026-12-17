#!/bin/sh
# Build the guest of this checkout and play the game. The driver and the planner both start it here,
# so they see the same run.
# Usage: sh tools/loop/play.sh [seconds] [frames]      from the root of a checkout
#
# The options come into the guest with the services they belong to, and it refuses one it does not
# know. So each is given only when the guest's source has it:
#   --frames <n>       the run ends with "guest: END after <n> frames", exit 4
#   --romfs <file>     the game's files, build/import/romfs.bin
#   --save-dir <dir>   a new, empty folder for every run
# Without --frames a run ends at a STOP line or after the seconds.
set -eu
seconds=${1:-600} frames=${2:-1800} save=""
knows() { grep -qF "\"$1\"" runtime/guest/main.cpp; }
sh tools/build-guest.sh
set --
if knows --frames; then set -- "$@" --frames "$frames"; fi
if knows --romfs; then set -- "$@" --romfs build/import/romfs.bin; fi
if knows --save-dir; then save=$(mktemp -d); set -- "$@" --save-dir "$save"; fi
rc=0
sh tools/run-guest.sh build/import/code.elf "$seconds" build/guest/guest "$@" || rc=$?
[ -z "$save" ] || rm -rf "$save"
exit "$rc"
