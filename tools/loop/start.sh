#!/bin/sh
# Works through one milestone and stops with a report: the command for a run nobody watches.
#
# Usage: sh tools/loop/start.sh [milestone number]      default: the first open one
#        ^C stops at once and gives the ticket back; `touch runs/STOP` stops after the ticket.
#
# Any setting of run.sh may stand in front, for example MAX_TICKETS=2.
set -eu
case "${1:-next}" in
  next) ;;
  *[!0-9]*) echo "usage: sh tools/loop/start.sh [milestone number]" >&2; exit 2 ;;
esac
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

# The computer stays awake while the loop runs, where systemd can be asked for that.
awake=""
if [ -z "${NO_INHIBIT:-}" ] && systemd-inhibit --what=sleep:idle --who=loop --why=test true 2>/dev/null; then
  awake="systemd-inhibit --what=sleep:idle --who=loop --why=milestone"
fi
rc=0
# $awake is split into words on purpose.
# shellcheck disable=SC2086
DRY_RUN=${DRY_RUN:-0} MILESTONE=${1:-next} MAX_TICKETS=${MAX_TICKETS:-0} $awake sh "$here/run.sh" || rc=$?
[ -n "${NO_INHIBIT:-}" ] || notify-send "Metroid-Port" "Die Schleife ist zu Ende. Der Bericht liegt in runs/reports." 2>/dev/null || true
exit "$rc"
