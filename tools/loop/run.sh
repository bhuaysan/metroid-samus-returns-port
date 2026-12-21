#!/bin/sh
# The outer loop: one ticket, one branch, and fresh Pi sessions in a sandbox: one does the work,
# one reviews it, and up to MAX_REWORK more repair what the review found. Between tickets the
# driver starts the game on the main branch; what stops it, and an empty list, start a planner.
# tools/loop/README.md says what is built and what is not.
#
# A session has no GitHub access. It commits and leaves its outcome in files; this driver
# tests the commits on a fresh clone, checks what would become public, has them reviewed, pushes,
# opens the pull request, sets the labels and, with MERGE=1, merges. Whatever the session leaves
# behind is data, not trusted code: the driver runs no git command and no script in the session's
# clone outside the sandbox.
#
# With MILESTONE it works through one milestone and reports (milestone.sh, started by start.sh).
#
# Settings (environment):
#   DRY_RUN=1                 print the plan for the next ticket and stop (default)
#   MILESTONE=                a milestone's number, or `next` for the first open one: take only its
#                             tickets, merge into its branch, stop when it is complete, and report
#   MAX_TICKETS=10            tickets per call; 0: no limit
#   MAX_BLOCKED_IN_A_ROW=5    stop after this many tickets in a row without a passed review
#   MERGE=0                   1: merge what passed the review and touches no protected path;
#                             with MILESTONE the default is 1
#   MAX_REWORK=3              repair sessions per ticket
#   REVIEW_PASSES=2           reviewers that must pass the same commits, each without the other's word
#   PLAN=1                    0: do not start the game and do not write new tickets
#   PLAY_SECONDS=600          seconds the game may run; one that hangs costs them once per state of main
#   PLAY_FRAMES=1800          frames after which the game ends by itself, once the guest can count them;
#                             a milestone's goal names the same number
#   STALL_LIMIT=10            stop after this many new states of main that end the game at the same
#                             line; 0: never
#   MAP_TICKET=28             the import map; it names everything, so it covers nothing
#   SESSION_TIMEOUT=3600      seconds one working session may take
#   REVIEW_TIMEOUT=1800       seconds one review may take
#   REVIEW_RETRIES=1          reviewers that may start again on the same commits after one ran out
#                             of time without a verdict
#   CHECK_TIMEOUT=1800        seconds the driver's own preflight may take
#   LOAD_LIMIT=$(nproc)       the load from which the driver waits before its preflight, and runs a red
#                             one again once the load is below it; timing tests fail under load
#   QUIET_WAIT=1800           seconds the driver waits at most for that
#   LOADAVG=/proc/loadavg     where the load is read (the tests use a file)
#   PROVIDER=ds               the model API: ds DeepSeek's own, oc OpenCode Go (sandbox.sh)
#   MODEL=                    another model of that provider; empty: the provider's own
#   PI_ARGS=                  more options for Pi, for example --thinking high
#   REVIEW_ARGS=$PI_ARGS      the same for the reviewer, for example another --model
#   BASE=origin/main          the remote branch tickets start from; MILESTONE sets it
#   IMPORT=build/import       the imported game image (build/romtool import <dump> --out build/import)
#   OKARINA=~/Projekte/Okarina-RGDS   the reference checkout; empty: none
#   OKARINA_COMMIT=6fb560d... the commit of it the sessions see
#   SKILLS=~/.agents/skills   the skills; a session gets the ones its kind names, read-only
#   LOOP_CCACHE=~/.cache/msr-loop-ccache   the sessions' ccache directory (made if missing). It is
#                             the loop's own: nothing a session writes reaches a build outside the
#                             sandbox. The driver's own checks build without a cache.
#   RETRY_WAITS="60 300 900 1800 3600"   seconds between the tries when the model API does not answer
#   SANDBOX=tools/loop/sandbox.sh     the sandbox (the tests use a stand-in)
set -eu

DRY_RUN=${DRY_RUN:-1}
MAX_TICKETS=${MAX_TICKETS:-10}
MAX_BLOCKED_IN_A_ROW=${MAX_BLOCKED_IN_A_ROW:-5}
PLAN=${PLAN:-1}
PLAY_SECONDS=${PLAY_SECONDS:-600}
PLAY_FRAMES=${PLAY_FRAMES:-1800}
STALL_LIMIT=${STALL_LIMIT:-10}
MAP_TICKET=${MAP_TICKET:-28}
SESSION_TIMEOUT=${SESSION_TIMEOUT:-3600}
CHECK_TIMEOUT=${CHECK_TIMEOUT:-1800}
LOAD_LIMIT=${LOAD_LIMIT:-$(nproc)}
QUIET_WAIT=${QUIET_WAIT:-1800}
LOADAVG=${LOADAVG:-/proc/loadavg}
MILESTONE=${MILESTONE:-}
MERGE=${MERGE:-${MILESTONE:+1}}
MERGE=${MERGE:-0}
MAX_REWORK=${MAX_REWORK:-3}
REVIEW_PASSES=${REVIEW_PASSES:-2}
REVIEW_TIMEOUT=${REVIEW_TIMEOUT:-1800}
REVIEW_RETRIES=${REVIEW_RETRIES:-1}
PROVIDER=${PROVIDER:-ds}
MODEL=${MODEL:-}
PI_ARGS=${PI_ARGS:-}
REVIEW_ARGS=${REVIEW_ARGS-$PI_ARGS}
BASE=${BASE:-origin/main}

ROOT=$(git rev-parse --show-toplevel)
RUNS="$ROOT/runs"
TREES="$(dirname "$ROOT")/worktrees"
TEXTS="$ROOT/tools/loop"
IMPORT=${IMPORT:-$ROOT/build/import}
OKARINA=${OKARINA-$HOME/Projekte/Okarina-RGDS}
OKARINA_COMMIT=${OKARINA_COMMIT:-6fb560d253cab814765f3bec71058ef5c8ed8950}
OKARINA_REF="$TREES/okarina-ref"
SKILLS=${SKILLS:-$HOME/.agents/skills}
LOOP_CCACHE=${LOOP_CCACHE:-$HOME/.cache/msr-loop-ccache}
RETRY_WAITS=${RETRY_WAITS-60 300 900 1800 3600}
SANDBOX=${SANDBOX:-$ROOT/tools/loop/sandbox.sh}

say() { printf 'loop: %s\n' "$*"; }
die() { ended="$*"; printf 'loop: STOP %s\n' "$*" >&2; exit 1; }

for tool in git gh timeout jq gzip python3 flock; do
  command -v "$tool" >/dev/null 2>&1 || die "missing program: $tool"
done
case "$MERGE" in 0|1) ;; *) die "MERGE is 0 or 1, not '$MERGE'" ;; esac
case "$PROVIDER" in ds|oc) ;; *) die "PROVIDER is ds or oc, not '$PROVIDER'" ;; esac
# The sandbox reads both.
export PROVIDER MODEL
for file in "$TEXTS/prompt.md" "$TEXTS/review.md" "$TEXTS/rework.md" "$TEXTS/review-hints.sh" \
  "$TEXTS/milestone.sh" "$TEXTS/report.py" "$TEXTS/retro.md" \
  "$TEXTS/plan.md" "$TEXTS/plan-check.py" "$TEXTS/stop-line.sh" "$TEXTS/play.sh" "$SANDBOX" "$ROOT/tools/loop/release.sh" "$ROOT/tools/loop/publish-check.py"; do
  [ -f "$file" ] || die "missing file: $file"
done

for skill in tdd diagnosing-bugs codebase-design code-review to-tickets retro writing-for-agents; do
  [ -f "$SKILLS/$skill/SKILL.md" ] || die "missing skill: $SKILLS/$skill"
done
[ -z "$MILESTONE" ] || [ "$PLAN" = 1 ] || die "a milestone needs PLAN=1: the planner checks its goal"

# Tickets come from the repository's owner only: the repository is public, and the text of a
# ticket is what the session does.
OWNER=$(gh repo view --json owner --jq .owner.login)
[ -n "$OWNER" ] || die "gh repo view names no owner"
export OWNER

mile="" mile_title="" goal="" goal_line="" stop=""
. "$TEXTS/milestone.sh"

# The oldest open ticket of the owner with the label `ready`, of the milestone if there is one, as
# "<number><TAB><title>"; empty if none. Without --label: gh answers that from GitHub's search
# index, which lagged behind a label given seconds before (#22 was taken before #18).
next_ticket() {
  gh issue list --state open --limit 1000 --json number,title,author,labels,milestone |
    jq -r --arg owner "$OWNER" --arg mile "$mile" '
      map(select(.author.login == $owner and any(.labels[]; .name == "ready")
        and ($mile == "" or (.milestone.number // "" | tostring) == $mile)))
      | sort_by(.number) | .[0] // empty | "\(.number)\t\(.title)"'
}

# A branch name from the number and the title: agent/<number>-<lowercase-words>, with -2, -3 ...
# when an earlier attempt already pushed that name.
branch_name() {
  slug=$(printf '%s' "$2" | tr '[:upper:]' '[:lower:]' | tr -c 'a-z0-9' '-' |
    sed 's/--*/-/g; s/^-//; s/-$//' | cut -c1-40)
  name="agent/$1-$slug" n=1
  while git show-ref --verify --quiet "refs/remotes/origin/$name"; do
    n=$((n + 1)); name="agent/$1-$slug-$n"
  done
  printf '%s' "$name"
}

# fresh_clone <dir> <ref of this repository> <branch>: a clone of its own objects, so a session
# cannot touch this repository. Its origin/main is the base the ticket starts from, a milestone's
# branch too: the prompts and checks know one name.
fresh_clone() {
  git init -q -b loop-empty "$1" &&
  git -C "$1" fetch -q --no-tags "$ROOT" "$2:refs/heads/$3" "refs/remotes/$BASE:refs/remotes/origin/main" &&
  git -C "$1" checkout -q "$3" &&
  git -C "$1" config user.name "$(git config user.name)" &&
  git -C "$1" config user.email "$(git config user.email)"
}

# copy_pages <from checkout> <to checkout>: the saved reference pages the target lacks. They are
# never tracked. The source may be a session's: plain files in plain directories only.
copy_pages() {
  [ -d "$1/private/reference" ] && [ ! -L "$1/private" ] && [ ! -L "$1/private/reference" ] || return 0
  (cd "$1/private/reference" && find . -mindepth 2 -maxdepth 2 -type f) | while IFS= read -r page; do
    [ ! -e "$2/private/reference/$page" ] || continue
    mkdir -p "$2/private/reference/$(dirname "$page")"
    cp --no-dereference "$1/private/reference/$page" "$2/private/reference/$page"
  done
}

# take <file name> <most bytes>: a file the last session left in /out, if it is a plain file. A
# link would point at a file of this machine, and its text would be published.
take() {
  [ -f "$out/$1" ] && [ ! -L "$out/$1" ] || return 0
  head -c "$2" "$out/$1"
}

# word <file name>: the first line of such a file, without blanks.
word() { take "$1" 100 | head -n 1 | tr -d ' \r\t'; }

# sandboxed <seconds> <tree> [sandbox options...] -- <command...>
# The lock (9) stays here. --foreground: ^C at the terminal reaches the sandbox too.
sandboxed() {
  limit=$1; shift
  timeout --foreground -k 30 "$limit" sh "$SANDBOX" "$@" 9>&-
}

# with_sources <seconds> <tree> ...: the same, with the game image and the reference checkout.
with_sources() {
  limit=$1 box=$2; shift 2
  if [ -n "$OKARINA" ]; then set -- --ro "$OKARINA_REF" "$OKARINA" "$@"; fi
  sandboxed "$limit" "$box" --ro "$IMPORT" "$box/build/import" "$@"
}

# publishable <last commit> <file...>: whether the commits since the base and these texts may
# become public.
publishable() {
  last=$1; shift
  # The files of the reference commit are public: the same file again gives nothing away.
  if [ -n "$OKARINA" ]; then git -C "$OKARINA_REF" ls-tree -r "$OKARINA_COMMIT"; fi >"$here/public-files.txt"
  # publish-check.py passes a line that begins with `-`, as one the diff removes. In a message or a
  # text that is a list, so those lines are indented.
  { git log -p -m --full-index --no-ext-diff --no-textconv --format='%H%n%an%n%w(0,1,1)%B' "$base..$last"; cat "$@" | sed 's/^/ /'; } |
    python3 -I "$TEXTS/publish-check.py" "$IMPORT/code.elf" "$here/public-files.txt" >"$here/publish.log" 2>&1
}

# new_tree <name> <ref>: the ticket's next clone, $tree, with every page a session saved so far.
new_tree() {
  tree="$TREES/$id/$1" tree_name=$1 tree_ref=$2
  fresh_clone "$tree" "$2" "$branch" >"$run/clone-$1.log" 2>&1 ||
    die "the clone failed, see $run/clone-$1.log"
  copy_pages "$ROOT" "$tree"
  for other in "$TREES/$id"/*/; do
    [ "$other" = "$tree/" ] || copy_pages "${other%/}" "$tree"
  done
}

# session <kind> <seconds> <Pi options>: one Pi session (one_session), again in a new clone when the
# model API failed it: after each of RETRY_WAITS when it gave no answer at all, once when it broke
# off in the middle. Without any answer to the last try the driver stops.
session() {
  broke_off=no
  for wait in $RETRY_WAITS last; do
    one_session "$@"
    [ "$api" != ok ] && [ -z "$(ls -A "$out")" ] || return 0
    if [ "$api" = broke-off ]; then
      [ "$broke_off" = no ] && [ "$wait" != last ] || return 0
      broke_off=yes
    elif [ "$wait" = last ]; then
      # The milestone is done by then; only the advice is missing.
      [ "$1" != retro ] || return 0
      die "the model API does not answer, see $here"
    fi
    say "the model API failed session $sessions-$1; again in $wait s"
    sleep "$wait"
    cp "$here/prompt.txt" "$run/prompt.txt"
    rm -rf "$tree"
    new_tree "$tree_name" "$tree_ref"
  done
}

# one_session <kind> <seconds> <Pi options>: one Pi session in $tree with the prompt in
# $run/prompt.txt. Its files are in $here = runs/<run>/<n>-<kind>, what it wrote to /out in $out. Sets
# `status`, `seconds` and `api` (ok, silent or broke-off) and adds its usage to the ticket's.
one_session() {
  sessions=$((sessions + 1))
  here="$run/$sessions-$1" out="$run/$sessions-$1/out"
  mkdir -p "$out"
  mv "$run/prompt.txt" "$here/prompt.txt"
  start=$(date +%s)
  status=0
  case "$1" in
    work|rework) skills="tdd diagnosing-bugs codebase-design" ;;
    review) skills="code-review" ;;
    plan) skills="to-tickets" ;;
    retro) skills="retro writing-for-agents" ;;
  esac
  # What a session is given besides its prompt lies in $run/in.
  mkdir -p "$run/in"
  # Linux takes no argument over 128 KiB; a longer prompt is read from its file.
  cp "$here/prompt.txt" "$run/in/prompt.txt"
  ask=$(cat "$here/prompt.txt")
  [ "$(wc -c <"$here/prompt.txt")" -lt 120000 ] || ask="Read the file /in/prompt.txt to its end, in parts, and do what it says."
  # The options are split into words on purpose. --no-skills leaves out every skill but these.
  # shellcheck disable=SC2086
  set -- "$1" "$2" pi --no-extensions --no-mcp --no-skills --no-prompt-templates --no-approve --no-session \
    $(printf -- '--skill /skills/%s ' $skills) $3 --mode json -p "$ask"
  kind=$1 limit=$2; shift 2
  set -- -- "$@"
  for skill in $skills; do set -- --ro "$SKILLS/$skill" "/skills/$skill" "$@"; done
  mkdir -p "$LOOP_CCACHE"
  with_sources "$limit" "$tree" --net --out "$out" --ccache "$LOOP_CCACHE" --ro "$run/in" /in "$@" \
    >"$here/events.jsonl" 2>"$here/stderr.log" || status=$?
  seconds=$(( $(date +%s) - start ))

  # Only the authoritative message_end events count; turn_end and agent_end repeat them.
  usage=$(jq -Rnr '
    [inputs | fromjson? | objects
      | select(.type == "message_end" and .message.role == "assistant")]
    | [
        (map(select(.message.stopReason != "error")) | length),
        (map(.message.usage.input // 0) | add // 0),
        (map(.message.usage.output // 0) | add // 0),
        (map(.message.usage.cacheRead // .message.usage.cache_read // 0) | add // 0),
        (map((.message.usage.cost? // 0)
          | if type == "object" then (.total // 0) else . end) | add // 0)
      ]
    | "\(.[0]) \(.[1]) \(.[2]) \(.[3]) \(.[4])"
  ' "$here/events.jsonl")
  last=$(jq -Rnr '[inputs | fromjson? | objects | select(.type == "message_end" and .message.role == "assistant")
    | .message.stopReason // ""] | last // ""' "$here/events.jsonl")
  api=ok
  if [ "${usage%% *}" -eq 0 ] && { [ "$status" -ne 0 ] || [ "$last" = error ]; }; then api=silent
  elif [ "$last" = error ]; then api=broke-off; fi
  printf '%s %s %s %s\n' "$sessions-$kind" "$seconds" "$status" "$usage" >>"$run/sessions.txt"
  gzip -f "$here/events.jsonl"
  case "$number" in [0-9]*) of="ticket #$number" ;; *) of=$number ;; esac
  say "$of: $sessions-$kind took $seconds s"
}

# later_check <file>: what a session leaves for later, one `- #<ticket>: <what>` per line. Prints
# every line that no open ticket takes: one without a number, with a closed or unknown ticket, the
# ticket itself or the import map, which covers nothing.
later_check() {
  [ -s "$1" ] || return 0
  jq -r --argjson map "$MAP_TICKET" --arg own "$number" \
    '.[] | select(.state == "OPEN" and .number != $map and (.number | tostring) != $own) | .number' "$RUNS/tickets.json" >"$1.open"
  awk 'FILENAME == ARGV[1] { open[$1] = 1; next }
    !/[^ \t]/ { next }
    { n = $0; if (!sub(/^- #/, "", n) || n !~ /^[0-9]+: *[^ ]/) { print; next }
      sub(/:.*/, "", n); if (!(n in open)) print }' "$1.open" "$1"
}

# hand_on <ticket> <pull request>: when that is merged, tell each ticket what was left for it: in a
# comment of the owner, which its session is given. Once for each pull request and ticket.
hand_on() {
  left="$RUNS/later/$2"
  [ -s "$left.md" ] || return 0
  sed -n 's/^- #\([0-9]*\):.*/\1/p' "$left.md" | sort -un >"$left.to"
  while read -r to; do
    if grep -qx "$2 $to" "$RUNS/handed.txt" 2>/dev/null; then continue; fi
    # One that was closed meanwhile takes nothing any more; the milestone's last session sees it.
    if ! jq -e --argjson n "$to" 'any(.[]; .number == $n and .state == "OPEN")' "$RUNS/tickets.json" >/dev/null; then
      say "ticket #$to is closed and cannot take what #$1 left for it"; continue
    fi
    { printf 'Left for this ticket by #%s (pull request #%s), and now part of it:\n\n' "$1" "$2"
      sed -n "s/^- #$to: */- /p" "$left.md"; } >"$left.comment"
    gh issue comment "$to" --body-file "$left.comment" >/dev/null </dev/null || die "cannot tell #$to what #$1 left for it"
    echo "$2 $to" >>"$RUNS/handed.txt"
    say "ticket #$to is told what #$1 left for it"
  done <"$left.to"
  rm -f "$left.to" "$left.comment"
}

# busy: whether the load of the last minute is LOAD_LIMIT or more. Other programs on this machine
# make timing tests fail: on 2026-12-19 another session held it at 30 to 76 on 16 cores, and the
# app area's measure-compositor, measure-gpu-done and present-queue-run failed, at no fault of the
# commits.
busy() { [ "$(cut -d ' ' -f 1 "$LOADAVG" | cut -d . -f 1)" -ge "$LOAD_LIMIT" ]; }

# quiet: wait until the machine is not busy, QUIET_WAIT seconds at most.
quiet() {
  waited=0
  while busy && [ "$waited" -lt "$QUIET_WAIT" ]; do sleep 30; waited=$((waited + 30)); done
  [ "$waited" -eq 0 ] || say "waited $waited s for a load below $LOAD_LIMIT (now $(cut -d ' ' -f 1 "$LOADAVG"))"
}

# accept: take over the commits the last session left in $tree, if they may become public and are
# green. Then $tested points at them, and title and text of the pull request are the session's.
# Otherwise it returns 1, `why` says what is wrong and `label` whose turn it is; `red` is yes when
# the commits are there and only not green.
accept() {
  label=blocked red=no
  # The commits leave the sandbox as a bundle: no git of this driver reads the session's clone.
  if ! sandboxed "$CHECK_TIMEOUT" "$tree" --out "$out" -- \
      git bundle create -q /out/branch.bundle "refs/heads/$branch" "^$base" >"$here/bundle.log" 2>&1 ||
     [ ! -f "$out/branch.bundle" ] || [ -L "$out/branch.bundle" ]; then
    why="The session reported a pull request but left no commits on its branch."; return 1
  fi
  if ! git -c fetch.fsckObjects=true fetch -q --no-tags "$out/branch.bundle" \
      "+refs/heads/$branch:$new" >>"$here/bundle.log" 2>&1; then
    why="The session's commits could not be read."; return 1
  fi

  { take title 200 | head -n 1 | tr -d '\r\t' | grep . || printf '%s\n' "$title"; } >"$here/title.txt"
  take body.md 60000 >"$here/body.md"
  # A repair that writes no later.md leaves the list as it was; an empty file empties it.
  if [ -f "$out/later.md" ]; then take later.md 10000 | tr -d '\r' >"$here/later.md"
  else cat "$run/later.md" >"$here/later.md" 2>/dev/null || true; fi
  if ! publishable "$new" "$here/title.txt" "$here/body.md" "$here/later.md"; then
    label=needs-human
    why="The driver did not push: its check of what would become public stopped. The maintainer finds the reason in the run's publish.log."
    return 1
  fi

  new_tree "check-$sessions" "$new"
  quiet
  check_status=0
  with_sources "$CHECK_TIMEOUT" "$tree" -- sh tools/preflight.sh >"$here/preflight.log" 2>&1 ||
    check_status=$?
  # Red while the machine was busy: once more when it is not, before a session repairs what may be
  # no fault. The first log stays beside the second.
  if { [ "$check_status" -ne 0 ] || [ "$(tail -n 1 "$here/preflight.log")" != "PREFLIGHT: PASS" ]; } && busy; then
    say "the preflight is not green under a load of $(cut -d ' ' -f 1 "$LOADAVG"); once more when it is below $LOAD_LIMIT"
    mv "$here/preflight.log" "$here/preflight-busy.log"
    quiet
    check_status=0
    with_sources "$CHECK_TIMEOUT" "$tree" -- sh tools/preflight.sh >"$here/preflight.log" 2>&1 ||
      check_status=$?
  fi
  # The whole line: "PREFLIGHT: PASS (skipped: ...)" is not green.
  if [ "$check_status" -ne 0 ] || [ "$(tail -n 1 "$here/preflight.log")" != "PREFLIGHT: PASS" ]; then
    why="The session reported a pull request, but \`sh tools/preflight.sh\` is not green on a fresh clone of its commits (exit $check_status). Nothing of it was pushed."
    red=yes
    return 1
  fi
  # Called where `set -e` does not act, so each step says so itself.
  git update-ref "$tested" "$new" && cp "$here/title.txt" "$run/pr-title.txt" &&
    cp "$here/body.md" "$run/pr-text.md" && cp "$here/later.md" "$run/later.md" || die "cannot keep the tested commits of $here"
}

# accept_or_repair: accept, and while the commits are not green and rounds are left, one repairing
# session with the end of the driver's log.
accept_or_repair() {
  while ! accept; do
    [ "$red" = yes ] && [ "$rounds" -lt "$MAX_REWORK" ] || return 1
    rounds=$((rounds + 1))
    log="$here/preflight.log"
    cp "$here/title.txt" "$run/pr-title.txt"; cp "$here/body.md" "$run/pr-text.md"; cp "$here/later.md" "$run/later.md"
    new_tree "rework-$rounds" "$new"
    { cat "$TEXTS/rework.md"; ticket_and_text
      printf '\n# The last review\n\n1. The driver ran `sh tools/preflight.sh` on a fresh clone of these commits, without a network. It is not green. The end of its output:\n\n'
      tail -n 60 "$log" | cut -c1-400 | sed 's/^/    /'; } >"$run/prompt.txt"
    session rework "$SESSION_TIMEOUT" "$PI_ARGS"
    red=no label=blocked
    case "$(word outcome)" in
      pr) ;;
      blocked|needs-human) label=$(word outcome); why="$(take body.md 30000)"; [ -n "$why" ] || why="The repair gave no reason."
        printf '%s\n' "$why" >"$run/comment.md"
        if ! publishable "$base" "$run/comment.md"; then label=needs-human why="The reason of the repair stays unpublished: the check of what would become public stopped."; fi
        return 1 ;;
      *) why="The repair of a run that was not green ended without an outcome (exit $status, $seconds s)."; return 1 ;;
    esac
  done
}

# ticket_and_text: what a reviewer and a repairing session are told besides their instructions.
ticket_and_text() {
  cat "$run/ticket.md"
  printf '\n# The pull request\n\n%s\n\n' "$(cat "$run/pr-title.txt")"
  cat "$run/pr-text.md"
  printf '\n# What it leaves for later\n\n'
  if [ -s "$run/later.md" ]; then cat "$run/later.md"; else echo "Nothing, says the session."; fi
  later_check "$run/later.md" >"$run/later-open.txt"
  if [ -s "$run/later-open.txt" ]; then
    printf '\nThe driver finds no open ticket that takes this:\n\n'
    sed 's/^/    /' "$run/later-open.txt"
  fi
}

# review: review $tested, and have it repaired while the verdict is `fix` and rounds are left.
# Sets `verdict` to pass or human. Anything that is not a clear verdict counts as human, and a
# pass counts only when REVIEW_PASSES reviewers in a row give it: of two sessions on the same
# commits (#35, before its rework) one found the fault and one passed it.
# $run/review.md collects what becomes the comment on the pull request, $run/faults.md the points
# of earlier rounds. A reviewer is not told that another one passed the commits.
# A reviewer that runs out of time without a verdict says nothing about the commits: another one
# reviews them again, REVIEW_RETRIES times for the ticket (#174 and #176 waited for the maintainer
# only because their reviewers ran out of time). Its verdict is recorded as `timeout`.
review() {
  verdict="" reviews=0 passes=0 timeouts=0
  : >"$run/review.md"
  # renew puts the points of the last run there.
  [ -f "$run/faults.md" ] || : >"$run/faults.md"
  while :; do
    reviews=$((reviews + 1))
    new_tree "review-$reviews" "$tested"
    { cat "$TEXTS/review.md"; ticket_and_text
      if [ -s "$run/faults.md" ]; then
        printf '\n# The faults found before\n\nCheck that each point is repaired, or that the text of the pull request refutes it.\n\n'
        cat "$run/faults.md"
      fi
      printf '\n# Lines to settle\n'
      # The reference checkout at its commit, not the maintainer's working copy of it.
      REFERENCE=${OKARINA:+$OKARINA_REF} sh "$TEXTS/review-hints.sh" "$base" "$tested"
      printf '\n# Time\n\nThis session ends after %s minutes. A review without /out/verdict then counts for nothing: write the verdict and /out/review.md before that, and settle the largest risks first.\n' \
        "$((REVIEW_TIMEOUT / 60))"; } >"$run/prompt.txt"
    session review "$REVIEW_TIMEOUT" "$REVIEW_ARGS"
    verdict=$(word verdict)
    take review.md 30000 >"$here/review.md"
    case "$verdict" in
      pass|fix|human)
        [ -s "$here/review.md" ] || { verdict=human; echo "The reviewer gave no reason." >"$here/review.md"; } ;;
      *) verdict=human; echo "The reviewer ended without a verdict (exit $status, $seconds s)." >"$here/review.md"
        # timeout's own codes: 124 after the signal, 137 after the kill that follows it.
        if { [ "$status" -eq 124 ] || [ "$status" -eq 137 ]; } && [ "$timeouts" -lt "$REVIEW_RETRIES" ]; then
          timeouts=$((timeouts + 1))
          verdicts="$verdicts${verdicts:+,}timeout"
          { printf '### Review %s: timeout\n\n' "$reviews"; cat "$here/review.md"
            printf 'Another reviewer reviews the same commits.\n\n'; } >>"$run/review.md"
          continue
        fi ;;
    esac
    verdicts="$verdicts${verdicts:+,}$verdict"
    { printf '### Review %s: %s\n\n' "$reviews" "$verdict"; cat "$here/review.md"; echo; } >"$here/entry.md"
    cat "$here/entry.md" >>"$run/review.md"
    if [ "$verdict" = pass ]; then
      passes=$((passes + 1))
      [ "$passes" -lt "$REVIEW_PASSES" ] || return 0
      continue
    fi
    [ "$verdict" = fix ] || return 0
    cat "$here/entry.md" >>"$run/faults.md"
    passes=0

    if [ "$rounds" -ge "$MAX_REWORK" ]; then
      verdict=human
      printf 'Faults are left after %s repair sessions; the maintainer decides.\n' "$rounds" >>"$run/review.md"
      return 0
    fi
    rounds=$((rounds + 1))
    new_tree "rework-$rounds" "$tested"
    { cat "$TEXTS/rework.md"; ticket_and_text
      printf '\n# The last review\n\n'; cat "$here/review.md"; } >"$run/prompt.txt"
    session rework "$SESSION_TIMEOUT" "$PI_ARGS"
    case "$(word outcome)" in
      pr) why=""; accept || true ;;
      blocked|needs-human) why="$(take body.md 30000)"; [ -n "$why" ] || why="It gave no reason." ;;
      *) why="It ended without an outcome (exit $status, $seconds s)." ;;
    esac
    if [ -n "$why" ]; then
      # What was tested before stays; the maintainer gets it with the open points.
      verdict=human
      printf '### Repair %s did not succeed\n\n%s\n' "$rounds" "$why" >>"$run/review.md"
      return 0
    fi
  done
}

# protected: the changed files that always need the maintainer, one per line: the rules, the
# allow-list, the loop, the gate and its tests, and every test file that disappears.
protected() {
  git diff --no-renames --name-only "$base" "$tested" | while IFS= read -r file; do
    case "$file" in
      *AGENTS.md|*AGENTS.override.md|*CLAUDE.md|.pi/*|.agents/*|.github/*|.gitignore|.gitattributes|\
      docs/reference/ALLOWED-HOSTS|tools/loop/*|tools/preflight.sh|tools/guard-repo.sh|\
      tools/install-hooks.sh|tools/test-areas.sh|tools/fetch-reference.sh|\
      tests/run.sh|tests/lib.sh|tests/tools/*|tests/loop/*) printf '%s\n' "$file" ;;
    esac
  done
  git diff --no-renames --diff-filter=D --name-only "$base" "$tested" -- tests |
    sed 's/$/ (deleted)/'
}

# publish: push $tested, open the pull request or bring the one in $pr up to date, post the review
# and, when everything allows it, merge. Sets `pr`, `merged` and, when it is the maintainer's turn,
# label=needs-human. With hold=yes the maintainer merges whatever the verdict is.
publish() {
  sha=$(git rev-parse "$tested")
  guarded=$(protected)
  homeless=$(later_check "$run/later.md")
  { printf 'Closes #%s\n\n' "$number"; cat "$run/pr-text.md"
    if [ -s "$run/later.md" ]; then printf '\n\n## Left for later\n\n'; cat "$run/later.md"; fi
    printf '\n\n**Driver**\n- `sh tools/preflight.sh` passed on a fresh clone of `%s`, in the sandbox without a network.\n' \
      "$(git rev-parse --short "$sha")"; } >"$run/pr-body.md"
  if ! publishable "$base" "$run/review.md"; then
    mv "$run/review.md" "$run/review-unpublished.md"
    verdict=human
    echo "The review stays unpublished: the check of what would become public stopped. The maintainer finds it in the run's review-unpublished.md." >"$run/review.md"
  fi

  # --no-verify: the pre-push hook would test the files of this checkout, outside the sandbox.
  # The commits that go out were tested in accept().
  retried git push -q --no-verify origin "$tested:refs/heads/$branch" >"$run/push.log" 2>&1 ||
    die "git push failed, see $run/push.log"
  if [ -n "$pr" ]; then
    gh pr edit "$pr" --title "$(cat "$run/pr-title.txt")" --body-file "$run/pr-body.md" >"$run/pr.log" 2>&1 ||
      die "gh pr edit failed, see $run/pr.log"
  else
    gh pr create --head "$branch" --base "${BASE#origin/}" --title "$(cat "$run/pr-title.txt")" \
      --body-file "$run/pr-body.md" >"$run/pr.log" 2>&1 || die "gh pr create failed, see $run/pr.log"
    pr=$(gh pr list --head "$branch" --state open --json number --jq '.[0].number // empty')
    [ -n "$pr" ] || die "no open pull request for $branch after gh pr create"
  fi

  # The merge may be the maintainer's, days later: what is left for later waits under the number.
  mkdir -p "$RUNS/later"
  cp "$run/later.md" "$RUNS/later/$pr.md"

  # Who merges. Every way that is not a clear yes leaves the merge to the maintainer.
  retried git fetch origin >>"$run/fetch.log" 2>&1 || die "git fetch origin failed, see $run/fetch.log"
  label=""
  if [ "$verdict" != pass ]; then label=needs-human note="The maintainer decides."
  elif [ -n "$guarded" ]; then label=needs-human note="The maintainer merges: protected files changed."
  elif [ -n "$homeless" ]; then label=needs-human note="The maintainer merges: something is left for later that no open ticket takes."
  elif [ "$hold" = yes ]; then label=needs-human note="The maintainer merges: an earlier review asked for a decision."
  elif [ "$MERGE" != 1 ]; then note="The maintainer merges: the loop's merge switch is off."
  elif [ "$(git rev-parse "refs/remotes/$BASE")" != "$base" ]; then
    label=needs-human note="The maintainer merges: $BASE moved since the tests ran."
  else note="The driver merges into ${BASE#origin/}."
  fi
  { printf '## Review by the loop: %s\n\n' "$verdict"; cat "$run/review.md"
    [ -z "$guarded" ] || { printf '\nProtected files:\n'; printf '%s\n' "$guarded" | sed 's/.*/- `&`/'; }
    printf '\n**%s**\n' "$note"; } >"$run/review-comment.md"
  gh pr comment "$pr" --body-file "$run/review-comment.md" >/dev/null || die "gh pr comment failed"
  case "$note" in "The driver merges"*) ;; *) return 0 ;; esac

  # The squash commit's message is the pull request's title and text, which passed the check of
  # what becomes public and the review; the branch's own messages do not reach the target branch.
  # A fault only in one of them cost #168 a repair.
  # GitHub may still be working out whether a new pull request can be merged.
  try=1
  until gh pr merge "$pr" --squash --match-head-commit "$sha" --subject "$(cat "$run/pr-title.txt") (#$pr)" \
      --body-file "$run/pr-text.md" >>"$run/merge.log" 2>&1; do
    if [ "$try" -ge 4 ]; then
      label=needs-human
      echo "The merge failed; the maintainer merges." >"$run/merge-comment.md"
      gh pr comment "$pr" --body-file "$run/merge-comment.md" >/dev/null
      return 0
    fi
    try=$((try + 1)); sleep "${MERGE_WAIT:-10}"
  done
  merged=yes
  if [ -n "$mile" ]; then close_ticket "$number" "$pr"; else hand_on "$number" "$pr"; fi
}

# usage_lines: the sums over the run's sessions and one line for each.
# sessions.txt: <n>-<kind> <seconds> <exit> <turns> <input> <output> <cache read> <cost>
usage_lines() {
  awk '{ s += $2; t += $4; i += $5; o += $6; c += $7; d += $8
         line = line sprintf("session %s seconds %s exit %s turns %s cost %s\n", $1, $2, $3, $4, $8) }
       END { printf "seconds %d\nturns %d\ninput_tokens %d\noutput_tokens %d\ncache_read_tokens %d\ncost %.6g\n%s", s, t, i, o, c, d, line }' \
    "$run/sessions.txt"
}

# record: the run's summary. `hold` is written only when it is set, for the next renew.
record() {
  { [ -z "$mile" ] || printf 'milestone %s\n' "$mile"
    printf 'ticket %s\nbranch %s\noutcome %s\nverdict %s\nverdicts %s\nrework %s\nprotected %s\nmerged %s\n' \
      "$number" "$branch" "$outcome" "$verdict" "${verdicts:-none}" "$rounds" \
      "$([ -n "$guarded" ] && echo yes || echo no)" "$merged"
    [ -z "$hold" ] || printf 'hold %s\n' "$hold"
    usage_lines
  } >"$run/summary.txt"
  say "ticket #$number: $outcome, verdict $verdict, merged $merged"
}

# write_ticket: the ticket's text and the owner's comments; a comment by anyone else is left out.
# The sessions also get the open tickets, /in/tickets.md: they have no GitHub to look in.
write_ticket() {
  mkdir -p "$run/in"
  jq -r --argjson map "$MAP_TICKET" --arg own "$number" '
    map(select(.state == "OPEN" and .number != $map and (.number | tostring) != $own)) | sort_by(.number) | .[]
    | "- #\(.number) \(.title)" + (if .milestone.title then " (\(.milestone.title))" else "" end)' "$RUNS/tickets.json" >"$run/in/tickets.md"
  { printf '# Ticket #%s: %s\n\n' "$number" "$title"
    gh issue view "$number" --json body,comments |
      jq -r --arg owner "$OWNER" '.body, (.comments[]? | select(.author.login == $owner) | "\n## Comment\n\n" + .body)'
  } >"$run/ticket.md"
}

# clean_up: after a push the clones and the loop's refs go; they hold a build each.
clean_up() {
  for other in "$TREES/$id"/*/; do copy_pages "${other%/}" "$ROOT"; done
  rm -rf "${TREES:?}/$id"
  git for-each-ref --format='delete %(refname)' "refs/loop/$id/" | git update-ref --stdin
}

# start_run <what>: the folder and the names of one run of the driver, a ticket's or its own.
start_run() {
  id="$(date +%Y%m%d-%H%M%S)-$1"
  # A second run of the same name within a second waits for its own.
  while [ -e "$RUNS/$id" ] || [ -e "$TREES/$id" ]; do
    sleep 1; id="$(date +%Y%m%d-%H%M%S)-$1"
  done
  run="$RUNS/$id"
  new="refs/loop/$id/new" tested="refs/loop/$id/tested"
}

# play: start the game on the main branch, unless that was done for this commit. Sets `stop`, the
# line that ended it. runs/frontier.tsv keeps one line per commit: <commit> <date> <line> <branch>.
# A run that ended after another number of frames than PLAY_FRAMES is done again.
play() {
  main=$(git rev-parse "refs/remotes/$BASE")
  [ -f "$RUNS/frontier.tsv" ] || : >"$RUNS/frontier.tsv"
  case "$(tail -n 1 "$RUNS/frontier.tsv" | cut -f1,3)" in
    "$main	guest: END after $PLAY_FRAMES frames") known=1 ;;
    "$main	guest: END "*) known=0 ;;
    "$main	"*) known=1 ;;
    *) known=0 ;;
  esac
  if [ "$known" = 0 ]; then
    start_run play
    mkdir -p "$run" "$TREES/$id"
    branch=play
    new_tree main "refs/remotes/$BASE"
    played=0
    with_sources "$CHECK_TIMEOUT" "$tree" -- sh -c "$(cat "$TEXTS/play.sh")" play "$PLAY_SECONDS" "$PLAY_FRAMES" \
      >"$run/run.log" 2>&1 || played=$?
    grep -q '^GUEST BUILD: PASS' "$run/run.log" || die "$BASE does not build, see $run/run.log"
    sh "$TEXTS/stop-line.sh" "$run/run.log" "$played" >"$run/stop.txt"
    printf '%s\t%s\t%s\t%s\n' "$main" "$(date +%Y-%m-%dT%H:%M:%S)" "$(cat "$run/stop.txt")" "$BASE" >>"$RUNS/frontier.tsv"
    cp "$run/run.log" "$RUNS/frontier.log"
    rm -rf "${TREES:?}/$id"
  fi
  stop=$(tail -n 1 "$RUNS/frontier.tsv" | cut -f3)
  say "the game on $BASE ends with: $stop"
  same=$(awk -F '\t' '{ if ($3 == last) n++; else n = 0; last = $3 } END { print n + 0 }' "$RUNS/frontier.tsv")
  # A game that runs to its end has nothing left to get past.
  case "$stop" in "guest: END "*) same=0 ;; esac
  if [ "$STALL_LIMIT" -gt 0 ] && [ "$same" -ge "$STALL_LIMIT" ]; then
    die "no progress: $same more states of $BASE ended the game at the same line (STALL_LIMIT=$STALL_LIMIT)"
  fi
}

# covering: the number of an open ticket that is about $stop, or nothing: one that holds the line,
# one that names the missing kernel call, or the one a planner named for this line before.
covering() {
  name=$(printf '%s' "$stop" | sed -n 's/^guest: STOP unimplemented svc 0x[0-9a-f]* \([A-Za-z0-9]*\)$/\1/p')
  told=0
  [ ! -f "$RUNS/covered.tsv" ] ||
    told=$(awk -F '\t' -v l="$stop" '$2 == l { n = $1 } END { print n + 0 }' "$RUNS/covered.tsv")
  jq -r --arg line "$stop" --arg name "$name" --argjson map "$MAP_TICKET" --argjson told "$told" '
    [ .[] | select(.state == "OPEN" and .number != $map)
      | select(.number == $told or ((.title + "\n" + (.body // "")) as $t
          | ($t | contains($line)) or ($name != "" and ($t | test("\\b" + $name + "\\b"))))) ]
    | sort_by(.number) | .[0].number // empty' "$RUNS/tickets.json"
}

# plan: one planner session; the driver creates what plan-check.py accepts. Sets `planned`, the
# number of new tickets, and `proposed`, 1 when the planner wrote any.
plan() {
  start_run plan
  mkdir -p "$run/in" "$TREES/$id"
  number=plan branch=plan sessions=0 planned=0
  base=$(git rev-parse "refs/remotes/$BASE")
  : >"$run/sessions.txt"
  printf '%s\n' "$stop" >"$run/in/stop.txt"
  if [ -n "$stop" ]; then tail -n 60 "$RUNS/frontier.log" | cut -c1-400; fi >"$run/in/run.log"
  jq -r --argjson map "$MAP_TICKET" '.[] | select(.number == $map) | .body' "$RUNS/tickets.json" >"$run/in/map.md"
  jq -r --argjson map "$MAP_TICKET" '
    (map(select(.state == "OPEN" and .number != $map)) | sort_by(.number) | .[]
      | "# #\(.number) \(.title)\nLabels: \([.labels[].name] | join(", "))\n\n\(.body)\n"),
    "# Closed tickets\n",
    (map(select(.state != "OPEN")) | sort_by(.number) | .[] | "- #\(.number) \(.title)")' \
    "$RUNS/tickets.json" >"$run/in/tickets.md"
  if [ -n "$mile" ]; then
    { printf '# %s\n\n' "$mile_title"; cat "$picks.text"; printf '\n## Its tickets\n\n'
      jq -r --argjson m "$mile" '.[] | select(.milestone.number == $m) | "- #\(.number) \(.title) (\(.state))"' "$RUNS/tickets.json"
    } >"$run/in/milestone.md"
  fi
  new_tree plan "refs/remotes/$BASE"
  cp "$TEXTS/plan.md" "$run/prompt.txt"
  session plan "$SESSION_TIMEOUT" "$PI_ARGS"

  covered=$(word covered | tr -cd '0-9')
  if [ -n "$covered" ] && jq -e --argjson n "$covered" --argjson map "$MAP_TICKET" \
      'any(.[]; .number == $n and .number != $map and .state == "OPEN")' "$RUNS/tickets.json" >/dev/null; then
    printf '%s\t%s\n' "$covered" "$stop" >>"$RUNS/covered.tsv"
    say "ticket #$covered covers the line"
  fi
  python3 -I "$TEXTS/plan-check.py" "$out/tickets" "$RUNS/tickets.json" >"$run/accepted.jsonl" 2>"$run/refused.log" ||
    die "plan-check.py failed, see $run/refused.log"
  while IFS= read -r refusal; do say "$refusal"; done <"$run/refused.log"
  proposed=0
  if [ -s "$run/accepted.jsonl" ] || [ -s "$run/refused.log" ]; then proposed=1; fi

  # made.tsv: <proposal> <ticket>. A ticket's text names another proposal by its number on GitHub,
  # or by its title when that one does not exist yet; "proposal 2" would mean nothing there.
  : >"$run/made.tsv"
  jq -r '"\(.file)\t\"\(.title)\""' "$run/accepted.jsonl" >"$run/titles.tsv"
  while IFS= read -r proposal; do
    get() { printf '%s' "$proposal" | jq -r "$1"; }
    n=$(get .file)
    get .title >"$run/title-$n.txt"
    get .body | awk -v made="$run/made.tsv" -v titles="$run/titles.tsv" '
      BEGIN { while ((getline line < titles) > 0) { split(line, a, "\t"); gsub(/[&\\]/, "", a[2]); name[a[1]] = a[2] }
              while ((getline line < made) > 0) { split(line, a, "\t"); to[a[1]] = "#" a[2] } }
      { for (p in to) gsub("proposal " p, to[p]) }
      !/Blocked by/ { for (p in name) gsub("proposal " p, name[p]) }
      { print }' >"$run/body-$n.md"
    if grep -q 'Blocked by.*proposal [0-9]' "$run/body-$n.md"; then
      say "plan: STOP $n.md: it waits for a proposal that was not created"
      continue
    fi
    printf '\n---\nWritten by the loop'"'"'s planner at `%s`.\n' "$(git rev-parse --short "$base")" >>"$run/body-$n.md"
    if ! publishable "$base" "$run/title-$n.txt" "$run/body-$n.md"; then
      say "plan: STOP $n.md: the check of what would become public stopped, see $here/publish.log"
      continue
    fi
    # release.sh gives `ready` to a ticket whose blockers are closed; one without any starts here.
    label=ready
    if [ "$(get .guarded)" = true ]; then label=needs-human
    elif grep -q 'Blocked by.*#[0-9]' "$run/body-$n.md"; then label=""; fi
    made=$(gh issue create --title "$(cat "$run/title-$n.txt")" --body-file "$run/body-$n.md" \
      --label planned ${label:+--label "$label"} ${mile:+--milestone "$mile_title"} </dev/null | grep -oE '[0-9]+$') || die "gh issue create failed"
    printf '%s\t%s\n' "$n" "$made" >>"$run/made.tsv"
    planned=$((planned + 1))
    say "new ticket #$made: $(cat "$run/title-$n.txt")"
  done <"$run/accepted.jsonl"

  { printf 'plan %s\n' "$(git rev-parse --short "$base")"
    [ -z "$mile" ] || printf 'milestone %s\n' "$mile"
    printf 'stop %s\nnew_tickets %s\nrefused %s\n' "$stop" \
      "$(cut -f2 "$run/made.tsv" | tr '\n' ' ')" "$(wc -l <"$run/refused.log")"
    usage_lines; } >"$run/summary.txt"
  rm -rf "${TREES:?}/$id"
}

# all_tickets: every ticket of the owner, in runs/tickets.json.
all_tickets() {
  retried sh -c 'gh issue list --state all --limit 1000 --json number,title,body,labels,state,author,milestone >"$1.raw" && [ -s "$1.raw" ]' \
    _ "$RUNS/tickets.json" || return 1
  jq --arg owner "$OWNER" 'map(select(.author.login == $owner))' "$RUNS/tickets.json.raw" >"$RUNS/tickets.json.new" &&
    mv "$RUNS/tickets.json.new" "$RUNS/tickets.json" && rm "$RUNS/tickets.json.raw"
}

# A driver that stops in the middle of a ticket gives it back, and one that stops in the middle of a
# milestone still reports.
active="" ended="" mile_pr="" started=$(date +%Y%m%d-%H%M%S) picks=$(mktemp)
give_back() {
  rc=$?
  [ -z "$active" ] || gh issue edit "$active" --add-label ready --remove-label in-progress >/dev/null || true
  if [ -n "$mile" ] && [ "$DRY_RUN" = 0 ] && [ -f "$RUNS/tickets.json" ]; then
    all_tickets || true
    if report; then say "report: $report"; else say "the report could not be written"; fi
  fi
  rm -f "$picks" "$picks.text"
  exit "$rc"
}
trap give_back EXIT
trap 'exit 130' INT TERM HUP

if [ "$DRY_RUN" = 0 ]; then
  mkdir -p "$RUNS" "$TREES"
  exec 9>"$RUNS/.lock"
  flock -n 9 || die "another loop is running ($RUNS/.lock)"
  [ -s "$IMPORT/code.elf" ] ||
    die "no imported game image at $IMPORT: run build/romtool import <dump> --out build/import"
  if [ -n "$OKARINA" ] && [ ! -d "$OKARINA_REF" ]; then
    # Tracked files of one commit only: the checkout itself also holds dumps and a signing key.
    git clone -q --no-hardlinks --no-checkout "$OKARINA" "$OKARINA_REF.new" &&
      git -C "$OKARINA_REF.new" checkout -q --detach "$OKARINA_COMMIT" ||
      die "cannot prepare the reference checkout from $OKARINA"
    mv "$OKARINA_REF.new" "$OKARINA_REF"
  fi
fi

done_count=0
blocked_row=0

if [ -n "$MILESTONE" ]; then
  pick_milestone || { mile=""; say "END after 0 tickets"; exit 0; }
  if [ "$DRY_RUN" = 0 ]; then
    enter_milestone
    all_tickets
    settle
    all_tickets
    take_back
  else say "milestone $mile: $mile_title, branch $mile_branch, goal: $goal"
  fi
fi

while :; do
  if [ "$MAX_TICKETS" -gt 0 ] && [ "$done_count" -ge "$MAX_TICKETS" ]; then
    ended="MAX_TICKETS=$MAX_TICKETS"; break
  fi
  if [ -e "$RUNS/STOP" ]; then
    rm "$RUNS/STOP"; ended="runs/STOP"; say "runs/STOP ends the loop between two tickets"; break
  fi
  if [ "$DRY_RUN" = 0 ]; then
    retried git fetch --prune origin >"$RUNS/fetch.log" 2>&1 || die "git fetch origin failed, see $RUNS/fetch.log"
    all_tickets || die "cannot read the tickets"
    if [ -n "$mile" ]; then settle; fi
    MILE=$mile sh "$ROOT/tools/loop/release.sh" || die "release.sh failed"
  fi
  ticket=$(next_ticket)
  if [ -n "$mile" ] && [ "$DRY_RUN" = 0 ] && [ -z "$ticket" ] && renew; then
    done_count=$((done_count + 1)); continue
  fi
  if [ "$DRY_RUN" = 0 ] && [ "$PLAN" = 1 ]; then
    # A milestone whose goal is its tickets does not depend on how far the game gets.
    if [ -z "$mile" ] || [ -n "$goal_line" ]; then play; fi
    case "$stop" in "guest: END "*)
      goal_reached || die "the game ran to its end, but the goal is $goal_line: PLAY_FRAMES=$PLAY_FRAMES does not fit it" ;;
    esac
    all_tickets
    # One plan per state of main and line: the same question gives no better answer.
    asked="$(git rev-parse "refs/remotes/$BASE") $stop"
    if [ -n "$mile" ] && complete; then
      # A goal of tickets is reached when the planner, asked on this state of the branch with
      # every ticket closed, finds nothing more the milestone asks for: it writes at most three
      # tickets at a time, and milestone 4 ended after its first three with two rows left.
      if [ -n "$goal_line" ] || [ "$(cat "$RUNS/asked.txt" 2>/dev/null)" = "$asked closed" ]; then finish; break; fi
      say "planning: every ticket is closed; does the milestone ask for more"
      plan
      if [ "$planned" -eq 0 ] && [ "$proposed" -gt 0 ]; then
        # Not noted in asked.txt: the next start asks again.
        ended="every ticket is closed, and the planner's tickets were not created: $run"; say "$ended"; break
      fi
      if [ "$planned" -eq 0 ]; then printf '%s\n' "$asked closed" >"$RUNS/asked.txt"; finish; break; fi
      MILE=$mile sh "$ROOT/tools/loop/release.sh" || die "release.sh failed"
      all_tickets
      ticket=$(next_ticket)
    fi
    by=""
    [ -z "$stop" ] || by=$(covering)
    if [ -n "$mile" ]; then waiting=$(mile_tickets 'any(.labels[]; .name == "needs-human" or .name == "blocked")' | wc -l)
    else waiting=$(jq '[.[] | select(.state == "OPEN" and any(.labels[]; .name == "in-progress"))] | length' "$RUNS/tickets.json"); fi
    if [ -n "$by" ]; then say "ticket #$by is about it"; fi
    why_plan=""
    if [ -n "$mile" ] && goal_reached && [ -n "$(jq -r --argjson m "$mile" '.[] | select(.milestone.number == $m) | .number' "$RUNS/tickets.json")" ]; then
      : # the goal is reached and only open tickets are left: nothing to plan
    elif [ -n "$stop" ] && [ -z "$by" ] && [ "$(cat "$RUNS/asked.txt" 2>/dev/null)" != "$asked" ]; then why_plan="no ticket is about it"
    elif [ -z "$ticket" ] && [ "$waiting" -eq 0 ] && [ "$(cat "$RUNS/asked.txt" 2>/dev/null)" != "$asked empty" ]; then
      why_plan="no ticket is ready" asked="$asked empty"
    fi
    if [ -z "$ticket" ] && [ -z "$why_plan" ] && [ "$waiting" -gt 0 ]; then say "$waiting tickets wait for the maintainer"; fi
    if [ -n "$why_plan" ]; then
      say "planning: $why_plan"
      plan
      printf '%s\n' "$asked" >"$RUNS/asked.txt"
      MILE=$mile sh "$ROOT/tools/loop/release.sh" || die "release.sh failed"
      ticket=$(next_ticket)
    fi
  fi
  [ -n "$ticket" ] || { ended="no ticket is ready"; say "no ticket with the label ready"; break; }
  number=${ticket%%"	"*}
  title=${ticket#*"	"}
  start_run "$number"

  if [ "$DRY_RUN" != 0 ]; then
    say "ticket #$number: $title"
    say "branch $(branch_name "$number" "$title"), clones $TREES/$id, log $run"
    say "dry run: nothing started (DRY_RUN=0 starts it)"
    break
  fi

  mkdir -p "$run" "$TREES/$id"
  retried git fetch --prune origin >"$run/fetch.log" 2>&1 ||
    die "git fetch origin failed, see $run/fetch.log"
  branch=$(branch_name "$number" "$title")
  base=$(git rev-parse "refs/remotes/$BASE")
  say "ticket #$number: $title"
  say "branch $branch, clones $TREES/$id, log $run"

  active=$number
  gh issue edit "$number" --add-label in-progress --remove-label ready >/dev/null

  write_ticket
  sessions=0 verdicts="" verdict=none rounds=0 pr="" merged=no why="" label="" guarded="" hold=""
  : >"$run/sessions.txt"
  new_tree work "refs/remotes/$BASE"
  cat "$TEXTS/prompt.md" "$run/ticket.md" >"$run/prompt.txt"
  session work "$SESSION_TIMEOUT" "$PI_ARGS"
  case "$(word outcome)" in
    pr) if accept_or_repair; then why=""; review; publish; fi ;;
    needs-human|blocked)
      label=$(word outcome)
      take body.md 60000 >"$run/comment.md"
      if [ ! -s "$run/comment.md" ]; then why="The session ended as $label without a reason."
      elif ! publishable "$base" "$run/comment.md"; then
        mv "$run/comment.md" "$run/comment-unpublished.md"
        why="The session ended as $label. Its reason stays unpublished: the check of what would become public stopped. The maintainer finds it in the run's comment-unpublished.md."
      fi ;;
    *) label=blocked
       why="The session ended without an outcome (exit $status, $seconds s)." ;;
  esac

  if [ -n "$pr" ]; then
    outcome="pr #$pr"
    clean_up
    if [ "$merged" = yes ]; then gh issue edit "$number" --remove-label in-progress >/dev/null
    elif [ -n "$label" ]; then
      gh issue edit "$number" --add-label "$label" --remove-label in-progress >/dev/null
    fi
  else
    outcome=$label
    [ -z "$why" ] || printf '%s\n' "$why" >"$run/comment.md"
    gh issue comment "$number" --body-file "$run/comment.md" >/dev/null
    gh issue edit "$number" --add-label "$label" --remove-label in-progress >/dev/null
  fi
  active=""
  if [ "$verdict" = pass ]; then blocked_row=0; else blocked_row=$((blocked_row + 1)); fi

  record

  done_count=$((done_count + 1))
  if [ "$blocked_row" -ge "$MAX_BLOCKED_IN_A_ROW" ]; then
    die "$blocked_row tickets in a row without a passed review"
  fi
done

say "END after $done_count tickets"
