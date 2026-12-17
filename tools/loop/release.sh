#!/bin/sh
# Releases blocked tickets: gives the label `ready` to every open ticket that
# has none of ready, in-progress, blocked or needs-human, names at least one
# blocker in its body as `Blocked by #N`, and has all of its blockers closed.
# Only tickets by the repository's owner: the repository is public, and a released ticket is
# text a session acts on.
# OWNER names the owner (run.sh sets it); without it GitHub is asked. MILE is a milestone's number:
# only its tickets, because the work behind a closed blocker is on that milestone's branch.
set -eu

for tool in gh jq; do
  command -v "$tool" >/dev/null 2>&1 || {
    printf 'release: STOP missing program: %s\n' "$tool" >&2
    exit 1
  }
done

OWNER=${OWNER:-$(gh repo view --json owner --jq .owner.login)}
[ -n "$OWNER" ] || { echo "release: STOP no repository owner" >&2; exit 1; }

candidates=$(gh issue list --state open --limit 1000 --json number,body,labels,author,milestone |
  jq -r --arg owner "$OWNER" --arg mile "${MILE:-}" '
    .[]
    | select(.author.login == $owner)
    | select($mile == "" or (.milestone.number // "" | tostring) == $mile)
    | select(([.labels[]? | .name]
        | any(. == "ready" or . == "in-progress" or . == "blocked" or . == "needs-human"))
      | not)
    | (.body // "") as $body
    | ($body | split("\n")
        | map(select(test("Blocked by"))
          | [scan("#[0-9]+") | ltrimstr("#")] | unique)
        | add // []) as $blockers
    | select(($blockers | length) > 0)
    | "\(.number)\t\($blockers | join(" "))"
  ')

printf '%s\n' "$candidates" | while IFS=$(printf '\t') read -r number blockers; do
  [ -n "$number" ] || continue
  open=0
  for blocker in $blockers; do
    state=$(gh issue view "$blocker" --json state --jq .state 2>/dev/null || true)
    if [ "$state" != "CLOSED" ]; then
      open=1
      break
    fi
  done
  if [ "$open" -eq 0 ]; then
    gh issue edit "$number" --add-label ready >/dev/null
    printf 'release: #%s ready\n' "$number"
  fi
done
