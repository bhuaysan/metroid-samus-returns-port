#!/bin/sh
# Works through one milestone and stops with a report: the command for a run nobody watches.
#
# Usage: sh tools/loop/start.sh [--provider ds|oc] [milestone number]
#          --provider ds   DeepSeek's own API, deepseek-flash (the default)
#          --provider oc   OpenCode Go, deepseek-v4.1-flash
#          milestone       default: the first open one
#        ^C stops at once and gives the ticket back; `touch runs/STOP` stops after the ticket.
#
# Any setting of run.sh may stand in front, for example MAX_TICKETS=2 or MODEL=<another model>.
set -eu
usage() { echo "usage: sh tools/loop/start.sh [--provider ds|oc] [milestone number]" >&2; exit 2; }
milestone=next provider=${PROVIDER:-ds}
while [ $# -gt 0 ]; do
  case "$1" in
    -provider|--provider) [ $# -ge 2 ] || usage; provider=$2; shift 2 ;;
    -provider=*|--provider=*) provider=${1#*=}; shift ;;
    ''|*[!0-9]*) usage ;;
    *) [ "$milestone" = next ] || usage; milestone=$1; shift ;;
  esac
done
case "$provider" in ds|oc) ;; *) usage ;; esac
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)

# The computer stays awake while the loop runs, where systemd can be asked for that.
awake=""
if [ -z "${NO_INHIBIT:-}" ] && systemd-inhibit --what=sleep:idle --who=loop --why=test true 2>/dev/null; then
  awake="systemd-inhibit --what=sleep:idle --who=loop --why=milestone"
fi
rc=0
# $awake is split into words on purpose.
# shellcheck disable=SC2086
DRY_RUN=${DRY_RUN:-0} MILESTONE=$milestone MAX_TICKETS=${MAX_TICKETS:-0} PROVIDER=$provider \
  $awake sh "$here/run.sh" || rc=$?
[ -n "${NO_INHIBIT:-}" ] || notify-send "Metroid-Port" "Die Schleife ist zu Ende. Der Bericht liegt in runs/reports." 2>/dev/null || true
exit "$rc"
