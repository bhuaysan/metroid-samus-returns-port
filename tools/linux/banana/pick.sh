#!/bin/sh
# MSR's pick hook for BananaOS's [3ds] system (BananaOS's systems.conf: "pick: a
# command run just before one of its games starts ... a line it prints, when it exits 0, is that
# game's run line; nothing printed, a failure or no answer in 3 s: the system's run").
# For a .cci, .3ds, .cia or .cxi (the extensions install.sh adds to [3ds]; BananaOS's own [3ds]
# plays only Pocket Native's .sh launchers) it prints the run line of run.sh beside it, at once:
# run.sh checks the file and, when MSR cannot play it, says why on the panels. For anything else
# it prints nothing, so [3ds]'s own run applies.
here=$(cd "$(dirname "$0")" && pwd) || exit 0
case "$1" in
  *.[cC][cC][iI] | *.3[dD][sS] | *.[cC][iI][aA] | *.[cC][xX][iI]) ;;
  *) exit 0 ;;
esac
# The run line goes through a shell: each path single-quoted, a ' in it as '\''.
q() { printf "'%s'" "$(printf '%s' "$1" | sed "s/'/'\\\\''/g")"; }
printf '%s %s\n' "$(q "$here/run.sh")" "$(q "$1")"
