#!/bin/sh
# Turns the last STOP line of a run's log into a ticket, once per line.
#   sh tools/loop/stop-to-ticket.sh <log file> [<command that reproduces the run>]
# A STOP line names what the port does not implement:
#   guest: STOP unimplemented svc 0x21 CreateAddressArbiter
#   pica: STOP <register name or id> frame <n>
# The frame number is cut from the title, so one missing thing is one ticket.
set -eu

[ $# -ge 1 ] || { echo "usage: stop-to-ticket.sh <log file> [<command>]" >&2; exit 2; }
log=$1
how=${2:-not given}
[ -f "$log" ] || { echo "stop-to-ticket: no such file: $log" >&2; exit 2; }

line=$(grep -E '^(guest|pica): STOP ' "$log" | tail -n 1 || true)
[ -n "$line" ] || { echo "stop-to-ticket: no STOP line in $log"; exit 0; }

title=$(printf '%s' "$line" | sed 's/ frame [0-9][0-9]*$//')

# Open or closed: a ticket with this exact title already covers the line.
found=$(gh issue list --state all --search "in:title \"$title\"" --limit 20 \
  --json number,title --jq '.[] | "\(.number)\t\(.title)"' |
  awk -F '\t' -v t="$title" '$2 == t { print $1; exit }')
if [ -n "$found" ]; then
  echo "stop-to-ticket: #$found has it: $title"
  exit 0
fi

body=$(printf 'A run ended with this line:\n\n    %s\n\nReproduce: `%s`\n\nBuild the one thing the line names, with a test that fails when the change is reverted. Do not answer with a guessed value.\n' "$line" "$how")

gh issue create --title "$title" --body "$body" --label stop --label ready
