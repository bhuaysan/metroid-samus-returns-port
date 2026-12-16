#!/bin/sh
# The outer loop: one ticket, one fresh Pi session, one branch, one worktree.
# tools/loop/README.md says what is built and what is not.
#
# Settings (environment):
#   DRY_RUN=1                 print the plan for the next ticket and stop (default)
#   MAX_TICKETS=10            tickets per call
#   MAX_BLOCKED_IN_A_ROW=5    stop after this many tickets in a row without a pull request
#   SESSION_TIMEOUT=3600      seconds one Pi session may take
#   PI=pi                     the Pi program
#   PI_ARGS=                  model and provider options, see `pi --help`
#   BASE=origin/main          the remote branch tickets start from
set -eu

DRY_RUN=${DRY_RUN:-1}
MAX_TICKETS=${MAX_TICKETS:-10}
MAX_BLOCKED_IN_A_ROW=${MAX_BLOCKED_IN_A_ROW:-5}
SESSION_TIMEOUT=${SESSION_TIMEOUT:-3600}
PI=${PI:-pi}
PI_ARGS=${PI_ARGS:-}
BASE=${BASE:-origin/main}

ROOT=$(git rev-parse --show-toplevel)
RUNS="$ROOT/runs"
TREES="$(dirname "$ROOT")/worktrees"
PROMPT="$ROOT/tools/loop/prompt.md"

say() { printf 'loop: %s\n' "$*"; }
die() { printf 'loop: STOP %s\n' "$*" >&2; exit 1; }

for tool in git gh "$PI" timeout jq gzip; do
  command -v "$tool" >/dev/null 2>&1 || die "missing program: $tool"
done
[ -f "$PROMPT" ] || die "missing file: tools/loop/prompt.md"

# The oldest open ticket with the label `ready`, as "<number><TAB><title>"; empty if none.
next_ticket() {
  gh issue list --state open --label ready --search 'sort:created-asc' --limit 1 \
    --json number,title --jq '.[] | "\(.number)\t\(.title)"'
}

# A branch name from the number and the title: agent/<number>-<lowercase-words>.
branch_name() {
  slug=$(printf '%s' "$2" | tr '[:upper:]' '[:lower:]' | tr -c 'a-z0-9' '-' |
    sed 's/--*/-/g; s/^-//; s/-$//' | cut -c1-40)
  printf 'agent/%s-%s' "$1" "$slug"
}

done_count=0
blocked_row=0

while [ "$done_count" -lt "$MAX_TICKETS" ]; do
  if [ "$DRY_RUN" = 0 ]; then
    [ -f "$ROOT/tools/loop/release.sh" ] || die "missing file: tools/loop/release.sh"
    sh "$ROOT/tools/loop/release.sh" || die "release.sh failed"
  fi
  ticket=$(next_ticket)
  [ -n "$ticket" ] || { say "no ticket with the label ready"; break; }
  number=${ticket%%"	"*}
  title=${ticket#*"	"}
  branch=$(branch_name "$number" "$title")
  tree="$TREES/$number"
  run="$RUNS/$(date +%Y%m%d-%H%M%S)-$number"

  say "ticket #$number: $title"
  say "branch $branch, worktree $tree, log $run"
  if [ "$DRY_RUN" != 0 ]; then
    say "dry run: nothing started (DRY_RUN=0 starts it)"
    break
  fi

  mkdir -p "$run" "$TREES"
  git fetch origin >"$run/fetch.log" 2>&1 ||
    die "git fetch origin failed, see $run/fetch.log"
  gh issue edit "$number" --add-label in-progress --remove-label ready >/dev/null
  git worktree add -b "$branch" "$tree" "$BASE" >"$run/worktree.log" 2>&1 ||
    die "git worktree add failed, see $run/worktree.log"

  { cat "$PROMPT"; printf '# Ticket #%s: %s\n\n' "$number" "$title"
    gh issue view "$number" --json body --jq .body; } >"$run/prompt.txt"

  start=$(date +%s)
  status=0
  # PI_ARGS is split into words on purpose.
  # shellcheck disable=SC2086
  (cd "$tree" && timeout "$SESSION_TIMEOUT" "$PI" $PI_ARGS --mode json -p "$(cat "$run/prompt.txt")") \
    >"$run/events.jsonl" 2>"$run/stderr.log" || status=$?
  seconds=$(( $(date +%s) - start ))

  # Only the authoritative message_end events count; turn_end and agent_end repeat them.
  usage=$(jq -Rnr '
    [inputs | fromjson? | objects
      | select(.type == "message_end" and .message.role == "assistant")]
    | [
        length,
        (map(.message.usage.input // 0) | add // 0),
        (map(.message.usage.output // 0) | add // 0),
        (map(.message.usage.cacheRead // .message.usage.cache_read // 0) | add // 0),
        (map((.message.usage.cost? // 0)
          | if type == "object" then (.total // 0) else . end) | add // 0)
      ]
    | "\(.[0]) \(.[1]) \(.[2]) \(.[3]) \(.[4])"
  ' "$run/events.jsonl")
  read -r turns input_tokens output_tokens cache_read_tokens cost <<EOF
$usage
EOF

  # The outcome is read from GitHub, not from what the session says about itself.
  pr=$(gh pr list --head "$branch" --state open --json number --jq '.[0].number // empty')
  labels=$(gh issue view "$number" --json labels --jq '[.labels[].name] | join(",")')
  if [ -n "$pr" ]; then
    outcome="pr #$pr"
    blocked_row=0
  else
    case ",$labels," in
      *,needs-human,*) outcome=needs-human ;;
      *,blocked,*) outcome=blocked ;;
      *) outcome=blocked
         gh issue edit "$number" --add-label blocked >/dev/null
         gh issue comment "$number" \
           --body "The session ended without a pull request (exit $status, $seconds s)." >/dev/null ;;
    esac
    gh issue edit "$number" --remove-label in-progress >/dev/null
    blocked_row=$((blocked_row + 1))
  fi

  printf 'ticket %s\nbranch %s\nseconds %s\nexit %s\noutcome %s\nturns %s\ninput_tokens %s\noutput_tokens %s\ncache_read_tokens %s\ncost %s\n' \
    "$number" "$branch" "$seconds" "$status" "$outcome" \
    "$turns" "$input_tokens" "$output_tokens" "$cache_read_tokens" "$cost" >"$run/summary.txt"
  gzip -f "$run/events.jsonl"
  say "ticket #$number: $outcome after $seconds s"

  done_count=$((done_count + 1))
  if [ "$blocked_row" -ge "$MAX_BLOCKED_IN_A_ROW" ]; then
    die "$blocked_row tickets in a row without a pull request"
  fi
done

say "END after $done_count tickets"
