#!/bin/sh
# The outer loop: one ticket, one fresh Pi session in a sandbox, one clone, one branch.
# tools/loop/README.md says what is built and what is not.
#
# The session has no GitHub access. It commits and leaves its outcome in files; this driver
# tests the commits on a fresh clone, checks what would become public, pushes, opens the pull
# request and sets the labels. Whatever the session leaves behind is data, not trusted code:
# the driver runs no git command and no script in the session's clone outside the sandbox.
#
# Settings (environment):
#   DRY_RUN=1                 print the plan for the next ticket and stop (default)
#   MAX_TICKETS=10            tickets per call
#   MAX_BLOCKED_IN_A_ROW=5    stop after this many tickets in a row without a pull request
#   SESSION_TIMEOUT=3600      seconds one Pi session may take
#   CHECK_TIMEOUT=1800        seconds the driver's own preflight may take
#   PI_ARGS=                  more options for Pi, for example --thinking high
#   BASE=origin/main          the remote branch tickets start from
#   IMPORT=build/import       the imported game image (build/romtool import <dump> --out build/import)
#   OKARINA=~/Projekte/Okarina-RGDS   the reference checkout; empty: none
#   OKARINA_COMMIT=6fb560d... the commit of it the sessions see
#   SANDBOX=tools/loop/sandbox.sh     the sandbox (the tests use a stand-in)
set -eu

DRY_RUN=${DRY_RUN:-1}
MAX_TICKETS=${MAX_TICKETS:-10}
MAX_BLOCKED_IN_A_ROW=${MAX_BLOCKED_IN_A_ROW:-5}
SESSION_TIMEOUT=${SESSION_TIMEOUT:-3600}
CHECK_TIMEOUT=${CHECK_TIMEOUT:-1800}
PI_ARGS=${PI_ARGS:-}
BASE=${BASE:-origin/main}

ROOT=$(git rev-parse --show-toplevel)
RUNS="$ROOT/runs"
TREES="$(dirname "$ROOT")/worktrees"
PROMPT="$ROOT/tools/loop/prompt.md"
IMPORT=${IMPORT:-$ROOT/build/import}
OKARINA=${OKARINA-$HOME/Projekte/Okarina-RGDS}
OKARINA_COMMIT=${OKARINA_COMMIT:-6fb560d253cab814765f3bec71058ef5c8ed8950}
OKARINA_REF="$TREES/okarina-ref"
SANDBOX=${SANDBOX:-$ROOT/tools/loop/sandbox.sh}

say() { printf 'loop: %s\n' "$*"; }
die() { printf 'loop: STOP %s\n' "$*" >&2; exit 1; }

for tool in git gh timeout jq gzip python3 flock; do
  command -v "$tool" >/dev/null 2>&1 || die "missing program: $tool"
done
for file in "$PROMPT" "$SANDBOX" "$ROOT/tools/loop/release.sh" "$ROOT/tools/loop/publish-check.py"; do
  [ -f "$file" ] || die "missing file: $file"
done

# Tickets come from the repository's owner only: the repository is public, and the text of a
# ticket is what the session does.
OWNER=$(gh repo view --json owner --jq .owner.login)
[ -n "$OWNER" ] || die "gh repo view names no owner"
export OWNER

# The oldest open ticket of the owner with the label `ready`, as "<number><TAB><title>"; empty if none.
next_ticket() {
  gh issue list --state open --label ready --search 'sort:created-asc' --limit 100 \
    --json number,title,author |
    jq -r --arg owner "$OWNER" 'map(select(.author.login == $owner)) | .[0] // empty | "\(.number)\t\(.title)"'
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
# cannot touch this repository. Its origin/main is the base the ticket starts from.
fresh_clone() {
  git init -q -b loop-empty "$1" &&
  git -C "$1" fetch -q --no-tags "$ROOT" "$2:refs/heads/$3" "refs/remotes/$BASE:refs/remotes/$BASE" &&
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

# take <file name> <most bytes>: a file the session left in /out, if it is a plain file. A link
# would point at a file of this machine, and its text would be published.
take() {
  [ -f "$run/out/$1" ] && [ ! -L "$run/out/$1" ] || return 0
  head -c "$2" "$run/out/$1"
}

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
  { git log -p -m --no-ext-diff --no-textconv --format='%H%n%an%n%B' "$base..$last"; cat "$@"; } |
    python3 -I "$ROOT/tools/loop/publish-check.py" "$IMPORT/code.elf" >"$run/publish.log" 2>&1
}

# publish: from the session's files to an open pull request. Sets `pr`, or `why` (and `label`).
publish() {
  label=blocked
  # The commits leave the sandbox as a bundle: no git of this driver reads the session's clone.
  if ! sandboxed "$CHECK_TIMEOUT" "$tree" --out "$run/out" -- \
      git bundle create -q /out/branch.bundle "refs/heads/$branch" "^$base" >"$run/bundle.log" 2>&1 ||
     [ ! -f "$run/out/branch.bundle" ] || [ -L "$run/out/branch.bundle" ]; then
    why="The session reported a pull request but left no commits on its branch."; return 0
  fi
  if ! git -c fetch.fsckObjects=true fetch -q --no-tags "$run/out/branch.bundle" \
      "+refs/heads/$branch:$ref" >>"$run/bundle.log" 2>&1; then
    why="The session's commits could not be read."; return 0
  fi

  title_line=$(take title 200 | head -n 1 | tr -d '\r\t')
  [ -n "$title_line" ] || title_line=$title
  { printf 'Closes #%s\n\n' "$number"; take body.md 60000
    printf '\n\n**Driver**\n- `sh tools/preflight.sh` passed on a fresh clone of `%s`, in the sandbox without a network.\n' \
      "$(git rev-parse --short "$ref")"; } >"$run/pr-body.md"
  printf '%s\n' "$title_line" >"$run/pr-title.txt"

  if ! publishable "$ref" "$run/pr-title.txt" "$run/pr-body.md"; then
    label=needs-human
    why="The driver did not push: its check of what would become public stopped. The maintainer finds the reason in the run's publish.log."
    return 0
  fi

  fresh_clone "$TREES/$id/check" "$ref" "$branch" >"$run/check-clone.log" 2>&1 ||
    die "the clone for the check failed, see $run/check-clone.log"
  copy_pages "$ROOT" "$TREES/$id/check"
  copy_pages "$tree" "$TREES/$id/check"
  check_status=0
  with_sources "$CHECK_TIMEOUT" "$TREES/$id/check" -- sh tools/preflight.sh >"$run/preflight.log" 2>&1 ||
    check_status=$?
  # The whole line: "PREFLIGHT: PASS (skipped: ...)" is not green.
  if [ "$check_status" -ne 0 ] || [ "$(tail -n 1 "$run/preflight.log")" != "PREFLIGHT: PASS" ]; then
    why="The session reported a pull request, but \`sh tools/preflight.sh\` is not green on a fresh clone of its commits (exit $check_status). Nothing was pushed."
    return 0
  fi

  # --no-verify: the pre-push hook would test the files of this checkout, outside the sandbox.
  # The commits that go out were tested above.
  git push -q --no-verify origin "$ref:refs/heads/$branch" >"$run/push.log" 2>&1 ||
    die "git push failed, see $run/push.log"
  gh pr create --head "$branch" --base "${BASE#origin/}" --title "$title_line" \
    --body-file "$run/pr-body.md" >"$run/pr.log" 2>&1 || die "gh pr create failed, see $run/pr.log"
  pr=$(gh pr list --head "$branch" --state open --json number --jq '.[0].number // empty')
  [ -n "$pr" ] || die "no open pull request for $branch after gh pr create"
  copy_pages "$tree" "$ROOT"
}

# A driver that stops in the middle of a ticket gives it back.
active=""
give_back() {
  rc=$?
  [ -z "$active" ] || gh issue edit "$active" --add-label ready --remove-label in-progress >/dev/null || true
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

while [ "$done_count" -lt "$MAX_TICKETS" ]; do
  if [ "$DRY_RUN" = 0 ]; then
    sh "$ROOT/tools/loop/release.sh" || die "release.sh failed"
  fi
  ticket=$(next_ticket)
  [ -n "$ticket" ] || { say "no ticket with the label ready"; break; }
  number=${ticket%%"	"*}
  title=${ticket#*"	"}
  id="$(date +%Y%m%d-%H%M%S)-$number"
  # The second attempt of one ticket within a second waits for its own name.
  while [ -e "$RUNS/$id" ] || [ -e "$TREES/$id" ]; do
    sleep 1; id="$(date +%Y%m%d-%H%M%S)-$number"
  done
  run="$RUNS/$id"
  tree="$TREES/$id/work"
  ref="refs/loop/$id"

  if [ "$DRY_RUN" != 0 ]; then
    say "ticket #$number: $title"
    say "branch $(branch_name "$number" "$title"), clone $tree, log $run"
    say "dry run: nothing started (DRY_RUN=0 starts it)"
    break
  fi

  mkdir -p "$run/out" "$TREES/$id"
  git fetch --prune origin >"$run/fetch.log" 2>&1 ||
    die "git fetch origin failed, see $run/fetch.log"
  branch=$(branch_name "$number" "$title")
  base=$(git rev-parse "refs/remotes/$BASE")
  say "ticket #$number: $title"
  say "branch $branch, clone $tree, log $run"

  active=$number
  gh issue edit "$number" --add-label in-progress --remove-label ready >/dev/null
  fresh_clone "$tree" "refs/remotes/$BASE" "$branch" >"$run/clone.log" 2>&1 ||
    die "the clone failed, see $run/clone.log"
  copy_pages "$ROOT" "$tree"

  # The ticket's text and the owner's comments; a comment by anyone else is left out.
  { cat "$PROMPT"; printf '# Ticket #%s: %s\n\n' "$number" "$title"
    gh issue view "$number" --json body,comments |
      jq -r --arg owner "$OWNER" '.body, (.comments[]? | select(.author.login == $owner) | "\n## Comment\n\n" + .body)'
  } >"$run/prompt.txt"

  start=$(date +%s)
  status=0
  # PI_ARGS is split into words on purpose.
  # shellcheck disable=SC2086
  with_sources "$SESSION_TIMEOUT" "$tree" --net --out "$run/out" -- \
    pi --no-extensions --no-mcp --no-skills --no-prompt-templates --no-approve --no-session \
    $PI_ARGS --mode json -p "$(cat "$run/prompt.txt")" \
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

  pr="" why="" label=""
  case "$(take outcome 100 | head -n 1 | tr -d ' \r\t')" in
    pr) publish ;;
    needs-human|blocked)
      label=$(take outcome 100 | head -n 1 | tr -d ' \r\t')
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
    blocked_row=0
    # The clones hold a build each; the commits are pushed.
    rm -rf "${TREES:?}/$id"
    git update-ref -d "$ref"
  else
    outcome=$label
    [ -z "$why" ] || printf '%s\n' "$why" >"$run/comment.md"
    gh issue comment "$number" --body-file "$run/comment.md" >/dev/null
    gh issue edit "$number" --add-label "$label" --remove-label in-progress >/dev/null
    blocked_row=$((blocked_row + 1))
  fi
  active=""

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
