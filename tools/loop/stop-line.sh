#!/bin/sh
# What ended a run of the game, as one line that is the same for the same missing thing.
# Usage: sh tools/loop/stop-line.sh <log of tools/run-guest.sh> <its exit code>
#
#   guest: STOP unimplemented svc 0x21 CreateAddressArbiter at site 0x00113fe0
#   -> guest: STOP unimplemented svc 0x21 CreateAddressArbiter
#
# The call site and the frame are cut: they differ between two runs into one missing thing. A run
# that did all its frames (tools/loop/play.sh; exit 4) gives its END line. Any other run without a
# STOP line gives its exit code and its last line instead.
set -eu
line=$(grep -aE '^(guest|pica): STOP ' "$1" | tail -n 1 | sed 's/ at site 0x[0-9a-fA-F]*//; s/ frame [0-9][0-9]*$//')
if [ -z "$line" ] && [ "$2" -eq 4 ]; then line=$(grep -aE '^guest: END after [0-9]+ frames$' "$1" | tail -n 1); fi
[ -n "$line" ] || line="no STOP line, exit $2: $(grep -a . "$1" | tail -n 1)"
printf '%s\n' "$line" | tr -d '\r\t' | cut -c1-300
