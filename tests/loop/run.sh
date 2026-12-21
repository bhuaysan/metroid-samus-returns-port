#!/bin/sh
# tests/loop: the unattended loop (tools/loop): its driver, its checks and its sandbox.
# Run by tests/run.sh, or alone: sh tests/loop/run.sh
. "$(dirname "$0")/../lib.sh"

ROOT=$PWD
FIX=$(cd "$FIX" && pwd)

# (1) The loop's driver against stand-ins for gh, git fetch/push and the sandbox; no network.
# A commit hook exports a relative GIT_INDEX_FILE; the scratch clones must not inherit it.
unset GIT_INDEX_FILE GIT_DIR GIT_WORK_TREE GIT_PREFIX
LP=$FIX/loop; rm -rf "$LP"; mkdir -p "$LP/stub" "$LP/states" "$LP/repo/tools/loop" "$LP/import"
# The load the driver reads (LOADAVG): low, or high enough for LOAD_LIMIT=8.
echo "1.00 1.00 1.00 1/100 1" >"$LP/load-low"; echo "40.00 30.00 20.00 1/100 1" >"$LP/load-high"
cp tools/loop/run.sh tools/loop/release.sh tools/loop/prompt.md tools/loop/review.md \
  tools/loop/rework.md tools/loop/review-hints.sh tools/loop/publish-check.py \
  tools/loop/plan.md tools/loop/plan-check.py tools/loop/stop-line.sh tools/loop/play.sh tools/loop/milestone.sh \
  tools/loop/report.py tools/loop/retro.md tools/loop/start.sh "$LP/repo/tools/loop/"
for s in tdd diagnosing-bugs codebase-design code-review to-tickets retro writing-for-agents; do
  mkdir -p "$LP/skills/$s"; echo "The skill $s" >"$LP/skills/$s/SKILL.md"
done
REAL_GIT=$(command -v git)
# The driver's own traffic with GitHub is `git fetch` and `git push`; its local fetches start
# with an option (-C, -c) and run for real.
cat >"$LP/stub/git" <<STUB
#!/bin/sh
case "\${1:-}" in
  fetch) printf '%s\n' "\$*" >>"\${FAKE_LOG:?}/git"; exit 0 ;;
  push) printf '%s\n' "\$*" >>"\${FAKE_LOG:?}/git"
    for a in "\$@"; do :; done
    "$REAL_GIT" log -1 --format=%s "\${a%%:*}" >"\$FAKE_LOG/pushed"
    # FAKE_MOVE_MAIN: somebody else's merge arrives with the fetch after the push.
    [ -z "\${FAKE_MOVE_MAIN:-}" ] || "$REAL_GIT" update-ref refs/remotes/origin/main HEAD
    exit 0 ;;
esac
exec "$REAL_GIT" "\$@"
STUB
# The sandbox: a session is a script, run in the clone with $OUT for /out. $FAKE_SESSION does
# the work, $FAKE_REWORK repairs; review n gives word n of $FAKE_VERDICTS (default: pass).
# `silent` writes no verdict; `slow` writes none and ends as timeout(1) does, with 124.
cat >"$LP/stub/sandbox.sh" <<'STUB'
#!/bin/sh
set -eu
printf '%s\n' "$*" | head -n 1 >>"$FAKE_LOG/sandbox"
tree=$1 OUT=""; shift
while [ "$1" != -- ]; do
  case "$1" in
    --out) OUT=$2; shift 2 ;;
    --ro) [ "$3" != /in ] || export IN="$2"; shift 3 ;;
    *) shift ;;
  esac
done
shift
export OUT
cd "$tree"
case "$1" in
  pi) case "$OUT" in
        *-review/out)
          echo x >>"$FAKE_LOG/reviews"
          n=$(wc -l <"$FAKE_LOG/reviews")
          v=$(echo "${FAKE_VERDICTS:-pass}" | cut -d ' ' -f "$n")
          case "$v" in
            ""|silent) ;;
            slow) rc=124 ;;
            *) echo "$v" >"$OUT/verdict"; echo "Reason $n" >"$OUT/review.md" ;;
          esac ;;
        *-rework/out) sh "$FAKE_REWORK" ;;
        *-retro/out) ls -R "$IN" >"$FAKE_LOG/in-retro"; echo "Vorschlag eins" >"$OUT/retro.md"
          [ -z "${FAKE_LEFT:-}" ] || printf '%s\n' "$FAKE_LEFT" >"$OUT/left.md" ;;
        *-plan/out) echo x >>"$FAKE_LOG/plans"; sh "$FAKE_PLAN" ;;
        *) if [ -n "${FAKE_SESSION:-}" ]; then sh "$FAKE_SESSION"; fi ;;
      esac
      if [ -n "${FAKE_EVENTS:-}" ]; then cat "$FAKE_EVENTS"; fi
      exit "${rc:-0}" ;;
  git) shift 5; exec git bundle create -q "$OUT/branch.bundle" "$@" ;;
  sh) if [ "$2" = -c ]; then  # the game: play.sh's text, its name, the seconds and the frames
        echo "$5 $6" >>"$FAKE_LOG/plays"
        [ ! -f next-stop ] || FAKE_STOP=$(cat next-stop)
        FAKE_STOP=${FAKE_END:-${FAKE_STOP:-}}  # FAKE_END: whatever the checkout holds
        printf '%s\n' "${FAKE_BUILD:-GUEST BUILD: PASS build/guest/guest}" "guest: enter" "${FAKE_STOP:-}"
        case "${FAKE_STOP:-}" in "guest: END "*) exit 4 ;; esac
        exit 3
      fi
      git log -1 --format=%s >>"$FAKE_LOG/preflight"
      # FAKE_RED: the subject of the one commit that is not green. FAKE_RED_ONCE: the first run fails.
      [ "$(git log -1 --format=%s)" != "${FAKE_RED:-}" ] || { echo "PREFLIGHT: FAIL"; exit 1; }
      if [ -n "${FAKE_RED_ONCE:-}" ] && [ ! -e "$FAKE_LOG/red-once" ]; then
        : >"$FAKE_LOG/red-once"; echo "PREFLIGHT: FAIL"; exit 1
      fi
      printf '%s\n' "${FAKE_PREFLIGHT:-PREFLIGHT: PASS}" ;;
esac
STUB
cat >"$LP/stub/gh" <<'STUB'
#!/bin/sh
printf '%s\n' "$*" >>"${FAKE_LOG:?}/gh"
next=""
for a in "$@"; do
  [ "$next" != 1 ] || cat "$a" >>"$FAKE_LOG/public"
  next=""; [ "$a" != --body-file ] || next=1
done
case "${1:-} ${2:-}" in
  "repo view") echo owner ;;
  "issue list")
    case "$*" in
      *"number,title,author,labels,milestone"*)
        if [ -s "$FAKE_LOG/created" ]; then printf '%s\n' "${FAKE_READY_AFTER:-[]}"
        else printf '%s\n' "${FAKE_READY:-[]}"; fi ;;
      *"--state all"*) if [ -n "${FAKE_TICKETS:-}" ]; then cat "$FAKE_TICKETS"; else echo '[]'; fi ;;
      *"number,body,labels,author,milestone"*)
        if [ -n "${FAKE_ISSUES_JSON:-}" ]; then cat "$FAKE_ISSUES_JSON"; else printf '[]\n'; fi ;;
      *) echo "fake gh: unexpected issue list: $*" >&2; exit 1 ;;
    esac ;;
  "issue view")
    num=$3
    case "$*" in
      *"--json body,comments"*)
        if [ -n "${FAKE_LONG:-}" ]; then
          head -c "$FAKE_LONG" /dev/zero | tr '\0' x | jq -Rs '{body: ., comments: []}'; exit 0
        fi
        printf '%s\n' '{"body":"Ticket body","comments":[
          {"author":{"login":"owner"},"body":"Owner comment"},
          {"author":{"login":"stranger"},"body":"Stranger comment"}]}' ;;
      *"--json state"*)
        if [ -n "${FAKE_STATE_DIR:-}" ] && [ -f "$FAKE_STATE_DIR/$num" ]; then
          cat "$FAKE_STATE_DIR/$num"
        else
          printf 'OPEN\n'
        fi ;;
      *) echo "fake gh: unexpected issue view: $*" >&2; exit 1 ;;
    esac ;;
  "issue edit"|"issue comment"|"pr create"|"pr comment") : ;;
  "issue create")
    echo x >>"$FAKE_LOG/created"
    echo "https://github.com/owner/repo/issues/$((199 + $(wc -l <"$FAKE_LOG/created")))" ;;
  "pr merge") exit "${FAKE_MERGE_EXIT:-0}" ;;
  "pr list") echo 41 ;;
  *)
    echo "fake gh: unexpected: $*" >&2; exit 1 ;;
esac
STUB
chmod +x "$LP/stub/git" "$LP/stub/gh"

git -C "$LP/repo" init -q -b main
git -C "$LP/repo" config user.name test
git -C "$LP/repo" config user.email test@example.com
git -C "$LP/repo" config commit.gpgsign false
echo runs/ >"$LP/repo/.gitignore"
git -C "$LP/repo" add .
git -C "$LP/repo" commit -q -m base
LP_MAIN=$(git -C "$LP/repo" rev-parse HEAD)
echo remote-base >"$LP/repo/remote-base.txt"
echo rules >"$LP/repo/AGENTS.md"
mkdir -p "$LP/repo/tests/area"; echo old >"$LP/repo/tests/area/t_old.c"
printf '%s\n' 'echo old' '[ "$a" -gt 0 ] || exit 1' '[ "$b" -gt 0 ] || exit 1' 'echo "FAIL: gone"' >"$LP/repo/tests/area/run.sh"
git -C "$LP/repo" add remote-base.txt AGENTS.md tests
git -C "$LP/repo" commit -q -m remote-base
git -C "$LP/repo" update-ref refs/remotes/origin/main HEAD
LP_REMOTE=$(git -C "$LP/repo" rev-parse HEAD)
git -C "$LP/repo" reset -q --hard "$LP_MAIN"
# A stand-in for the game image: 4 KiB that no program holds.
python3 -c 'import hashlib,sys
sys.stdout.buffer.write(b"".join(hashlib.sha256(b"image %d" % i).digest() for i in range(128)))' >"$LP/import/code.elf"
IMAGE_WORDS=$(python3 -c 'import struct,sys
print(", ".join("0x%08x" % w for w in struct.unpack("<4I", open(sys.argv[1], "rb").read()[1001:1017])))' "$LP/import/code.elf")

EV=$LP/events.jsonl
cat >"$EV" <<'JSONL'
{"type":"session","version":3,"id":"x"}
{"type":"message_end","message":{"role":"user","content":"hello"}}
{"type":"message_end","message":{"role":"assistant","usage":{"input":100,"output":10,"cacheRead":20,"cacheWrite":5,"totalTokens":135,"cost":{"input":0.0005,"output":0.001,"cacheRead":0.0002,"cacheWrite":0,"total":0.001}}}}
{"type":"message_end","message":{"role":"assistant","usage":{"input":200,"output":20,"cacheRead":30,"cacheWrite":0,"totalTokens":250,"cost":{"input":0.001,"output":0.0015,"cacheRead":0.0005,"cacheWrite":0,"total":0.002}}}}
{"type":"turn_end","message":{"role":"assistant","usage":{"input":999,"output":99,"cacheRead":99,"cacheWrite":0,"totalTokens":9999,"cost":{"input":9,"output":9,"cacheRead":9,"cacheWrite":0,"total":27}}},"toolResults":[]}
{"type":"agent_end","messages":[{"role":"assistant","usage":{"input":888,"output":88,"cacheRead":88,"cacheWrite":0,"totalTokens":8888,"cost":{"input":8,"output":8,"cacheRead":8,"cacheWrite":0,"total":24}}},{"role":"assistant","usage":{"input":777,"output":77,"cacheRead":77,"cacheWrite":0,"totalTokens":7777,"cost":{"input":7,"output":7,"cacheRead":7,"cacheWrite":0,"total":21}}}],"willRetry":false}
JSONL

# ready <number> <title> [author]: what GitHub answers for the label `ready`.
ready() { printf '[{"number":%s,"title":"%s","author":{"login":"%s"},"labels":[{"name":"ready"}],"milestone":null}]' "$1" "$2" "${3:-owner}"; }
# loop_run <case> <VAR=value...>: one call of the driver; its logs are $LP/<case>/{gh,git,...}.
loop_run() {
  LOG=$LP/$1; shift
  mkdir -p "$LOG"; : >"$LOG/created"; : >"$LOG/plans"; : >"$LOG/plays"
  : >"$LOG/reviews"; : >"$LOG/gh"; : >"$LOG/git"; : >"$LOG/sandbox"; : >"$LOG/preflight"; : >"$LOG/public"
  (cd "$LP/repo" && env PATH="$LP/stub:$PATH" FAKE_LOG="$LOG" SANDBOX="$LP/stub/sandbox.sh" LOOP_CCACHE="$LP/ccache" \
    IMPORT="$LP/import" OKARINA= SKILLS="$LP/skills" RETRY_WAITS= NET_WAITS= FAKE_STATE_DIR="$LP/states" MERGE_WAIT=0 PLAN=0 DRY_RUN=0 MAX_TICKETS=1 \
    LOADAVG="$LP/load-low" LOAD_LIMIT=8 QUIET_WAIT=0 "$@" \
    sh tools/loop/run.sh)
}
# last_run <ticket>: the directory of its latest run.
last_run() { ls -d "$LP/repo/runs"/*-"$1" 2>/dev/null | tail -n 1; }
# check <label> <command...>: one condition on what a case left behind.
check() {
  label=$1; shift
  if "$@"; then echo "ok:   $label"; else echo "FAIL: $label"; fail=1; fi
}
has() { grep -Fq -- "$2" "$1"; }
lacks() { ! grep -Fq -- "$2" "$1"; }
no_pr() { [ ! -s "$LP/$1/git" ] || lacks "$LP/$1/git" push; }

expect 0 "the loop dry run prints the next ticket" \
  loop_run dry DRY_RUN=1 FAKE_READY="$(ready 7 'Test ticket')"
case "$LAST_OUT" in
  *"loop: ticket #7: Test ticket"*"dry run: nothing started"*)
    if ! grep -Eq 'issue edit|issue comment|pr ' "$LP/dry/gh" && [ ! -s "$LP/dry/sandbox" ] &&
       [ ! -s "$LP/dry/git" ] && [ ! -e "$LP/repo/runs" ] && [ ! -e "$LP/worktrees" ]; then
      echo "ok:   the dry run starts nothing (no edit, session, fetch or clone)"
    else echo "FAIL: the dry run touched GitHub, git or the clones"; fail=1; fi ;;
  *) echo "FAIL: loop dry run output: $LAST_OUT"; fail=1 ;;
esac

expect 0 "the loop runs with a stranger's ready ticket" \
  loop_run stranger FAKE_READY="$(ready 6 'Do this' stranger)"
check "a ticket by anyone but the owner is never started" test ! -s "$LP/stranger/sandbox"

cat >"$LP/session-pr" <<'S'
echo work >work.txt; git add work.txt; git commit -q -m "Add the work"
echo pr >"$OUT/outcome"; echo "The title" >"$OUT/title"; echo "Change, evidence, risk" >"$OUT/body.md"
mkdir -p private/reference/host; echo page >private/reference/host/page
ln -s /etc/passwd private/reference/host/link
S
expect 0 "the loop runs one session with stand-ins" \
  loop_run pr FAKE_READY="$(ready 8 'Session with PR')" FAKE_SESSION="$LP/session-pr" FAKE_EVENTS="$EV"
R=$(last_run 8)
check "a session with a pull request is recorded with the usage of every session and their sum" \
  sh -c 'printf "%s\n" "ticket 8" "branch agent/8-session-with-pr" "outcome pr #41" "verdict pass" \
    "rework 0" "protected no" "merged no" "verdicts pass,pass" "turns 6" "input_tokens 900" \
    "output_tokens 90" "cache_read_tokens 150" "cost 0.009" "session 1-work seconds [0-9]* exit 0 turns 2 cost 0.003" \
    "session 2-review seconds [0-9]* exit 0 turns 2 cost 0.003" |
    while IFS= read -r l; do grep -qx "$l" "$1" || exit 1; done' _ "$R/summary.txt"
check "the session's events are kept compressed" \
  sh -c '[ ! -e "$1/events.jsonl" ] && gzip -dc "$1/events.jsonl.gz" | cmp -s - "$2"' _ "$R/1-work" "$EV"
check "the driver fetches, tests the session's commit and pushes its branch" \
  sh -c 'grep -qx "fetch --prune origin" "$1/git" && grep -qx "Add the work" "$1/preflight" &&
    grep -q "^push .*refs/loop/.*:refs/heads/agent/8-session-with-pr$" "$1/git"' _ "$LP/pr"
check "the pull request carries the session's title and text and closes the ticket" \
  sh -c 'grep -q "pr create --head agent/8-session-with-pr --base main --title The title" "$1/gh" &&
    grep -qx "Closes #8" "$1/public" && grep -q "Change, evidence, risk" "$1/public"' _ "$LP/pr"
check "the prompt holds the ticket and the owner's comment, not a stranger's" \
  sh -c 'grep -q "Ticket body" "$1" && grep -q "Owner comment" "$1" && ! grep -q "Stranger" "$1"' _ "$R/1-work/prompt.txt"
check "the clones and the loop's ref are gone after the pull request" \
  sh -c '[ -z "$(ls "$1")" ] && [ -z "$(git -C "$2" for-each-ref refs/loop)" ]' _ "$LP/worktrees" "$LP/repo"
check "a page the session saved is kept, a link in its place is not" \
  sh -c '[ -f "$1/page" ] && [ ! -e "$1/link" ] && [ ! -L "$1/link" ]' _ "$LP/repo/private/reference/host"
check "release.sh runs before the loop picks a ticket" \
  sh -c '[ "$(grep -n "number,body,labels,author" "$1" | cut -d: -f1)" -lt "$(grep -n "title,author,labels,milestone" "$1" | head -n 1 | cut -d: -f1)" ]' \
  _ "$LP/pr/gh"
check "each kind of session gets its skills, and no other" \
  sh -c 'grep -q -- "--skill /skills/tdd --skill /skills/diagnosing-bugs --skill /skills/codebase-design --mode" "$1/sandbox" &&
    grep -q -- "--ro $2/code-review /skills/code-review --net\|--no-skills .*--skill /skills/code-review --mode" "$1/sandbox" &&
    ! grep -q "/skills/retro\|/skills/to-tickets" "$1/sandbox"' _ "$LP/pr" "$LP/skills"

check "the sessions get the loop's own ccache directory, the driver's preflight none" \
  sh -c '[ -d "$2" ] && grep -- "--net" "$1/sandbox" | grep -q -- "--ccache $2 " &&
    ! grep -- "--net" "$1/sandbox" | grep -vq -- "--ccache $2 " &&
    grep -q "tools/preflight.sh" "$1/sandbox" && ! grep "tools/preflight.sh" "$1/sandbox" | grep -q -- "--ccache"' \
  _ "$LP/pr" "$LP/ccache"

check "the reviewer gets the rules, the ticket and the pull request's text" \
  sh -c 'grep -q "/out/verdict" "$1" && grep -q "Ticket body" "$1" && grep -q "Change, evidence, risk" "$1"' \
  _ "$R/2-review/prompt.txt"
check "the verdict is posted and the maintainer merges: the switch is off" \
  sh -c 'grep -q "Review by the loop: pass" "$1/public" && grep -q "merge switch is off" "$1/public" &&
    ! grep -q "pr merge" "$1/gh" && ! grep -q "needs-human" "$1/gh"' _ "$LP/pr"

# The lists of lines a reviewer must settle, on a change with one line of each kind.
cat >"$LP/session-hints" <<'S'
mkdir -p runtime docs/titles
cat >runtime/x.cpp <<'C'
constexpr unsigned kSite = 0x00123458u;
// The names are the 3dbrew table.
// As round 214 decided.
constexpr unsigned kSize = 0x00400000;
constexpr unsigned kHeap = 0x14000000, kMask = 0x0FFF0FFF;
// ASSUMPTION: the count is one; flips if a page says two (https://example.org/wiki/Listed).
// 3dbrew "Other" (https://example.org/wiki/Other#part).
C
cat >runtime/y.cpp <<'C'
  code = {c(20), rnd(256), int(round(x))};
  // scale_of(240, rows) is round(k x); see card (074-a).
constexpr unsigned kAgain = 0x14000000, kOther = 0x18010000;
C
printf '%s\n' 'echo new' '  [ "$b" -gt 0 ] || exit 1' >tests/area/run.sh
mkdir -p docs/reference; echo "- <https://example.org/wiki/Listed> - sha256 0" >docs/reference/SOURCES.md
echo "site 0x00123458" >docs/titles/t.md
git add -A
S
cat "$LP/session-pr" >>"$LP/session-hints"
expect 0 "the loop runs a change with suspicious lines" \
  loop_run hints FAKE_READY="$(ready 37 'Hints')" FAKE_SESSION="$LP/session-hints"
check "a call such as c(20) or round(x) is no leftover, a card in a comment beside one is" \
  sh -c 'grep -q "imported project (2)" "$1" && ! grep -q "runtime/y.cpp:1:" "$1" && grep -q "runtime/y.cpp:2: " "$1"' \
  _ "$(last_run 37)/2-review/prompt.txt"
check "a guard taken out of a test is listed with its old line; one that only moved is not" \
  sh -c 'grep -q "Checks removed from tests/ (2)" "$1" && grep -q "tests/area/run.sh:2: \[ .\$a. -gt 0 \]" "$1" &&
    grep -q "tests/area/run.sh:4: echo .FAIL: gone" "$1" && ! grep -q "tests/area/run.sh:3: \[" "$1"' _ "$(last_run 37)/2-review/prompt.txt"
check "the reviewer gets the address, the source and the leftover, with file and line" \
  sh -c 'grep -q "runtime/x.cpp:1: constexpr" "$1" && grep -q "runtime/x.cpp:2: // The names" "$1" &&
    grep -q "runtime/x.cpp:3: // As round" "$1" && grep -q "addresses of a game (1)" "$1"' _ "$(last_run 37)/2-review/prompt.txt"
check "and each memory address once, with the count of its other lines, but no mask or small size" \
  sh -c 'grep -q "runtime/x.cpp:5: \[0x14000000, 1 more\] constexpr" "$1" && grep -q "runtime/y.cpp:3: \[0x18010000\] constexpr" "$1" &&
    grep -q "Memory addresses and sizes (2)" "$1"' \
  _ "$(last_run 37)/2-review/prompt.txt"

check "and the assumption, and the page that is not listed, but not the one that is" \
  sh -c 'grep -q "New assumptions (1)" "$1" && grep -q "runtime/x.cpp:6: // ASSUMPTION" "$1" &&
    grep -q "does not list (1)" "$1" && grep -q "runtime/x.cpp:7: https://example.org/wiki/Other$" "$1"' \
  _ "$(last_run 37)/2-review/prompt.txt"

check "without a reference checkout the driver says so, and does not look in the maintainer's copy" \
  sh -c 'grep -q "Checks of the reference that an imported test lacks (0)" "$1" &&
    grep -q "No reference checkout at '"''"'" "$1"' _ "$(last_run 37)/2-review/prompt.txt"

# The checks of an imported test that its reference has and the copy lacks. #87 and #95 imported
# tests cut short, and "Checks removed from tests/" saw none: a new file removes no lines.
RH=$FIX/refhints; rm -rf "$RH"; mkdir -p "$RH/ref/tests/area" "$RH/repo"
cat >"$RH/ref/tests/area/t_x.c" <<'C'
// expect-stop: Thing 0x14000000 size 4
// frames: 3
// A comment that says CHECK is no check.
  CHECK(kept() == 1);        // a comment of the reference
  CHECK(cut() == 2);
  CHECK(moved(0x14001000) == 0);
C
printf '%s\n' '[ "$x" -gt 0 ] || exit 1' >"$RH/ref/tests/area/run.sh"
printf '%s\n' 'CHECK(other() == 1);' >"$RH/ref/tests/area/t_y.c"
(
  cd "$RH/repo" && git init -q && git config user.email t@t && git config user.name t &&
    git commit -q --allow-empty -m base &&
    mkdir -p tests/area && printf '%s\n' '// expect-stop: Thing 0x30000000 size 4' '// frames: 3' \
      '#include "x.h"' '    CHECK(kept() == 1);' '  CHECK(moved(0x30001000) == 0);' >tests/area/t_x.c &&
    printf '%s\n' 'echo new' >tests/area/run.sh && printf '%s\n' 'CHECK(new() == 1);' >tests/area/t_new.c &&
    printf '%s\n' 'int y;' >tests/area/t_y.c &&
    git add -A && git commit -qm import
)
(cd "$RH/repo" && REFERENCE="$RH/ref" sh "$ROOT/tools/loop/review-hints.sh" HEAD~ HEAD) >"$RH/hints.txt" 2>&1
check "an imported test lists the reference's checks it lacks, by the reference's line" \
  sh -c 'grep -q "imported test lacks (4)" "$1" && grep -q "tests/area/t_x.c:5: CHECK(cut() == 2);$" "$1" &&
    grep -q "tests/area/t_x.c:1: \[other numbers\] // expect-stop: Thing 0x14000000 size 4$" "$1" &&
    grep -q "tests/area/t_x.c:6: \[other numbers\] CHECK(moved(0x14001000) == 0);$" "$1" &&
    grep -q "tests/area/t_y.c:1: CHECK(other() == 1);$" "$1"' _ "$RH/hints.txt"
check "but not one kept with other blanks or comments, a comment, a runner or a file of its own" \
  sh -c '! grep -qE "t_x.c:(2|3|4):|area/run.sh|t_new.c" "$1"' _ "$RH/hints.txt"

# The reviewer's verdicts, the repairs and the merge.
cat >"$LP/rework" <<'S'
git log -1 --format=%s >>"$FAKE_LOG/rework"; echo more >>work.txt; git commit -qam "Repair"
echo pr >"$OUT/outcome"; echo "New title" >"$OUT/title"; echo "New text" >"$OUT/body.md"
S
# reviewed <case> <ticket> <VAR=value...>: one ticket whose work session ends as a pull request.
reviewed() {
  c=$1 t=$2; shift 2
  expect 0 "the loop runs the case '$c'" loop_run "$c" FAKE_READY="$(ready "$t" "Case $t")" \
    FAKE_SESSION="$LP/session-pr" FAKE_REWORK="$LP/rework" "$@"
  R=$(last_run "$t")
}
merged() { grep -q "pr merge 41 --squash --match-head-commit" "$LP/$1/gh"; }
not_merged() { ! grep -q "pr merge" "$LP/$1/gh"; }
to_maintainer() { grep -q "issue edit $2 --add-label needs-human --remove-label in-progress" "$LP/$1/gh"; }

reviewed on 20 MERGE=1
check "with the switch on, a passed pull request is merged at the tested commit" merged on
check "and its ticket is not handed to the maintainer" lacks "$LP/on/gh" needs-human
check "and the merge is recorded" grep -qx "merged yes" "$R/summary.txt"
check "the squash commit's message is the pull request's title and text, not the branch's messages" \
  sh -c 'grep -q -- "pr merge 41 --squash --match-head-commit [0-9a-f]* --subject The title (#41) --body-file $2/pr-text.md" "$1/gh"' \
  _ "$LP/on" "$R"

reviewed fixed 21 MERGE=1 FAKE_VERDICTS="fix pass pass"
check "a fix starts a repair on the same commits, then two reviews pass it" \
  sh -c 'grep -qx "Add the work" "$1/rework" && grep -qx "verdicts fix,pass,pass" "$2/summary.txt" &&
    grep -qx "rework 1" "$2/summary.txt"' _ "$LP/fixed" "$R"
check "the repaired commits are tested before they are merged" grep -qx Repair "$LP/fixed/preflight"
check "the repair sees the review, and the next reviewer sees it too" \
  sh -c 'grep -q "Reason 1" "$1/3-rework/prompt.txt" && grep -q "Reason 1" "$1/4-review/prompt.txt"' _ "$R"
check "the pull request has the repaired text, and is merged" \
  sh -c 'grep -q "pr create .*--title New title" "$1/gh" && grep -q "New text" "$1/public" && grep -q "pr merge" "$1/gh"' _ "$LP/fixed"

reviewed second 35 MERGE=1 FAKE_VERDICTS="pass human"
check "one pass alone merges nothing" not_merged second
check "and the second reviewer is not told of the first one's pass" lacks "$R/3-review/prompt.txt" "Reason 1"
reviewed reset 36 MERGE=1 FAKE_VERDICTS="pass fix pass fix pass human"
check "a pass from before a repair does not count after it" \
  sh -c 'grep -qx "verdicts pass,fix,pass,fix,pass,human" "$1/summary.txt" && ! grep -q "pr merge" "$2/gh"' _ "$R" "$LP/reset"

reviewed limit 22 MERGE=1 FAKE_VERDICTS="fix fix fix fix pass"
check "after three repairs the ticket goes to the maintainer, unmerged" \
  sh -c 'grep -qx "verdicts fix,fix,fix,fix" "$1/summary.txt" && grep -qx "rework 3" "$1/summary.txt" &&
    grep -q "Faults are left after 3 repair" "$2/public"' _ "$R" "$LP/limit"
check "and is not merged" not_merged limit
check "and is labelled" to_maintainer limit 22

for v in human silent PASS; do
  reviewed "v-$v" 23 MERGE=1 FAKE_VERDICTS="$v"
  check "the verdict '$v' is not merged" not_merged "v-$v"
  check "the verdict '$v' goes to the maintainer, with a pull request" \
    sh -c 'grep -q "issue edit 23 --add-label needs-human" "$1/gh" && grep -q "pr create" "$1/gh"' _ "$LP/v-$v"
done

# A reviewer that runs out of time says nothing about the commits; #174 and #176 waited for the
# maintainer only for that.
reviewed slow 26 MERGE=1 FAKE_EVENTS="$EV" FAKE_VERDICTS="slow pass pass"
check "a reviewer that runs out of time is followed by another on the same commits" \
  sh -c 'grep -qx "verdicts timeout,pass,pass" "$1/summary.txt" && grep -qx "rework 0" "$1/summary.txt" &&
    [ "$(wc -l <"$2/reviews")" -eq 3 ]' _ "$R" "$LP/slow"
check "and the pull request is merged, with the timeout in its review" \
  sh -c 'grep -q "pr merge 41 --squash" "$1/gh" && grep -q "Review 1: timeout" "$1/public" &&
    grep -q "Another reviewer reviews the same commits" "$1/public"' _ "$LP/slow"
check "each reviewer is told its time" \
  sh -c 'grep -q "This session ends after 30 minutes" "$1/2-review/prompt.txt" &&
    grep -q "This session ends after 30 minutes" "$1/3-review/prompt.txt"' _ "$R"
reviewed slow2 27 MERGE=1 FAKE_EVENTS="$EV" FAKE_VERDICTS="slow slow pass pass"
check "a second reviewer out of time hands the ticket to the maintainer, unmerged" \
  sh -c 'grep -qx "verdicts timeout,human" "$1/summary.txt" && ! grep -q "pr merge" "$2/gh" &&
    grep -q "issue edit 27 --add-label needs-human" "$2/gh"' _ "$R" "$LP/slow2"
reviewed slow0 28 MERGE=1 FAKE_EVENTS="$EV" FAKE_VERDICTS="slow pass pass" REVIEW_RETRIES=0
check "with REVIEW_RETRIES=0 the first one does" \
  sh -c 'grep -qx "verdicts human" "$1/summary.txt" && ! grep -q "pr merge" "$2/gh"' _ "$R" "$LP/slow0"
reviewed quiet 29 MERGE=1 FAKE_EVENTS="$EV" FAKE_VERDICTS="silent pass pass"
check "a reviewer that ends in time without a verdict is not reviewed again" \
  sh -c 'grep -qx "verdicts human" "$1/summary.txt" && ! grep -q "pr merge" "$2/gh"' _ "$R" "$LP/quiet"

echo 'echo blocked >"$OUT/outcome"; echo "Point 1 cannot be done" >"$OUT/body.md"' >"$LP/rework-blocked"
reviewed giveup 24 MERGE=1 FAKE_VERDICTS="fix pass" FAKE_REWORK="$LP/rework-blocked"
check "a repair that gives up goes to the maintainer with its reason" \
  sh -c 'grep -q "Point 1 cannot be done" "$1/public" && ! grep -q "pr merge" "$1/gh" && [ "$(wc -l <"$1/reviews")" -eq 1 ]' _ "$LP/giveup"
check "and is labelled" to_maintainer giveup 24

# A preflight that is red while the machine is busy is run again before any repair; one that is
# red on a quiet machine goes to a repair, as before.
reviewed busy 30 MERGE=1 FAKE_RED_ONCE=1 LOADAVG="$LP/load-high"
check "a preflight red under load runs once more, and no session repairs it" \
  sh -c '[ "$(grep -c "^Add the work$" "$1/preflight")" -eq 2 ] && grep -qx "rework 0" "$2/summary.txt" &&
    [ -s "$2/1-work/preflight-busy.log" ] && grep -q "pr merge" "$1/gh"' _ "$LP/busy" "$R"
reviewed calm 31 MERGE=1 FAKE_RED_ONCE=1
check "a preflight red on a quiet machine goes to a repair" \
  sh -c 'grep -qx "Add the work" "$1/rework" && grep -qx "rework 1" "$2/summary.txt" && [ ! -e "$2/1-work/preflight-busy.log" ]' \
  _ "$LP/calm" "$R"

echo 'echo red >red.txt; git add red.txt; git commit -qm Red; echo pr >"$OUT/outcome"; echo t >"$OUT/body.md"' >"$LP/rework-red"
reviewed redfix 25 MERGE=1 FAKE_VERDICTS="fix pass" FAKE_REWORK="$LP/rework-red" FAKE_RED=Red
check "a repair that is not green is not pushed; the tested commits before it are" \
  sh -c '[ "$(cat "$1/pushed")" = "Add the work" ] && ! grep -q "pr merge" "$1/gh"' _ "$LP/redfix"

# What a ticket leaves for later. Open here: 60 and the import map 28; 61 is closed.
for t in "60 OPEN" "61 CLOSED" "28 OPEN" "62 OPEN" "63 OPEN" "64 OPEN" "65 OPEN" "66 OPEN"; do
  jq -n --argjson n "${t% *}" --arg s "${t#* }" '{number:$n,title:"Ticket \($n)",body:"",state:$s,author:{login:"owner"},labels:[],milestone:null}'
done | jq -s . >"$LP/later.json"
# leaves <case> <ticket> <text of later.md> <VAR=value...>
leaves() {
  printf '%s\n' "$3" >"$LP/later-$1"
  { cat "$LP/session-pr"; echo 'cp "$IN/tickets.md" "$FAKE_LOG/in-tickets"'; echo "cp '$LP/later-$1' \"\$OUT/later.md\""; } >"$LP/session-$1"
  c=$1 t=$2; shift 3
  reviewed "$c" "$t" MERGE=1 FAKE_TICKETS="$LP/later.json" FAKE_SESSION="$LP/session-$c" "$@"
}
leaves later 62 "- #60: the pipeline part of g_x.cpp"
check "a session gets the open tickets, without its own and the import map" \
  sh -c '[ "$(tr "\n" , <"$1/in-tickets")" = "- #60 Ticket 60,- #63 Ticket 63,- #64 Ticket 64,- #65 Ticket 65,- #66 Ticket 66," ]' _ "$LP/later"
check "what it leaves for later reaches the reviewer, the pull request and, after the merge, the later ticket" \
  sh -c 'grep -q "^- #60: the pipeline part" "$1/2-review/prompt.txt" && grep -q "^## Left for later" "$2/public" && grep -q "pr merge" "$2/gh" &&
    grep -q "issue comment 60 " "$2/gh" && grep -q "Left for this ticket by #62 (pull request #41)" "$2/public" &&
    ! grep -q "driver finds no open ticket" "$1/2-review/prompt.txt"' _ "$R" "$LP/later"
for bad in "#61: closed" "#28: the import map" "#64: itself" "#999: unknown" "something without a ticket"; do
  rm -f "$LP/repo/runs/handed.txt"
  leaves nolater 64 "- $bad"
  check "'$bad' is named to the reviewer, and the driver does not merge it" \
    sh -c 'grep -A2 "driver finds no open ticket" "$1/2-review/prompt.txt" | grep -q "^    - $3" && ! grep -q "pr merge\|issue comment" "$2/gh" &&
      grep -q "no open ticket takes" "$2/public" && grep -q "issue edit 64 --add-label needs-human" "$2/gh"' _ "$R" "$LP/nolater" "$bad"
done
rm -f "$LP/repo/runs/handed.txt"
leaves keeplater 65 "- #60: part A" FAKE_VERDICTS="fix pass pass"
check "a repair without a list keeps the one there is" \
  sh -c 'grep -q "^- #60: part A" "$1/3-rework/prompt.txt" && grep -q "issue comment 60 " "$2/gh"' _ "$R" "$LP/keeplater"
rm -f "$LP/repo/runs/handed.txt"
{ cat "$LP/rework"; echo ': >"$OUT/later.md"'; } >"$LP/rework-empty"
leaves nonelater 66 "- #60: part A" FAKE_VERDICTS="fix pass pass" FAKE_REWORK="$LP/rework-empty"
check "an empty list empties it" \
  sh -c 'grep -q "Nothing, says the session" "$1/4-review/prompt.txt" && ! grep -q "issue comment" "$2/gh" && grep -q "pr merge" "$2/gh"' _ "$R" "$LP/nonelater"
leaves leaklater 63 "- #60: $IMAGE_WORDS"
check "a list with bytes of the image is not pushed" no_pr leaklater
{ cat "$LP/session-pr"; echo "printf '%s\n' Text '' '- $IMAGE_WORDS' >\"\$OUT/body.md\""; } >"$LP/session-leaklist"
reviewed leaklist 67 FAKE_SESSION="$LP/session-leaklist"
check "nor is a text with them in a list" no_pr leaklist
{ cat "$LP/session-pr"; echo "git commit -q --allow-empty -m Subject -m '- $IMAGE_WORDS'"; } >"$LP/session-leakmsg"
reviewed leakmsg 68 FAKE_SESSION="$LP/session-leakmsg"
check "nor a commit message" no_pr leakmsg

# protect <case> <ticket> <shell text>: a session that also does <shell text> before its commit.
protect() {
  { echo "$3"; cat "$LP/session-pr"; } | sed 's/git add work.txt/git add -A/' >"$LP/session-$1"
  reviewed "$1" "$2" MERGE=1 FAKE_SESSION="$LP/session-$1"
  check "$4" sh -c 'grep -q "protected files changed" "$1/public" && ! grep -q "pr merge" "$1/gh" &&
    grep -q "add-label needs-human" "$1/gh"' _ "$LP/$1"
}
protect prules 26 'echo x >>AGENTS.md' "a change to AGENTS.md is never merged by the driver"
protect phosts 27 'mkdir -p docs/reference; echo x >docs/reference/ALLOWED-HOSTS' "nor one to the allow-list"
protect ploop 28 'echo x >>tools/loop/release.sh' "nor one to the loop"
protect pgate 29 'echo x >tools/preflight.sh' "nor one to a gate script"
protect pmove 30 'git mv tools/loop/release.sh other.sh' "nor one that moves a protected file away"
protect ptest 31 'git rm -q tests/area/t_old.c' "nor one that deletes a test"

reviewed noreview 32 MERGE=1 FAKE_MERGE_EXIT=1
check "a merge GitHub refuses goes to the maintainer" \
  sh -c 'grep -q "The merge failed" "$1/public" && grep -qx "merged no" "$2/summary.txt"' _ "$LP/noreview" "$R"
check "and is labelled" to_maintainer noreview 32

reviewed moved 33 MERGE=1 FAKE_MOVE_MAIN=1
check "nothing is merged when main moved since the tests" \
  sh -c 'grep -q "origin/main moved" "$1/public" && ! grep -q "pr merge" "$1/gh"' _ "$LP/moved"
git -C "$LP/repo" update-ref refs/remotes/origin/main "$LP_REMOTE"

expect 1 "a merge switch that is neither 0 nor 1 stops the loop" \
  loop_run badswitch MERGE=yes FAKE_READY="$(ready 34 'Bad switch')"

git -C "$LP/repo" update-ref refs/remotes/origin/agent/8-session-with-pr "$LP_MAIN"
expect 0 "the loop runs a ticket again" \
  loop_run again FAKE_READY="$(ready 8 'Session with PR')" FAKE_SESSION="$LP/session-pr"
check "a second attempt gets its own branch name" has "$LP/again/git" ":refs/heads/agent/8-session-with-pr-2"

expect 0 "the loop records a session without an outcome" \
  loop_run silent FAKE_READY="$(ready 9 'Session without outcome')"
check "a session without an outcome is blocked, with a comment" \
  sh -c 'grep -qx "outcome blocked" "$1/summary.txt" && grep -q "ended without an outcome" "$2/public" &&
    grep -q "issue edit 9 --add-label blocked --remove-label in-progress" "$2/gh"' _ "$(last_run 9)" "$LP/silent"

# A prompt longer than one argument may be: the stand-in gh repeats the ticket's text.
expect 0 "the loop runs a ticket with a very long text" \
  loop_run long FAKE_READY="$(ready 38 'Long')" FAKE_LONG=200000 FAKE_SESSION="$LP/session-pr"
check "the session gets it as a file" \
  sh -c 'grep -q "Read the file /in/prompt.txt" "$1/sandbox" && grep -q "outcome pr" "$2/summary.txt" &&
    [ "$(wc -c <"$2/in/prompt.txt")" -gt 120000 ]' _ "$LP/long" "$(last_run 38)"

cat >"$LP/session-human" <<'S'
echo needs-human >"$OUT/outcome"; echo "The page X is missing" >"$OUT/body.md"
S
expect 0 "the loop records a session that needs the maintainer" \
  loop_run human FAKE_READY="$(ready 10 'Needs a page')" FAKE_SESSION="$LP/session-human"
check "its reason is posted and the label set" \
  sh -c 'grep -q "The page X is missing" "$1/public" && grep -q "issue edit 10 --add-label needs-human" "$1/gh"' _ "$LP/human"

# What must never go out.
cat >"$LP/session-leak" <<S
echo "{ $IMAGE_WORDS }" >t.c; git add t.c; git commit -q -m one; git rm -q t.c; git commit -q -m two
echo x >x; git add x; git commit -q -m three; echo pr >"\$OUT/outcome"; echo body >"\$OUT/body.md"
S
expect 0 "the loop handles a commit with bytes of the image" \
  loop_run leak FAKE_READY="$(ready 11 'Leak')" FAKE_SESSION="$LP/session-leak"
check "bytes of the image stop the push, even when a later commit removes them" no_pr leak
check "such a ticket goes to the maintainer" has "$LP/leak/gh" "issue edit 11 --add-label needs-human"

cat >"$LP/session-leak-text" <<S
echo blocked >"\$OUT/outcome"; echo "I saw $IMAGE_WORDS" >"\$OUT/body.md"
S
expect 0 "the loop handles a reason with bytes of the image" \
  loop_run leaktext FAKE_READY="$(ready 12 'Leak in text')" FAKE_SESSION="$LP/session-leak-text"
check "a reason with bytes of the image is not posted" lacks "$LP/leaktext/public" "I saw"

echo "a secret of this machine" >"$LP/secret"
cat >"$LP/session-link" <<S
echo blocked >"\$OUT/outcome"; ln -s "$LP/secret" "\$OUT/body.md"
S
expect 0 "the loop handles a link in place of the text" \
  loop_run link FAKE_READY="$(ready 13 'Link')" FAKE_SESSION="$LP/session-link"
check "a link in /out is not followed" lacks "$LP/link/public" "a secret"

for verdict in "PREFLIGHT: FAIL" "PREFLIGHT: PASS (skipped: x — not checked, not green)"; do
  expect 0 "the loop handles '$verdict' on the fresh clone" \
    loop_run red FAKE_READY="$(ready 14 'Red')" FAKE_SESSION="$LP/session-pr" FAKE_PREFLIGHT="$verdict" \
    FAKE_REWORK="$LP/rework"
  check "'$verdict' is not pushed and blocks the ticket" \
    sh -c '! grep -q push "$1/git" && grep -q "issue edit 14 --add-label blocked" "$1/gh"' _ "$LP/red"
done

(flock 9; loop_run locked FAKE_READY="$(ready 15 'Locked')" >"$LP/locked.out" 2>&1 || true) 9>"$LP/repo/runs/.lock"
check "a second loop does not start" \
  sh -c 'grep -q "STOP another loop is running" "$1/locked.out" && [ ! -s "$1/locked/sandbox" ]' _ "$LP"

expect 1 "the loop stops without the game image" \
  loop_run noimage IMPORT="$LP/none" FAKE_READY="$(ready 16 'No image')"
check "and names what is missing" sh -c 'case "$1" in *"STOP no imported game image"*) ;; *) exit 1 ;; esac' _ "$LAST_OUT"

# The planner: what stops the game, and what an empty list starts.
ARB="guest: STOP unimplemented svc 0x21 CreateAddressArbiter at site 0x00113fe0"
ticket_json() { # ticket_json <number> <state> <title> <body> [label]
  jq -n --argjson n "$1" --arg s "$2" --arg t "$3" --arg b "$4" --arg l "${5:-}" \
    '{number:$n,state:$s,title:$t,body:$b,author:{login:"owner"},labels:(if $l == "" then [] else [{name:$l}] end)}'
}
{ ticket_json 28 OPEN "Import map" "CreateAddressArbiter and everything else" needs-human
  ticket_json 18 OPEN "Threads and arbiter" "Switch \`CreateAddressArbiter\` on."
  ticket_json 17 CLOSED "Kernel memory" "done"; } | jq -s . >"$LP/covered.json"
jq 'map(select(.number != 18))' "$LP/covered.json" >"$LP/open.json"
jq '. + [{number:19,state:"OPEN",title:"Waits",body:"x",author:{login:"owner"},labels:[{name:"in-progress"}]}]' \
  "$LP/covered.json" >"$LP/waiting.json"

# proposal <file> <title> <more text>: a script line that writes one valid proposal.
proposal() {
  cat <<S
mkdir -p "\$OUT/tickets"; cat >"\$OUT/tickets/$1.md" <<'T'
# $2

## Source
The files runtime/hle/svc_handles.cpp at the reference commit, and the line the game ended with.

## What comes
The address arbiter: create, signal, wait with and without a time limit. ${4:-}

## What stays out
Every other kernel call and every service.

$3

## Done when
\`cmake --build build && sh tests/run.sh guest\` is green with no skipped tests.
T
S
}
{ echo 'cat "$IN/stop.txt" >"$FAKE_LOG/in-stop"; cat "$IN/tickets.md" >"$FAKE_LOG/in-tickets"; cat "$IN/map.md" >"$FAKE_LOG/in-map"'
  proposal 1 "Add the address arbiter" "" "The rest is proposal 2."
  proposal 2 "Add the second part of it" "## Blocked by proposal 1"
  proposal 3 "Change the loop for it" "" "Also edit tools/loop/run.sh."
  proposal 4 "A fourth ticket too many" ""; } >"$LP/plan-good"

# planned <case> <VAR=value...>: one call of the driver with the planner on and a clean history.
planned() {
  c=$1; shift
  rm -f "$LP/repo/runs/"*.tsv "$LP/repo/runs/asked.txt"
  expect 0 "the loop runs the case '$c'" loop_run "$c" PLAN=1 FAKE_STOP="$ARB" FAKE_PLAN="$LP/plan-good" "$@"
}
planned covered FAKE_TICKETS="$LP/covered.json" FAKE_READY="$(ready 40 'Work')" FAKE_SESSION="$LP/session-pr"
check "a line an open ticket names starts no planner, and the work goes on" \
  sh -c '[ ! -s "$1/plans" ] && [ "$(wc -l <"$1/plays")" -eq 1 ] && grep -q "pr create" "$1/gh"' _ "$LP/covered"
expect 0 "the loop runs again on the same main" loop_run samemain PLAN=1 FAKE_STOP="$ARB" FAKE_TICKETS="$LP/covered.json" \
  FAKE_READY="$(ready 41 'Work')" FAKE_SESSION="$LP/session-pr"
check "the game starts once per state of main" test ! -s "$LP/samemain/plays"

planned newline FAKE_TICKETS="$LP/open.json" FAKE_READY="$(ready 42 'Work')" FAKE_READY_AFTER="$(ready 200 'Add the address arbiter')" \
  FAKE_SESSION="$LP/session-pr"
check "a line no ticket names starts the planner; the import map does not count as one" \
  test "$(wc -l <"$LP/newline/plans")" -eq 1
check "the planner gets the line without its call site, the tickets and the map" \
  sh -c '[ "$(cat "$1/in-stop")" = "guest: STOP unimplemented svc 0x21 CreateAddressArbiter" ] &&
    grep -q "#17 Kernel memory" "$1/in-tickets" && ! grep -q "Import map" "$1/in-tickets" && grep -q "everything else" "$1/in-map"' \
  _ "$LP/newline"
check "at most three tickets are created" test "$(grep -c 'issue create' "$LP/newline/gh")" -eq 3
check "the first is ready, the second waits for it, the third changes the loop and waits for the maintainer" \
  sh -c 'grep -q "title Add the address arbiter .*--label planned --label ready" "$1/gh" &&
    grep "title Add the second part" "$1/gh" | grep -q -- "--label planned$" && grep -q "## Blocked by #200" "$1/public" &&
    grep -q "title Change the loop for it .*--label planned --label needs-human" "$1/gh"' _ "$LP/newline"
check "each ticket has its whole text" \
  test "$(grep -c '^The address arbiter: create' "$LP/newline/public")" -eq 3
check "a text names another proposal by its title, not by a number nobody knows" \
  sh -c 'grep -q "The rest is \"Add the second part of it\"\." "$1" && ! grep -q "proposal [0-9]" "$1"' _ "$LP/newline/public"
check "the loop takes a new ticket at once" grep -q "issue edit 200 --add-label in-progress" "$LP/newline/gh"
expect 0 "the loop runs again with the same line" loop_run sameline PLAN=1 FAKE_STOP="$ARB" FAKE_TICKETS="$LP/open.json" \
  FAKE_PLAN="$LP/plan-good" FAKE_READY="$(ready 43 'Work')" FAKE_SESSION="$LP/session-pr"
check "the same line on the same main is not planned twice" test ! -s "$LP/sameline/plans"

planned empty FAKE_TICKETS="$LP/covered.json"
check "an empty list starts the planner too" test "$(wc -l <"$LP/empty/plans")" -eq 1
planned wait FAKE_TICKETS="$LP/waiting.json"
check "but not while a pull request waits for its merge" test ! -s "$LP/wait/plans"

# A guarded path that "What comes" only cites, and "What stays out" keeps out, asks for no change
# of the maintainer's (#163 and #164 waited for it). The path counts whole: tools/loop/plan.md
# kept out does not keep tools/loop/run.sh out.
PG=$FIX/planguard; rm -rf "$PG"; mkdir -p "$PG/t"
# guard_case <n> <what comes> <what stays out>
guard_case() {
  printf '# Guard case number %s\n\n## Source\nThe files runtime/hle/svc_handles.cpp at the reference commit, and the line.\n\n## What comes\nThe address arbiter: create, signal and wait. %s\n\n## What stays out\nEvery other kernel call. %s\n\n## Done when\n`sh tests/run.sh guest` is green with no skipped tests.\n' \
    "$1" "$2" "$3" >"$PG/t/$1.md"
}
guard_case 1 'Per `AGENTS.md`, a number says where it was measured.' 'No change to `AGENTS.md` or `tools/loop/`.'
guard_case 2 'Also edit tools/loop/run.sh.' 'No change to tools/loop/plan.md.'
guard_case 3 'Also edit `tools/preflight.sh`.' 'Nothing else.'
echo '[]' >"$PG/tickets.json"
python3 -I tools/loop/plan-check.py "$PG/t" "$PG/tickets.json" >"$PG/out.json" 2>"$PG/err.txt"
check "a guarded path cited in What comes and kept out in What stays out does not wait for the maintainer" \
  sh -c 'jq -e "select(.file == 1) | .guarded == false" "$1" >/dev/null' _ "$PG/out.json"
check "but one kept out under another name of the same folder does, and so does one not kept out" \
  sh -c 'jq -e "select(.file == 2) | .guarded" "$1" >/dev/null && jq -e "select(.file == 3) | .guarded" "$1" >/dev/null' _ "$PG/out.json"

echo 'echo 17 >"$OUT/covered"; mkdir -p "$OUT/tickets"; ln -s /etc/passwd "$OUT/tickets/1.md"' >"$LP/plan-bad"
planned badplan FAKE_TICKETS="$LP/open.json" FAKE_PLAN="$LP/plan-bad"
check "a link is no proposal, and a closed ticket covers nothing" \
  sh -c '[ ! -s "$1/created" ] && [ ! -e "$2/runs/covered.tsv" ]' _ "$LP/badplan" "$LP/repo"
echo 'echo 18 >"$OUT/covered"' >"$LP/plan-covered"
planned told FAKE_STOP="guest: STOP something else" FAKE_TICKETS="$LP/covered.json" FAKE_PLAN="$LP/plan-covered"
rm -f "$LP/repo/runs/asked.txt"
expect 0 "the loop runs after the planner named a ticket" loop_run told2 PLAN=1 FAKE_STOP=x FAKE_TICKETS="$LP/covered.json" \
  FAKE_PLAN="$LP/plan-covered" FAKE_READY="$(ready 44 'Work')" FAKE_SESSION="$LP/session-pr"
check "a ticket the planner named covers the line from then on" test ! -s "$LP/told2/plans"

sed "s/site, /&/; s/^The address arbiter.*/{ $IMAGE_WORDS }/" "$LP/plan-good" >"$LP/plan-leak"
planned leakplan FAKE_TICKETS="$LP/open.json" FAKE_PLAN="$LP/plan-leak"
check "a proposal with bytes of the image is not created, nor one that waits for it" test ! -s "$LP/leakplan/created"

main_now=$(git -C "$LP/repo" rev-parse refs/remotes/origin/main)
for i in 1 2 3; do printf 'c%s\tt\tguest: STOP x\n' "$i"; done >"$LP/repo/runs/frontier.tsv"
printf '%s\tt\tguest: STOP x\n' "$main_now" >>"$LP/repo/runs/frontier.tsv"
expect 1 "the loop stops without progress" loop_run stall PLAN=1 STALL_LIMIT=3 FAKE_TICKETS="$LP/covered.json" \
  FAKE_READY="$(ready 45 'Work')"
check "and says so before it starts a session" \
  sh -c 'case "$1" in *"STOP no progress: 3 more states"*) [ ! -s "$2/sandbox" ] ;; *) exit 1 ;; esac' _ "$LAST_OUT" "$LP/stall"
expect 0 "one state less goes on" loop_run nostall PLAN=1 STALL_LIMIT=4 FAKE_TICKETS="$LP/covered.json" \
  FAKE_STOP=x FAKE_PLAN="$LP/plan-covered" FAKE_READY="$(ready 45 'Work')" FAKE_SESSION="$LP/session-pr"
for i in 1 2 3; do printf 'c%s\tt\tguest: END after 1800 frames\n' "$i"; done >"$LP/repo/runs/frontier.tsv"
printf '%s\tt\tguest: END after 1800 frames\n' "$main_now" >>"$LP/repo/runs/frontier.tsv"
expect 0 "a game that runs to its end does not count as no progress" loop_run ends PLAN=1 STALL_LIMIT=3 \
  FAKE_TICKETS="$LP/covered.json" FAKE_PLAN="$LP/plan-covered" FAKE_READY="$(ready 45 'Work')" FAKE_SESSION="$LP/session-pr"
check "and is not played again" test ! -s "$LP/ends/plays"
expect 0 "the loop runs with another number of frames" loop_run frames PLAN=1 PLAY_FRAMES=600 PLAY_SECONDS=90 \
  FAKE_STOP="guest: END after 600 frames" FAKE_TICKETS="$LP/covered.json" FAKE_PLAN="$LP/plan-covered" \
  FAKE_READY="$(ready 45 'Work')" FAKE_SESSION="$LP/session-pr"
check "then the same main is played again, with that number and the seconds" \
  sh -c '[ "$(cat "$1/plays")" = "90 600" ] && [ "$(tail -n 1 "$2" | cut -f3)" = "guest: END after 600 frames" ]' \
  _ "$LP/frames" "$LP/repo/runs/frontier.tsv"
rm -f "$LP/repo/runs/"*.tsv
expect 1 "the loop stops when main does not build" loop_run nobuild PLAN=1 FAKE_BUILD="GUEST BUILD: FAIL" \
  FAKE_TICKETS="$LP/covered.json" FAKE_READY="$(ready 46 'Work')"
rm -f "$LP/repo/runs/"*.tsv "$LP/repo/runs/asked.txt"

# Commits that are not green get a repair, and a model API that fails is asked again.
cat >"$LP/session-red" <<'S'
echo red >red.txt; git add red.txt; git commit -qm Red; echo pr >"$OUT/outcome"; echo t >"$OUT/title"; echo body >"$OUT/body.md"
S
expect 0 "the loop runs a session whose commits are red" \
  loop_run redwork FAKE_READY="$(ready 47 'Red work')" FAKE_SESSION="$LP/session-red" FAKE_REWORK="$LP/rework-blocked" FAKE_RED=Red
cat >"$LP/rework-add" <<'S'
echo more >more.txt; git add more.txt; git commit -qm "Make it green"
echo pr >"$OUT/outcome"; echo t2 >"$OUT/title"; echo body2 >"$OUT/body.md"
S
expect 0 "the loop runs it with a repair that helps" \
  loop_run redfixed FAKE_READY="$(ready 48 'Red work')" FAKE_SESSION="$LP/session-red" FAKE_REWORK="$LP/rework-add" FAKE_RED=Red
R=$(last_run 48)
check "the repair gets the end of the driver's log, and its green commits are reviewed and pushed" \
  sh -c 'grep -q "    PREFLIGHT: FAIL" "$1/2-rework/prompt.txt" && grep -qx "verdicts pass,pass" "$1/summary.txt" &&
    grep -qx "rework 1" "$1/summary.txt" && [ "$(cat "$2/pushed")" = "Make it green" ]' _ "$R" "$LP/redfixed"
check "a repair that fails blocks the ticket, unpushed" \
  sh -c '! grep -q push "$1/git" && grep -q "issue edit 47 --add-label blocked" "$1/gh"' _ "$LP/redwork"

printf '%s\n' '{"type":"message_end","message":{"role":"assistant","stopReason":"error","errorMessage":"503"}}' >"$LP/api-down"
cat >"$LP/session-api" <<'S'
echo x >>"$FAKE_LOG/tries"
[ "$(wc -l <"$FAKE_LOG/tries")" -gt 2 ] || { echo half >half.txt; cat "$FAKE_LOG/../api-down"; exit 0; }
[ ! -e half.txt ] || exit 9
S
cat "$LP/session-pr" >>"$LP/session-api"
expect 0 "the loop runs while the model API fails twice" \
  loop_run api RETRY_WAITS="0 0 0" FAKE_READY="$(ready 49 'API')" FAKE_SESSION="$LP/session-api"
check "the third try, in a new clone, does the work" \
  sh -c '[ "$(wc -l <"$1/tries")" -eq 3 ] && grep -q "^outcome pr" "$2/summary.txt"' _ "$LP/api" "$(last_run 49)"
expect 1 "the loop stops when the model API never answers" \
  loop_run apidown RETRY_WAITS="0" FAKE_READY="$(ready 50 'API')" FAKE_EVENTS="$LP/api-down"
check "and gives the ticket back" has "$LP/apidown/gh" "issue edit 50 --add-label ready --remove-label in-progress"
{ cat "$EV"; cat "$LP/api-down"; } >"$LP/api-half"
expect 0 "the loop goes on after a session that broke off twice" \
  loop_run apihalf RETRY_WAITS="0 0 0" FAKE_READY="$(ready 51 'API')" FAKE_EVENTS="$LP/api-half"
check "such a session is tried once more, then its ticket is blocked" \
  sh -c '[ "$(grep -c "^session" "$1/summary.txt")" -eq 2 ] && grep -qx "outcome blocked" "$1/summary.txt"' _ "$(last_run 51)"

# A milestone, with a GitHub that remembers (fake-gh.py) and real branches in a bare repository.
MS=$FIX/milestone; rm -rf "$MS"; mkdir -p "$MS/gh" "$MS/bin" "$MS/log"
printf '#!/bin/sh\nexec python3 -I "%s/tests/loop/fake-gh.py" "$@"\n' "$ROOT" >"$MS/bin/gh"; chmod +x "$MS/bin/gh"
git -C "$LP/repo" update-ref -d refs/remotes/origin/agent/8-session-with-pr
git clone -q --bare "$LP/repo" "$MS/gh/origin.git"
git clone -q "$MS/gh/origin.git" "$MS/repo"
git -C "$MS/repo" config user.name test; git -C "$MS/repo" config user.email test@example.com
issue() { # issue <number> <title> <body> <milestone or null> <label or empty>
  jq -n --argjson n "$1" --arg t "$2" --arg b "$3" --argjson m "$4" --arg l "$5" \
    '{number:$n,title:$t,body:$b,state:"OPEN",author:{login:"owner"},comments:[],
      milestone:(if $m then {number:$m} else null end),labels:(if $l == "" then [] else [{name:$l}] end)}'
}
{ issue 5 "Outside every milestone" "x" null ready
  issue 18 "Threads and arbiter" "Switch CreateAddressArbiter on." 1 ready
  issue 19 "Services" "## Blocked by #18" 1 ""
  issue 22 "A renderer part" "x" 2 ready
  issue 23 "Blocked elsewhere" "## Blocked by #18" 2 ""
  issue 28 "Import map" "everything" null needs-human; } | jq -s '{issues: ., prs: [], milestones: [
  {number:1,title:"Kernel calls",state:"open",description:"The kernel.\n\nGoal: the run ends with /^guest: STOP GetServiceHandle/\r\n"},
  {number:2,title:"Renderer",state:"open",description:"Goal: tickets"},
  {number:3,title:"Later",state:"open",description:"Not cut yet."}]}' >"$MS/gh/state.json"
# The work of #19 gets the game past the arbiter. Every session notes what its origin/main has.
cat >"$MS/work" <<'S'
n=$(git branch --show-current | sed 's/agent\/\([0-9]*\)-.*/\1/')
echo "$n: $(git ls-tree --name-only origin/main | grep '^work-' | tr '\n' ' ')" >>"$FAKE_LOG/bases"
echo "$n" >"work-$n.txt"; [ "$n" != 19 ] || echo "guest: STOP GetServiceHandle 'APT:U'" >next-stop
git add .; git commit -q -m "Work on $n"
echo pr >"$OUT/outcome"; echo "Title $n" >"$OUT/title"; echo "Change, evidence, risk" >"$OUT/body.md"
S
# A milestone whose goal is its tickets is asked whether it is done: here it is.
{ echo 'cp "$IN/milestone.md" "$FAKE_LOG/in-milestone"'
  echo 'if grep -q "^Goal: tickets" "$IN/milestone.md"; then echo "Nothing is left." >"$OUT/none.md"; exit 0; fi'
  proposal 1 "Add the missing kernel call" ""; } >"$MS/plan"
# mile <case> [milestone and options] <VAR=value...>: one call of start.sh.
mile() {
  M=$MS/log/$1 which=""; shift
  case "${1:-}" in [0-9]*|-*) which=$1; shift ;; esac
  mkdir -p "$M"; : >"$M/reviews"; : >"$MS/gh/log"
  (cd "$MS/repo" && env PATH="$MS/bin:$PATH" FAKE_GH="$MS/gh" FAKE_LOG="$M" SANDBOX="$LP/stub/sandbox.sh" LOOP_CCACHE="$LP/ccache" IMPORT="$LP/import" \
    OKARINA= SKILLS="$LP/skills" RETRY_WAITS= NET_WAITS= MERGE_WAIT=0 NO_INHIBIT=1 FAKE_SESSION="$MS/work" FAKE_PLAN="$MS/plan" \
    FAKE_STOP="$ARB" FAKE_EVENTS="$EV" "$@" sh tools/loop/start.sh $which)
}
state() { jq -e "$1" "$MS/gh/state.json" >/dev/null; }
report_of() { ls "$MS/repo/runs/reports/"*-milestone-"$1".md | tail -n 1; }
on_branch() { git -C "$MS/gh/origin.git" ls-tree --name-only "$1" | grep -qx "$2"; }

MS_MAIN=$(git -C "$MS/gh/origin.git" rev-parse main)
expect 0 "start.sh works through the first milestone" mile first
check "its tickets are done in order, each on the work before it, with the planned one last" \
  sh -c 'printf "%s\n" "18: " "19: work-18.txt " "29: work-18.txt work-19.txt " | sed "s/^29/$2/" | cmp -s - "$1"' \
  _ "$MS/log/first/bases" "$(tail -n 1 "$MS/log/first/bases" | cut -d: -f1)"
check "they are closed, though nothing reached main" \
  state '[.issues[] | select(.milestone.number == 1) | .state] == ["CLOSED","CLOSED","CLOSED"]'
check "the driver merged into the milestone's branch only" \
  sh -c '[ "$(git -C "$1/gh/origin.git" rev-parse main)" = "$2" ]' _ "$MS" "$MS_MAIN"
check "and the branch holds the work" on_branch milestone/1-kernel-calls work-19.txt
check "a ready ticket outside the milestone is left alone, and so is one of another" \
  state '[.issues[] | select(.number == 5 or .number == 22 or .number == 23) | .state + (.labels | map(.name) | join(","))] == ["OPENready","OPENready","OPEN"]'
check "the planner was asked once, for this milestone, and its ticket belongs to it" \
  sh -c '[ "$(wc -l <"$1/plans")" -eq 1 ] && grep -q "^# Kernel calls" "$1/in-milestone" && grep -q "#19 Services (OPEN)" "$1/in-milestone"' _ "$MS/log/first"
check "one pull request to main is open and names the tickets and the goal" \
  state '[.prs[] | select(.base == "main")] | length == 1 and (.[0] | .state == "OPEN" and .head == "milestone/1-kernel-calls"
    and (.body | contains("- #18 Threads") and contains("GetServiceHandle") and contains("nobody reviewed the sum")))'
R1=$(report_of 1)
check "the report says in German what is done, what it cost and what to do" \
  sh -c 'grep -q "Kernel calls: fertig" "$1" && grep -q "3 erledigt, 0 offen" "$1" && grep -q "mergen" "$1" && grep -q "^| #18 Threads" "$1" &&
    grep -q "zuletzt mit: .guest: STOP GetServiceHandle" "$1" && grep -q "Kosten: 0.0[0-9] USD" "$1" && grep -q "Vorschlag eins" "$1" &&
    grep -q "^- Modell: .ds.$" "$1"' _ "$R1"
check "the last session got the report, the reviews and the events" \
  sh -c 'grep -q "report.md" "$1" && grep -q "review.md" "$1" && grep -q "1-work.events.jsonl.gz" "$1"' _ "$MS/log/first/in-retro"
check "the report is not published" sh -c '! grep -rq "erledigt" "$1"' _ "$MS/gh/state.json"

expect 0 "a second start waits for the merge" mile second
check "and starts nothing" sh -c 'case "$1" in *"waits for your merge"*) [ ! -e "$2/sandbox" ] ;; *) exit 1 ;; esac' _ "$LAST_OUT" "$MS/log/second"
FAKE_GH=$MS/gh "$MS/bin/gh" pr merge "$(jq '.prs[] | select(.base == "main") | .number' "$MS/gh/state.json")" --merge x

expect 0 "after the merge the next milestone starts, with the model through OpenCode Go" mile third "--provider oc" FAKE_VERDICTS="human pass pass"
check "its report names the provider" grep -q "^- Modell: .oc.$" "$(report_of 2)"
check "the merged one is closed on the way" state '.milestones[0].state == "closed"'
check "a goal that is the tickets needs no run of the game, and nothing is planned" \
  sh -c '[ ! -e "$1/plays" ] && [ ! -e "$1/plans" ]' _ "$MS/log/third"
check "a ticket without a pass is not merged; the loop does the rest and stops" \
  state '[.issues[] | select(.milestone.number == 2) | .state + (.labels | map(.name) | join(","))] == ["OPENneeds-human","CLOSED"]'
check "the report says what waits for the maintainer" \
  sh -c 'grep -q "Renderer: angehalten" "$1" && grep -q "#22 A renderer part.*braucht dich" "$1" && grep -q "Urteil der Prüfer: human" "$1"' _ "$(report_of 2)"
check "no pull request to main is opened before the end" state '[.prs[] | select(.base == "main")] | length == 1'

# The maintainer merges the pull request; meanwhile main moves.
FAKE_GH=$MS/gh "$MS/bin/gh" pr merge "$(jq '.prs[] | select(.head | startswith("agent/22")) | .number' "$MS/gh/state.json")" --squash
git clone -q "$MS/gh/origin.git" "$MS/else"; echo x >"$MS/else/main-moved.txt"
git -C "$MS/else" add .; git -C "$MS/else" -c user.name=x -c user.email=x@example.com commit -qm moved; git -C "$MS/else" push -q origin main
expect 0 "the next start goes on from there" mile fourth
check "the ticket behind the maintainer's merge is closed" state '.issues[] | select(.number == 22) | .state == "CLOSED" and .labels == []'
check "main is merged into the milestone's branch" on_branch milestone/2-renderer main-moved.txt
check "and its pull request is open" state '[.prs[] | select(.base == "main" and .state == "OPEN")] | length == 1'

check "a goal of tickets asked the planner once, with every ticket closed" \
  sh -c '[ "$(wc -l <"$1/plans")" -eq 1 ] && grep -q "^# Renderer" "$1/in-milestone" && ! grep -q "(OPEN)" "$1/in-milestone"' _ "$MS/log/fourth"

expect 1 "a milestone without a goal does not start" mile nogoal 3
check "and says what is missing" sh -c 'case "$1" in *"has no line '"'Goal: ...'"'"*) ;; *) exit 1 ;; esac' _ "$LAST_OUT"
expect 1 "nor one that does not exist" mile none 9
expect 2 "start.sh refuses an argument that is no number" mile word 7x
expect 2 "and a provider it does not know" mile provider "--provider xx"
expect 2 "and --provider without a provider" mile noprovider --provider

# A goal that is a number of frames.
jq '.milestones |= map(if .number == 3 then .description = "Goal: the run ends with /^guest: END after 1800 frames$/" else . end)
  | .issues += [.issues[0] | .number = 81 | .title = "A service" | .milestone = {number:3} | .state = "OPEN" | .labels = [{name:"ready"}]]' \
  "$MS/gh/state.json" >"$MS/state.new" && cp "$MS/gh/state.json" "$MS/state.old" && mv "$MS/state.new" "$MS/gh/state.json"
expect 1 "a goal with another number of frames than the run stops the loop" mile otherframes 3 \
  PLAY_FRAMES=600 FAKE_END="guest: END after 600 frames"
check "and it says which setting does not fit, before a session starts" \
  sh -c 'case "$1" in *"PLAY_FRAMES=600 does not fit it"*) [ ! -s "$2/bases" ] && [ ! -e "$2/plans" ] ;; *) exit 1 ;; esac' \
  _ "$LAST_OUT" "$MS/log/otherframes"
expect 0 "with the number of the goal the milestone is worked to its end" mile frames 3 FAKE_END="guest: END after 1800 frames"
check "and its pull request says the goal is reached" \
  state '[.prs[] | select(.base == "main" and .state == "OPEN" and (.head | startswith("milestone/3-")))]
    | length == 1 and (.[0].body | contains("The game ends with `guest: END after 1800 frames`"))'
check "nothing was planned for it" test ! -e "$MS/log/frames/plans"

# A goal of tickets that three tickets do not reach: milestone 4 of the port ended after the
# planner's first three, with two rows of the map left. Asked when every ticket is closed, the
# planner writes the next one; asked again on the branch that holds it, it writes none.
jq '.milestones += [{number:6,title:"Rows",state:"open",description:"Rows 1 and 2.\n\nGoal: tickets"}]
  | .issues += [.issues[0] | .number = 61 | .title = "Row 1" | .milestone = {number:6} | .labels = [{name:"ready"}]]' \
  "$MS/gh/state.json" >"$MS/s" && mv "$MS/s" "$MS/gh/state.json"
{ echo 'if [ "$(wc -l <"$FAKE_LOG/plans")" -gt 1 ]; then echo "Rows 1 and 2 are on the branch." >"$OUT/none.md"; exit 0; fi'
  proposal 1 "The second row of the map" ""; } >"$MS/plan-rows"
expect 0 "a goal of tickets asks the planner before it ends" mile rows 6 FAKE_PLAN="$MS/plan-rows"
check "its ticket is done after the first one, on the branch that holds it" \
  sh -c '[ "$(wc -l <"$1/bases")" -eq 2 ] && sed -n 2p "$1/bases" | grep -q " work-61.txt "' _ "$MS/log/rows"
check "the planner was asked twice, and then the milestone ended" \
  sh -c '[ "$(wc -l <"$1/plans")" -eq 2 ] && grep -q "2 erledigt, 0 offen" "$2"' _ "$MS/log/rows" "$(report_of 6)"
check "with one pull request to main" state '[.prs[] | select(.base == "main" and (.head | startswith("milestone/6-")))] | length == 1'

# A planner whose ticket is refused: the milestone does not end as if nothing were left.
jq '.milestones += [{number:7,title:"Refused",state:"open",description:"Goal: tickets"}]
  | .issues += [.issues[0] | .number = 71 | .title = "Row 1 again" | .milestone = {number:7} | .labels = [{name:"ready"}]]' \
  "$MS/gh/state.json" >"$MS/s" && mv "$MS/s" "$MS/gh/state.json"
proposal 1 "Row 1 again" "" >"$MS/plan-refused"
expect 0 "a refused ticket of the last plan ends the loop" mile refused 7 FAKE_PLAN="$MS/plan-refused"
check "without a pull request to main, and it says why" \
  sh -c 'case "$1" in *"the planner'"'"'s tickets were not created"*) ;; *) exit 1 ;; esac' _ "$LAST_OUT"
check "no pull request to main for it" state '[.prs[] | select(.base == "main" and (.head | startswith("milestone/7-")))] | length == 0'
expect 0 "the next start asks the planner again" mile refused2 7 FAKE_PLAN="$MS/plan-refused"
check "and ends the same way" sh -c '[ "$(wc -l <"$1/plans")" -eq 1 ]' _ "$MS/log/refused2"
check "still without a pull request to main" state '[.prs[] | select(.base == "main" and (.head | startswith("milestone/7-")))] | length == 0'

# A driver that died: one ticket in progress with a pull request, one without. And a stop by hand.
jq '.milestones += [{number:4,title:"Crash",state:"open",description:"Goal: tickets"}]
  | .issues += [.issues[0] | .number = 91, .number = 92 | .milestone = {number:4} | .labels = [{name:"in-progress"}]]
  | .prs += [{number:93,title:"t",body:"b",head:"agent/91-x",base:"milestone/4-crash",state:"OPEN",comments:[]}]' \
  "$MS/gh/state.json" >"$MS/s" && mv "$MS/s" "$MS/gh/state.json"
touch "$MS/repo/runs/STOP"
expect 0 "a start after a crash, with runs/STOP" mile crash 4
check "a ticket left in progress starts again, or waits with its pull request" \
  state '[.issues[] | select(.milestone.number == 4) | .labels[0].name] == ["needs-human","ready"]'
check "runs/STOP ends the loop before a ticket, once, with a report" \
  sh -c '[ ! -e "$1/repo/runs/STOP" ] && [ ! -e "$1/log/crash/sandbox" ] && grep -q "Warum angehalten:.*runs/STOP" "$2"' _ "$MS" "$(report_of 4)"

# Two tickets change one line. The first waits for the maintainer, the second is merged: then the
# first pull request no longer merges, and a session brings it up to date.
cat >"$MS/clash" <<'S'
n=$(git branch --show-current | sed 's/agent\/\([0-9]*\)-.*/\1/')
echo "line of $n" >shared.txt; git add .; git commit -q -m "Work on $n"
echo pr >"$OUT/outcome"; echo "Title $n" >"$OUT/title"; echo "Text of $n" >"$OUT/body.md"
S
cat >"$MS/both" <<'S'
! git merge -q origin/main 2>/dev/null || exit 1
sort -u <<T >shared.txt
$(git show HEAD:shared.txt)
$(git show origin/main:shared.txt)
T
git add .; git commit -q -m "Merge the other ticket"
echo pr >"$OUT/outcome"; echo "Renewed" >"$OUT/title"; echo "New text" >"$OUT/body.md"
S
# clash <milestone> <VAR=value...>: a milestone with the tickets <m>1 and <m>2, worked on.
clash() {
  m=$1; shift
  jq --argjson m "$m" '.milestones += [{number:$m,title:"Clash",state:"open",description:"Goal: tickets"}]
    | .issues += [.issues[0] | .number = $m * 10 + 1, .number = $m * 10 + 2 | .milestone = {number:$m} | .labels = [{name:"ready"}]]' \
    "$MS/gh/state.json" >"$MS/s" && mv "$MS/s" "$MS/gh/state.json"
  expect 0 "start.sh works through two tickets that clash (milestone $m)" \
    mile "clash$m" "$m" FAKE_SESSION="$MS/clash" FAKE_REWORK="$MS/both" MAX_REWORK=0 "$@"
  W=$(ls -d "$MS/repo/runs/"*-"$m"1 | tail -n 1)
}
clash_pr() { state ".prs[] | select(.head | startswith(\"agent/$1\")) | $2"; }

clash 11 FAKE_VERDICTS="fix pass pass pass pass"
check "a waiting pull request that no longer merges is brought up to date, reviewed and merged" \
  clash_pr 111 '.state == "MERGED" and .title == "Renewed" and (.body | contains("New text") and contains("Closes #111"))'
check "with the work of both tickets on the branch" \
  sh -c '[ "$(git -C "$1" show milestone/11-clash:shared.txt | tr "\n" ,)" = "line of 111,line of 112," ]' _ "$MS/gh/origin.git"
check "then the milestone is complete" state '[.prs[] | select(.base == "main" and .state == "OPEN" and (.head | contains("11-clash")))] | length == 1'
check "the session is told the files, the old text and the points that were open" \
  sh -c 'grep -q "^- .shared.txt.$" "$1" && grep -q "Text of 111" "$1" && grep -q "Reason 1" "$1"' _ "$W/1-rework/prompt.txt"
check "and so is the next reviewer" grep -q "Reason 1" "$W/2-review/prompt.txt"

clash 12 FAKE_VERDICTS="human pass pass pass pass"
check "after a review that asked for a decision it is brought up to date, but not merged" \
  clash_pr 121 '.state == "OPEN" and .title == "Renewed" and (.comments | last | contains("asked for a decision"))'
check "its ticket still waits" state '.issues[] | select(.number == 121) | .state == "OPEN" and .labels == [{name:"needs-human"}]'
check "and a later run would know" grep -qx "hold yes" "$W/summary.txt"
check "the report asks for the merge and names no conflict" \
  sh -c 'grep -q "#121.*braucht dich" "$1" && grep -q "In Ordnung: den Pull-Request mergen" "$1" && ! grep -q Konflikt "$1"' _ "$(report_of 12)"

# A session that gives up, and one that throws the public commits away.
clash 13 FAKE_VERDICTS="fix pass pass" FAKE_REWORK="$LP/rework-blocked"
check "a conflict no session resolved stays, with a word on the pull request" \
  clash_pr 131 '.state == "OPEN" and .title == "Title 131" and (.comments | last | contains("left no tested result"))'
check "the report says so, with the verdicts from before" \
  sh -c 'grep -q "es nicht geschafft" "$1" && grep -q "Urteil der Prüfer: fix" "$1"' _ "$(report_of 13)"
: >"$MS/log/clash13/sandbox"
expect 0 "the next start meets the same conflict" mile clash13 13
check "and does not try it again" test ! -s "$MS/log/clash13/sandbox"
echo 'git reset -q --hard origin/main; echo x >y; git add y; git commit -qm New; echo pr >"$OUT/outcome"; echo t >"$OUT/body.md"' >"$MS/rewrite"
clash 14 FAKE_VERDICTS="fix pass pass pass pass" FAKE_REWORK="$MS/rewrite"
check "rewritten commits are not pushed" \
  sh -c '[ "$(git -C "$1" log -1 --format=%s "$(git -C "$1" branch --list "agent/141-*" --format="%(refname:short)")")" = "Work on 141" ]' _ "$MS/gh/origin.git"
clash 15 FAKE_VERDICTS="fix pass pass" MAX_TICKETS=2
check "a conflict the loop had no turn for is named in the report" grep -q "beim nächsten Start selbst" "$(report_of 15)"

# Two tickets: the first leaves something for the second. Once the driver merges it, once the
# maintainer does, and the last session says what is still missing.
cat >"$MS/leave" <<'S'
n=$(git branch --show-current | sed 's/agent\/\([0-9]*\)-.*/\1/')
echo "$n" >"leave-$n.txt"; git add .; git commit -q -m "Work on $n"
echo pr >"$OUT/outcome"; echo "Title $n" >"$OUT/title"; echo "Text of $n" >"$OUT/body.md"
case "$n" in *1) echo "- #${n%1}2: the other half of t_x.cpp" >"$OUT/later.md" ;; esac
S
told() { state ".issues[] | select(.number == $1) | [.comments[] | select(.body | contains(\"the other half of t_x.cpp\"))] | length == $2"; }
clash 16 FAKE_SESSION="$MS/leave" FAKE_LEFT="- die Hälfte von t_x.cpp (#161)"
check "the later ticket is told once, before its session starts" told 162 1
check "and its session reads it" \
  sh -c 'grep -q "Left for this ticket by #161" "$1/1-work/prompt.txt" && grep -q "the other half of t_x.cpp" "$1/1-work/prompt.txt"' \
  _ "$(ls -d "$MS/repo/runs/"*-162 | tail -n 1)"
check "the last session gets the lists and the texts of the pull requests" \
  sh -c 'grep -q "later.md" "$1" && grep -q "pr-text.md" "$1"' _ "$MS/log/clash16/in-retro"
check "the report shows what it found missing, and warns before the merge" \
  sh -c 'grep -q "^- die Hälfte von t_x.cpp (#161)" "$1" && grep -q "Vor dem Merge lesen" "$1"' _ "$(report_of 16)"
check "a report without its answer says that nobody looked" \
  sh -c 'grep -q "Das hat niemand geprüft" "$1" && ! grep -q "Vor dem Merge lesen" "$1"' _ "$(report_of 11)"
clash 17 FAKE_SESSION="$MS/leave" FAKE_VERDICTS="human" MAX_TICKETS=1 FAKE_LEFT="Es fehlt nichts."
check "before the merge the later ticket is not told" told 172 0
FAKE_GH=$MS/gh "$MS/bin/gh" pr merge "$(jq '.prs[] | select(.head | startswith("agent/171")) | .number' "$MS/gh/state.json")" --squash
expect 0 "the next start finds the maintainer's merge" mile clash17 17 FAKE_SESSION="$MS/leave" FAKE_LEFT="Es fehlt nichts."
check "then it is told, once" told 172 1
check "and the report says that nothing is missing" \
  sh -c 'grep -q "Nichts, sagt die letzte Sitzung" "$1" && ! grep -q "Vor dem Merge lesen" "$1"' _ "$(report_of 17)"

# plan-check.py on its own: each refusal.
mkdir -p "$LP/p"
refused() { # refused <label> <text in the reason> <sed script on a good proposal>
  rm -f "$LP/p/"*; OUT=$LP/p sh -c "$(proposal 1 'Add the address arbiter' '')"; mv "$LP/p/tickets/1.md" "$LP/p/1.md"; rmdir "$LP/p/tickets"
  sed -i "$3" "$LP/p/1.md"
  got=$(python3 -I tools/loop/plan-check.py "$LP/p" "$LP/covered.json" 2>&1)
  case "$got" in *"$2"*) echo "ok:   plan-check $1" ;; *) echo "FAIL: plan-check $1: $got"; fail=1 ;; esac
}
refused "accepts a good proposal" '"title": "Add the address arbiter"' ''
refused "refuses a title that exists, whatever its case" "has this title already" '1s/.*/# THREADS, and Arbiter/'
refused "refuses a closed ticket's title" "has this title already" '1s/.*/# Kernel memory/'
refused "refuses a file without a title" "the first line is not a title" '1d'
refused "refuses a proposal without its limits" "'## What stays out' is missing" '/^## What stays out/d'
refused "refuses a proposal without a check command" "no check command" 's/`cmake.*`/It/'
refused "refuses an unknown blocker" "#999, which is no ticket" 's/^## What comes/## Blocked by #999\n\n&/'
refused "refuses a blocker that was not accepted" "proposal 2, which was not accepted" 's/^## What comes/## Blocked by proposal 2\n\n&/'

stop_line() { printf '%b' "$1" >"$LP/run.log"; sh tools/loop/stop-line.sh "$LP/run.log" "$2"; }
check "stop-line cuts the call site" test "$(stop_line "a\n$ARB\n" 3)" = "guest: STOP unimplemented svc 0x21 CreateAddressArbiter"
check "stop-line cuts the frame" test "$(stop_line "pica: STOP blend 7 frame 12\n" 3)" = "pica: STOP blend 7"
check "stop-line names a run without a STOP line" test "$(stop_line "guest: enter\n" 137)" = "no STOP line, exit 137: guest: enter"

check "stop-line gives the END line of a run that did all its frames" \
  test "$(stop_line "guest: enter\ndsp: 9 audio frames\nguest: END after 1800 frames\n" 4)" = "guest: END after 1800 frames"
check "a STOP line counts more than an END line" \
  test "$(stop_line "guest: STOP blend 7\nguest: END after 1800 frames\n" 4)" = "guest: STOP blend 7"
check "an END line with another exit code is no good end" \
  test "$(stop_line "guest: END after 1800 frames\n" 139)" = "no STOP line, exit 139: guest: END after 1800 frames"

# play.sh in a checkout of stand-ins: the guest gets an option only when its source has it.
PG=$LP/play; mkdir -p "$PG/tools" "$PG/runtime/guest" "$PG/tmp"
echo 'echo "GUEST BUILD: PASS"; exit "${FAKE_BUILD_EXIT:-0}"' >"$PG/tools/build-guest.sh"
cat >"$PG/tools/run-guest.sh" <<'S'
printf '%s\n' "$*"
for a in "$@"; do save=$a; done
[ "${save#"$TMPDIR"}" = "$save" ] || { [ -d "$save" ] && [ -z "$(ls -A "$save")" ] && echo "empty save folder"; echo x >"$save/file"; }
exit 4
S
played() { # played <guest source> [arguments of play.sh]: what the game was started with, and the exit code
  printf '%s\n' "$1" >"$PG/runtime/guest/main.cpp"; shift
  (cd "$PG"; rc=0; TMPDIR="$PG/tmp" sh "$OLDPWD/tools/loop/play.sh" "$@" || rc=$?; echo "exit $rc") | sed "s|$PG/tmp/[^ ]*|SAVE|"
}
check "play.sh gives no option the guest does not know" \
  test "$(played 'int main() {}  // --frames comes later')" = "GUEST BUILD: PASS
build/import/code.elf 600 build/guest/guest
exit 4"
check "it gives the frames once the guest can count them" \
  test "$(played 'strcmp(argv[i], "--frames")' 90 700 | sed -n 2p)" = "build/import/code.elf 90 build/guest/guest --frames 700"
check "and the files and a new save folder, which is gone after the run" \
  sh -c '[ "$1" = "build/import/code.elf 600 build/guest/guest --frames 1800 --romfs build/import/romfs.bin --save-dir SAVE
empty save folder
exit 4" ] && [ -z "$(ls -A "$2")" ]' _ "$(played '"--save-dir" "--romfs" "--frames"' | sed 1d)" "$PG/tmp"
check "a guest that does not build is not started" \
  test "$(FAKE_BUILD_EXIT=1 played '"--frames"')" = "GUEST BUILD: PASS
exit 1"

printf 'CLOSED\n' >"$LP/states/1"
printf 'CLOSED\n' >"$LP/states/2"
printf 'OPEN\n' >"$LP/states/3"
printf 'OPEN\n' >"$LP/states/4"
cat >"$LP/issues.json" <<'JSON'
[
  {"number":101,"author":{"login":"owner"},"body":"Work\n\n## Blocked by #1, #2\n","labels":[]},
  {"number":102,"author":{"login":"owner"},"body":"Work\n\n## Blocked by #3\n","labels":[]},
  {"number":103,"author":{"login":"owner"},"body":"Work\n\nNo blocker line here.\n","labels":[]},
  {"number":104,"author":{"login":"owner"},"body":"Work\n\nBlocked by #1\n","labels":[{"name":"blocked"}]},
  {"number":105,"author":{"login":"owner"},"body":"Work\n\nBlocked by #1\n","labels":[{"name":"ready"}]},
  {"number":106,"author":{"login":"owner"},"body":"Work\n\nBlocked by #1, #4\n","labels":[]},
  {"number":107,"author":{"login":"stranger"},"body":"Work\n\nBlocked by #1\n","labels":[]}
]
JSON
mkdir -p "$LP/release"
expect 0 "release.sh runs with the stand-in gh" \
  env PATH="$LP/stub:$PATH" FAKE_LOG="$LP/release" \
  FAKE_ISSUES_JSON="$LP/issues.json" FAKE_STATE_DIR="$LP/states" \
  sh tools/loop/release.sh
if grep -Fxq 'issue edit 101 --add-label ready' "$LP/release/gh" &&
   ! grep -Eq 'issue edit (102|103|104|105|106|107) ' "$LP/release/gh" &&
   printf '%s\n' "$LAST_OUT" | grep -qx 'release: #101 ready' &&
   ! printf '%s\n' "$LAST_OUT" | grep -q '102\|103\|104\|105\|106\|107'; then
  echo "ok:   release.sh releases the owner's closed-blocker tickets and leaves every other one"
else echo "FAIL: release.sh edits: $(cat "$LP/release/gh")"; fail=1; fi

# (2) The check of what becomes public, on its own.
publish_check() { printf '%b\n' "$1" | python3 -I tools/loop/publish-check.py "$LP/import/code.elf"; }
expect 0 "publish-check passes ordinary text and zeros" \
  publish_check "+  set(g, 0x234, 0x00400000);\n+0x00000000, 0x00000000, 0x00000000, 0x00000000"
expect 1 "publish-check refuses four words of the image" publish_check "+{ $IMAGE_WORDS }"
expect 1 "publish-check refuses them one per line" publish_check "+$(echo "$IMAGE_WORDS" | sed 's/, /,\\n+/g')"
expect 1 "publish-check refuses a hex string of the image" \
  publish_check "+$(python3 -c 'import sys; print(open(sys.argv[1], "rb").read()[77:97].hex(" "))' "$LP/import/code.elf")"
check "and does not print the bytes" sh -c 'case "$1" in *"PUBLISH: STOP 16 bytes"*) ;; *) exit 1 ;; esac' _ "$LAST_OUT"
expect 1 "publish-check refuses a binary file" publish_check "Binary files /dev/null and b/x.png differ"
blob=$(printf 'a\0b' | git hash-object --stdin)
printf '100644 blob %s\tx.bin\n' "$blob" >"$LP/public-files"
binary() { # binary <blob> <more lines before the last one>
  printf 'diff --git a/x.bin b/x.bin\nnew file mode 100644\nindex %040d..%s\n%bBinary files /dev/null and b/x.bin differ\n' 0 "$1" "${2:-}" |
    python3 -I tools/loop/publish-check.py "$LP/import/code.elf" "$LP/public-files"
}
expect 0 "publish-check passes a binary file that is public already" binary "$blob"
expect 1 "but no other one" binary "$(echo other | git hash-object --stdin)"
expect 1 "nor one whose index line is not git's own" binary "$blob" "x\n"
expect 0 "publish-check passes a removed line, which is public already" publish_check "-{ $IMAGE_WORDS }"

# (3) The sandbox itself, for real. The model API is a small server here.
SB=$FIX/sandbox; rm -rf "$SB"; mkdir -p "$SB/tree" "$SB/out" "$SB/pi" "$SB/ro"; echo fact >"$SB/ro/fact"
echo '{"deepseek":{"type":"api_key","key":"test-key-0001"},"opencode-go":{"type":"api_key","key":"test-key-0002"}}' >"$SB/pi/auth.json"
echo '{"defaultProvider":"deepseek","defaultModel":"m","packages":["npm:x"]}' >"$SB/pi/settings.json"
box() { PI_HOME="$SB/pi" sh tools/loop/sandbox.sh "$@"; }
expect 5 "the sandbox returns the command's exit code" box "$SB/tree" -- sh -c 'exit 5'
mkfifo "$SB/open"
expect 0 "the sandbox's command gets no input that never ends" \
  sh -c 'exec timeout 10 sh tools/loop/sandbox.sh "$1" -- cat <>"$2"' _ "$SB/tree" "$SB/open"
expect 0 "the sandbox writes its tree and /out" \
  box --out "$SB/out" "$SB/tree" -- sh -c 'echo a >a && echo b >/out/b'
check "and both are there afterwards" test -f "$SB/tree/a" -a -f "$SB/out/b"
expect 0 "the sandbox hides what lies next to the tree and in the home directory" \
  box "$SB/tree" -- sh -c '[ "$(ls -A ..)" = tree ] && [ ! -e "$HOME/.config" ] && [ ! -e "$HOME/.ssh" ]'
expect 0 "the sandbox keeps --ro read-only" \
  box --ro "$SB/ro" /run/fact "$SB/tree" -- sh -c 'grep -q fact /run/fact/fact && ! touch /run/fact/x 2>/dev/null'
for part in build-tools/35 platforms/android-34 ndk/27 platform-tools cmdline-tools licenses; do
  mkdir -p "$SB/sdk/$part"; echo tool >"$SB/sdk/$part/tool"
done
expect 0 "the sandbox shows the Android SDK's NDK, build tools and platforms read-only, and names the SDK" \
  env ANDROID_SDK="$SB/sdk" PI_HOME="$SB/pi" sh tools/loop/sandbox.sh "$SB/tree" -- sh -c '
    [ "$ANDROID_SDK" = "$1" ] &&
    for p in ndk/27 build-tools/35 platforms/android-34; do
      grep -q tool "$1/$p/tool" && ! touch "$1/$p/x" 2>/dev/null || exit 1
    done' _ "$SB/sdk"
expect 0 "but not its platform-tools (adb), cmdline-tools (downloads) or licenses" \
  env ANDROID_SDK="$SB/sdk" PI_HOME="$SB/pi" sh tools/loop/sandbox.sh "$SB/tree" -- sh -c '
    [ ! -e "$1/platform-tools" ] && [ ! -e "$1/cmdline-tools" ] && [ ! -e "$1/licenses" ]' _ "$SB/sdk"
mkdir -p "$SB/ccache"
expect 0 "with --ccache the sandbox shows the directory writable as ccache's, and it keeps what was written" \
  box --ccache "$SB/ccache" "$SB/tree" -- sh -c '
    [ "$CCACHE_DIR" = "$HOME/.cache/ccache" ] && [ -z "${CCACHE_DISABLE:-}" ] && echo hit >"$CCACHE_DIR/entry"'
check "and the entry is there afterwards" grep -qx hit "$SB/ccache/entry"
expect 0 "without --ccache a build in the sandbox compiles without a cache" \
  box "$SB/tree" -- sh -c '[ "$CCACHE_DISABLE" = 1 ] && [ -z "${CCACHE_DIR:-}" ] && [ ! -e "$HOME/.cache/ccache" ]'
expect 2 "the sandbox refuses a ccache directory that does not exist" box --ccache "$SB/none" "$SB/tree" -- true
check "and names it" sh -c 'case "$1" in *"sandbox: STOP no such directory: $2"*) ;; *) exit 1 ;; esac' _ "$LAST_OUT" "$SB/none"
expect 0 "the sandbox has no network without --net" \
  box "$SB/tree" -- python3 -c 'import os; assert os.listdir("/sys/class/net") == ["lo"] if os.path.isdir("/sys/class/net") else open("/proc/net/dev").read().count(":") == 1'

cat >"$SB/api.py" <<'PY'
import http.server, json, sys
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_POST(self):
        body = self.rfile.read(int(self.headers["Content-Length"])).decode()
        out = f"{self.path} {self.headers['Authorization']} {body}".encode()
        open(sys.argv[1] + ".log", "wb").write(out)
        self.send_response(200); self.end_headers(); self.wfile.write(b"streamed answer")
s = http.server.HTTPServer(("127.0.0.1", 0), H)
open(sys.argv[1] + ".tmp", "w").write(str(s.server_port))
import os; os.rename(sys.argv[1] + ".tmp", sys.argv[1])
s.serve_forever()
PY
python3 "$SB/api.py" "$SB/port" & api=$!
i=0; while [ ! -f "$SB/port" ] && [ "$i" -lt 100 ]; do sleep 0.1; i=$((i + 1)); done
expect 0 "a session reaches the model API and nothing that is not listed" \
  env MODEL_UPSTREAM="http://127.0.0.1:$(cat "$SB/port")" PI_HOME="$SB/pi" \
  sh tools/loop/sandbox.sh --net "$SB/tree" -- sh -c '
    [ "$(curl -sS -d question -H "Authorization: Bearer mine" http://127.0.0.1:3128/model/chat/completions)" = "streamed answer" ] || exit 11
    ! curl -sSf -d x http://127.0.0.1:3128/model/other 2>/dev/null || exit 12
    ! curl -sS https://github.com 2>/dev/null || exit 13
    ! grep -rq "test-key-0001" "$HOME/.pi" /proc/self/environ || exit 14
    ! grep -q "packages" "$HOME/.pi/agent/settings.json" || exit 15
    jq -e ".defaultProvider == \"deepseek\" and .defaultModel == \"deepseek-flash\"" "$HOME/.pi/agent/settings.json" >/dev/null || exit 16
    jq -e ".providers.deepseek.baseUrl == \"http://127.0.0.1:3128/model\"" "$HOME/.pi/agent/models.json" >/dev/null || exit 17'
check "the proxy adds the key outside the sandbox" \
  sh -c '[ "$(cat "$1")" = "/chat/completions Bearer test-key-0001 question" ]' _ "$SB/port.log"
check "the proxy names the refused host" \
  sh -c 'case "$1" in *"netproxy: STOP host not allowed: '"'github.com:443'"'"*) ;; *) exit 1 ;; esac' _ "$LAST_OUT"
expect 0 "with PROVIDER=oc a session uses OpenCode Go, its model and its key" \
  env PROVIDER=oc MODEL_UPSTREAM="http://127.0.0.1:$(cat "$SB/port")/inference/go/openai/v1" PI_HOME="$SB/pi" \
  sh tools/loop/sandbox.sh --net "$SB/tree" -- sh -c '
    [ "$(curl -sS -d question2 http://127.0.0.1:3128/model/chat/completions)" = "streamed answer" ] || exit 11
    ! grep -rq "test-key-0002" "$HOME/.pi" /proc/self/environ || exit 14
    jq -e ".defaultProvider == \"opencode-go\" and .defaultModel == \"deepseek-v4.1-flash\"" "$HOME/.pi/agent/settings.json" >/dev/null || exit 16
    jq -e ".providers | keys == [\"opencode-go\"] and .[\"opencode-go\"].baseUrl == \"http://127.0.0.1:3128/model\"" "$HOME/.pi/agent/models.json" >/dev/null || exit 17'
check "and the proxy sends it to OpenCode Go's path with OpenCode Go's key" \
  sh -c '[ "$(cat "$1")" = "/inference/go/openai/v1/chat/completions Bearer test-key-0002 question2" ]' _ "$SB/port.log"
expect 0 "MODEL names another model of the provider" \
  env PROVIDER=oc MODEL=glm-5.3 MODEL_UPSTREAM="http://127.0.0.1:$(cat "$SB/port")" PI_HOME="$SB/pi" \
  sh tools/loop/sandbox.sh --net "$SB/tree" -- jq -e '.defaultModel == "glm-5.3"' "$HOME/.pi/agent/settings.json"
kill "$api" 2>/dev/null || true
expect 2 "the sandbox refuses a provider it does not know" env PROVIDER=xx PI_HOME="$SB/pi" sh tools/loop/sandbox.sh "$SB/tree" -- true
check "and names it" sh -c 'case "$1" in *"sandbox: STOP unknown provider: xx"*) ;; *) exit 1 ;; esac' _ "$LAST_OUT"
check "a tunnel needs a listed host and port 443" python3 - <<'PY'
import sys
sys.dont_write_bytecode = True
sys.path.insert(0, "tools/loop")
from netproxy import read_hosts, tunnel_target as t
h = read_hosts("docs/reference/ALLOWED-HOSTS")
assert t("www.3dbrew.org:443", h) == ("www.3dbrew.org", 443) and t("WWW.3dbrew.org:443", h)
for bad in ("www.3dbrew.org:80", "www.3dbrew.org", "x.www.3dbrew.org:443", "www.3dbrew.org.evil.example:443",
            "127.0.0.1:443", ":443", "user@www.3dbrew.org:443"):
    assert t(bad, h) is None, bad
PY

area_done loop
