# The milestone side of run.sh, which reads this file; it is no program of its own.
#
# A milestone is one phase of the port. Its tickets are merged into its own branch,
# milestone/<number>-<name>, and one pull request brings that branch to main at the end. Its
# description tells the driver when it is complete:
#   Goal: tickets                           every ticket of it is closed
#   Goal: the run ends with /<expression>/  and the line that ended the game matches this (grep -E)
#
# Sets for run.sh: mile (number), mile_title, mile_branch, goal_line (the expression or empty)
# and, through BASE, where its tickets start and end.

# retried <command...>: a command over the network that may be repeated without harm.
retried() {
  for wait in ${NET_WAITS-5 30 120 600}; do
    if "$@"; then return 0; fi
    sleep "$wait"
  done
  "$@"
}

# mile_prs <state>: the pull requests from the milestone's branch to main, the newest first.
mile_prs() { gh pr list --head "$mile_branch" --base main --state "$1" --limit 100 --json number,state; }

# set_mile <JSON of one milestone>
set_mile() {
  mile=$(printf '%s' "$1" | jq -r .number)
  mile_title=$(printf '%s' "$1" | jq -r .title)
  mile_open=$(printf '%s' "$1" | jq -r .open_issues)
  mile_branch="milestone/$mile-$(printf '%s' "$mile_title" | tr '[:upper:]' '[:lower:]' | tr -c 'a-z0-9' '-' |
    sed 's/--*/-/g; s/^-//; s/-$//' | cut -c1-40)"
}

# pick_milestone: MILESTONE names one by number; `next` is the first open one. A milestone whose
# pull request is merged and that has no open ticket is closed on the way. Returns 1 when there is
# nothing to do, and says why.
pick_milestone() {
  gh api "repos/{owner}/{repo}/milestones?state=open&per_page=100" >"$picks" || die "cannot read the milestones"
  case "$MILESTONE" in
    next) numbers=$(jq -r 'sort_by(.number) | .[].number' "$picks") ;;
    *[!0-9]*) die "MILESTONE is a number or next, not '$MILESTONE'" ;;
    *) numbers=$MILESTONE
       jq -e --argjson n "$MILESTONE" 'any(.[]; .number == $n)' "$picks" >/dev/null || die "no open milestone $MILESTONE" ;;
  esac
  for n in $numbers; do
    one=$(jq -c --argjson n "$n" '.[] | select(.number == $n)' "$picks")
    set_mile "$one"
    latest=$(mile_prs all | jq -r '.[0] // empty | "\(.state) \(.number)"') || die "cannot read the pull requests"
    if [ "$mile_open" -eq 0 ]; then
      case "$latest" in
        OPEN*) say "milestone $mile ($mile_title) is complete and waits for your merge: pull request #${latest#OPEN }"
               return 1 ;;
        MERGED*)
          if [ "$DRY_RUN" = 0 ]; then
            gh api -X PATCH "repos/{owner}/{repo}/milestones/$mile" -f state=closed >/dev/null || die "cannot close milestone $mile"
          fi
          say "milestone $mile ($mile_title) is merged and closed"
          continue ;;
      esac
    fi
    printf '%s' "$one" | jq -r '.description // ""' | tr -d '\r' >"$picks.text"
    goal=$(sed -n 's/^Goal: *//p' "$picks.text" | head -n 1)
    case "$goal" in
      tickets) goal_line="" ;;
      "the run ends with /"?*/) goal_line=${goal#the run ends with /}; goal_line=${goal_line%/}
        status=0; printf x | grep -qE -- "$goal_line" || status=$?
        [ "$status" -lt 2 ] || die "milestone $mile: the goal is no expression grep -E reads" ;;
      *) die "milestone $mile ($mile_title) has no line 'Goal: ...' the driver can check, see tools/loop/README.md" ;;
    esac
    return 0
  done
  say "no open milestone is left"
  return 1
}

# enter_milestone: make its branch, or bring it up to main, and start from it.
enter_milestone() {
  retried git fetch --prune origin >"$RUNS/fetch.log" 2>&1 || die "git fetch origin failed, see $RUNS/fetch.log"
  BASE="origin/$mile_branch"
  if ! git show-ref --verify --quiet "refs/remotes/$BASE"; then
    git push -q --no-verify origin "refs/remotes/origin/main:refs/heads/$mile_branch" >"$RUNS/fetch.log" 2>&1 ||
      die "cannot create the branch $mile_branch, see $RUNS/fetch.log"
  elif ! git merge-base --is-ancestor refs/remotes/origin/main "refs/remotes/$BASE"; then
    gh api -X POST "repos/{owner}/{repo}/merges" -f base="$mile_branch" -f head=main \
      -f commit_message="Merge main into $mile_branch" >/dev/null ||
      die "main does not merge into $mile_branch; the maintainer merges it"
    say "main is merged into $mile_branch"
  fi
  retried git fetch --prune origin >"$RUNS/fetch.log" 2>&1 || die "git fetch origin failed, see $RUNS/fetch.log"
  say "milestone $mile: $mile_title, branch $mile_branch, goal: $goal"
}

# close_ticket <ticket> <pull request>: GitHub closes a ticket only for a merge into main. Once per
# pull request, so a ticket that was opened again stays open.
close_ticket() {
  if grep -qx "$2" "$RUNS/settled.txt" 2>/dev/null; then return 0; fi
  hand_on "$1" "$2"
  gh issue close "$1" --comment "Merged into \`$mile_branch\` with #$2." >/dev/null || die "cannot close #$1"
  for l in in-progress needs-human; do gh issue edit "$1" --remove-label "$l" >/dev/null 2>&1 || true; done
  echo "$2" >>"$RUNS/settled.txt"
}

# settle: close the milestone's tickets whose pull request the maintainer merged into its branch.
settle() {
  gh pr list --state merged --base "$mile_branch" --limit 1000 --json number,headRefName |
    jq -r '.[] | .number as $pr | (.headRefName | capture("^agent/(?<n>[0-9]+)-")?) | "\(.n) \($pr)"' >"$RUNS/merged.txt" ||
    die "cannot read the merged pull requests"
  while read -r n pr_n; do
    if jq -e --argjson n "$n" --argjson m "$mile" \
        'any(.[]; .number == $n and .state == "OPEN" and .milestone.number == $m)' "$RUNS/tickets.json" >/dev/null; then
      close_ticket "$n" "$pr_n" </dev/null
    fi
  done <"$RUNS/merged.txt"
}

# take_back: nothing else runs, so a ticket in progress was left by a driver that died. With an open
# pull request it is the maintainer's turn, without one it starts again.
take_back() {
  open_prs || die "cannot read the open pull requests"
  for n in $(mile_tickets 'any(.labels[]; .name == "in-progress")'); do
    l=ready
    if jq -e --arg n "$n" 'any(.[]; .headRefName | startswith("agent/" + $n + "-"))' "$RUNS/open-prs.json" >/dev/null; then l=needs-human; fi
    gh issue edit "$n" --add-label "$l" --remove-label in-progress >/dev/null || die "cannot give back #$n"
    say "ticket #$n was left in progress: $l"
  done
}

# mile_tickets <jq condition>: the numbers of the milestone's open tickets that meet it.
mile_tickets() {
  jq -r --argjson m "$mile" \
    ".[] | select(.state == \"OPEN\" and .milestone.number == \$m) | select($1) | .number" "$RUNS/tickets.json"
}

# open_prs: the open pull requests into the milestone's branch, in runs/open-prs.json: the owner's,
# from branches of this repository only.
open_prs() {
  gh pr list --state open --base "$mile_branch" --limit 1000 --json number,headRefName,author,isCrossRepository \
    >"$RUNS/open-prs.json.raw" &&
    jq --arg owner "$OWNER" 'map(select(.author.login == $owner and (.isCrossRepository | not)))' \
      "$RUNS/open-prs.json.raw" >"$RUNS/open-prs.json" && rm "$RUNS/open-prs.json.raw"
}

# conflicts <commit> <commit>: the files in which the two do not merge, one per line.
conflicts() {
  merging=0
  git merge-tree --write-tree --name-only --no-messages "$1" "$2" >"$RUNS/merge-tree.txt" 2>/dev/null || merging=$?
  if [ "$merging" -eq 1 ]; then sed 1d "$RUNS/merge-tree.txt"; fi
}

# renew: one pull request that waits for the maintainer and no longer merges, because others were
# merged since (#51 beside #52 and #53). A session merges the milestone's branch into it and
# repairs what the last review left; the result is tested and reviewed like any work. Once for each
# state of the two branches. Returns 1 when there is no such pull request.
# The maintainer still merges it when a review asked for a decision or a protected file changed.
renew() {
  open_prs || die "cannot read the open pull requests"
  [ -f "$RUNS/renewed.txt" ] || : >"$RUNS/renewed.txt"
  base=$(git rev-parse "refs/remotes/$BASE")
  for number in $(mile_tickets 'any(.labels[]; .name == "needs-human")'); do
    one=$(jq -r --arg n "$number" 'map(select(.headRefName | startswith("agent/" + $n + "-"))) | sort_by(.number)
      | last // empty | "\(.number) \(.headRefName)"' "$RUNS/open-prs.json")
    [ -n "$one" ] || continue
    pr=${one%% *} branch=${one#* }
    tip=$(git rev-parse -q --verify "refs/remotes/origin/$branch") || continue
    files=$(conflicts "$base" "$tip")
    [ -n "$files" ] && ! grep -qx "$pr $tip $base" "$RUNS/renewed.txt" || continue
    # The last run that reviewed it has its text and the open points.
    from=""
    for one in "$RUNS"/*-"$number"/summary.txt; do
      if grep -qx "outcome pr #$pr" "$one" 2>/dev/null && ! grep -qx "verdicts none" "$one"; then from=${one%/summary.txt}; fi
    done
    [ -n "$from" ] && [ -f "$from/pr-title.txt" ] && [ -f "$from/pr-text.md" ] || continue

    title=$(jq -r --argjson n "$number" '.[] | select(.number == $n) | .title' "$RUNS/tickets.json")
    start_run "$number"
    mkdir -p "$run" "$TREES/$id"
    say "pull request #$pr of ticket #$number no longer merges into $mile_branch; clones $TREES/$id, log $run"
    : >"$run/sessions.txt"
    write_ticket || die "cannot read ticket #$number"
    cp "$from/pr-title.txt" "$from/pr-text.md" "$run/"
    [ ! -f "$from/later.md" ] || cp "$from/later.md" "$run/"
    sessions=0 verdicts="" verdict=none rounds=1 merged=no why="" label="" guarded="" hold=""
    entry=$(ls "$from"/*-review/entry.md 2>/dev/null | sort -V | tail -n 1)
    case "$(sed -n 's/^verdicts //p' "$from/summary.txt")" in
      *fix) [ -z "$entry" ] || cp "$entry" "$run/faults.md" ;;
      *pass) ;;
      *) hold=yes ;;
    esac
    # A review the driver kept back counts as human, whatever its verdict was.
    if grep -qx "hold yes" "$from/summary.txt" ||
       { grep -qx "verdict human" "$from/summary.txt" && grep -qx "verdicts .*pass" "$from/summary.txt"; }; then hold=yes; fi

    new_tree rework-1 "refs/remotes/origin/$branch"
    { cat "$TEXTS/rework.md"; ticket_and_text
      printf '\n# The last review\n\nThe driver: `origin/main` moved on, and this branch no longer merges with it. Run `git merge origin/main`, keep the work of both sides, and commit the merge. Do not rebase: the commits of this branch are public. `git log -p HEAD..origin/main` shows what came in since. The files in conflict:\n\n'
      printf '%s\n' "$files" | sed 's/^/- `/; s/$/`/'
      if [ -s "$run/faults.md" ]; then printf '\nRepair the points of this review too:\n\n'; cat "$run/faults.md"; fi; } >"$run/prompt.txt"
    session rework "$SESSION_TIMEOUT" "$PI_ARGS"
    outcome="pr #$pr"
    echo "$pr $tip $base" >>"$RUNS/renewed.txt"
    if [ "$(word outcome)" = pr ] && accept_or_repair && builds_on "$tip" "$base"; then
      review
      if builds_on "$tip" "$base"; then
        publish
        record; clean_up
        return 0
      fi
    fi
    verdicts="" verdict=none
    echo "This pull request conflicts with \`$mile_branch\`. A session tried to merge that branch into it and left no tested result. The maintainer decides." >"$run/comment.md"
    gh pr comment "$pr" --body-file "$run/comment.md" >/dev/null || die "gh pr comment failed"
    record
    return 0
  done
  return 1
}

# builds_on <commit...>: whether $tested has them all in its history. A branch that is already
# pushed must not be rewritten, and a conflict is only gone when the other side is in.
builds_on() {
  for one in "$@"; do git merge-base --is-ancestor "$one" "$tested" || return 1; done
}

# conflict_list: for the report: the waiting pull requests that do not merge, as
# "<number>:<tried or next>", with commas between.
conflict_list() {
  # The last merge of this run is not here yet.
  git fetch --prune origin >/dev/null 2>&1 && open_prs 2>/dev/null || return 0
  base=$(git rev-parse -q --verify "refs/remotes/$BASE") || return 0
  jq -r '.[] | "\(.number) \(.headRefName)"' "$RUNS/open-prs.json" | while read -r n head; do
    tip=$(git rev-parse -q --verify "refs/remotes/origin/$head") || continue
    [ -n "$(conflicts "$base" "$tip")" ] || continue
    if grep -qx "$n $tip $base" "$RUNS/renewed.txt" 2>/dev/null; then echo "$n:tried"; else echo "$n:next"; fi
  done | paste -sd , -
}

# goal_reached: whether the game got as far as the milestone asks.
goal_reached() { [ -z "$goal_line" ] || printf '%s\n' "$stop" | grep -qE -- "$goal_line"; }

# complete: no open ticket, at least one closed one, and the goal.
complete() {
  [ -z "$(mile_tickets true)" ] && goal_reached &&
    jq -e --argjson m "$mile" 'any(.[]; .state == "CLOSED" and .milestone.number == $m)' "$RUNS/tickets.json" >/dev/null
}

# finish: test the whole branch, open the pull request to main and ask a last session what the
# loop should learn. Sets `ended` and `mile_pr`.
finish() {
  start_run finish
  mkdir -p "$run" "$TREES/$id"
  number=finish branch=finish sessions=0 here=$run
  : >"$run/sessions.txt"
  tip=$(git rev-parse "refs/remotes/$BASE")
  base=$(git rev-parse refs/remotes/origin/main)
  new_tree main "refs/remotes/$BASE"
  check_status=0
  with_sources "$CHECK_TIMEOUT" "$tree" -- sh tools/preflight.sh >"$run/preflight.log" 2>&1 || check_status=$?
  if [ "$check_status" -ne 0 ] || [ "$(tail -n 1 "$run/preflight.log")" != "PREFLIGHT: PASS" ]; then
    ended="every ticket is done, but the branch $mile_branch is not green: $run/preflight.log"
    return 0
  fi
  { printf 'Milestone %s: %s.\n\n' "$mile" "$mile_title"
    grep -v '^Goal:' "$picks.text" || true
    printf '\n## Tickets\n\n'
    jq -r --argjson m "$mile" '.[] | select(.milestone.number == $m) | "- #\(.number) \(.title)"' "$RUNS/tickets.json" | sort -t '#' -k 2n
    printf '\n## Evidence\n\n- `sh tools/preflight.sh` passed on a fresh clone of `%s`, in the sandbox without a network.\n' "$(git rev-parse --short "$tip")"
    [ -z "$goal_line" ] || printf -- '- The game ends with `%s`; the goal is `%s`.\n' "$stop" "$goal_line"
    printf '\nEach ticket was reviewed on its own pull request; nobody reviewed the sum. Merge with a merge commit, so each ticket stays one commit.\n'
  } >"$run/pr-body.md"
  publishable "$tip" "$run/pr-body.md" || { ended="the check of what would become public stopped: $here/publish.log"; return 0; }
  mile_pr=$(mile_prs open | jq -r '.[0].number // empty')
  if [ -z "$mile_pr" ]; then
    gh pr create --head "$mile_branch" --base main --title "Milestone $mile: $mile_title" --body-file "$run/pr-body.md" \
      >"$run/pr.log" 2>&1 || die "gh pr create failed, see $run/pr.log"
    mile_pr=$(mile_prs open | jq -r '.[0].number // empty')
  else
    gh pr edit "$mile_pr" --body-file "$run/pr-body.md" >/dev/null || die "gh pr edit failed"
  fi
  ended=complete

  # The last session reads what this milestone's runs left. It advises the maintainer only.
  report
  mkdir -p "$run/in/runs"
  cp "$report" "$run/in/report.md"
  for one in "$RUNS"/*/summary.txt; do
    grep -qx "milestone $mile" "$one" || continue
    from=${one%/summary.txt}; to="$run/in/runs/${from##*/}"
    mkdir -p "$to"
    for f in "$from"/summary.txt "$from"/pr-text.md "$from"/later.md "$from"/review.md "$from"/comment.md "$from"/refused.log; do [ ! -f "$f" ] || cp "$f" "$to/"; done
    for f in "$from"/*/events.jsonl.gz; do
      [ ! -f "$f" ] || { s=${f%/events.jsonl.gz}; cp "$f" "$to/${s##*/}.events.jsonl.gz"; }
    done
  done
  cp "$TEXTS/retro.md" "$run/prompt.txt"
  session retro "$SESSION_TIMEOUT" "$PI_ARGS"
  take retro.md 30000 >"$run/retro.md"
  # Without the file nobody looked, and the report says so.
  [ ! -f "$out/left.md" ] || take left.md 10000 >"$run/left.md"
  { printf 'finish %s\nmilestone %s\n' "$(git rev-parse --short "$tip")" "$mile"; usage_lines; } >"$run/summary.txt"
  rm -rf "${TREES:?}/$id"
}

# report: what the maintainer reads at the end, in German, in runs/reports/. Never published.
report() {
  mkdir -p "$RUNS/reports"
  report="$RUNS/reports/$started-milestone-$mile.md"
  python3 -I "$TEXTS/report.py" --runs "$RUNS" --milestone "$mile" --title "$mile_title" --base "$BASE" \
    --goal "$goal" --model "$PROVIDER${MODEL:+ $MODEL}" --ended "$ended" --pr "${mile_pr:-}" --retro "${run:-}/retro.md" --left "${run:-}/left.md" --conflicts "$(conflict_list)" >"$report.new" && mv "$report.new" "$report"
}
