# The loop

The outer loop gives Pi one ticket at a time, and writes new ones from what
stops the game. Each ticket gets a fresh
session, its own branch and its own clone. The loop is new; nothing in it
comes from Okarina-RGDS.

**State: watched runs; three tickets of the trial are done.** `run.sh` starts
in dry-run mode and only prints what it would do; its tests use stand-ins for
`gh`, the sandbox and `git fetch`. The merge switch is off.

After each ticket `runs/<run>/summary.txt` carries the outcome, every verdict,
the repairs, whether a protected path changed, whether it was merged, and
time, tokens and cost, as a sum and per session. Each session has its own
folder there with its prompt, its `/out` files and `events.jsonl.gz`.

## Files

| File | What it does |
| --- | --- |
| `run.sh` | the driver: picks the next `ready` ticket, starts Pi in the sandbox, tests and publishes the result, records the outcome in `runs/` |
| `sandbox.sh` | runs one command without the home directory, the GitHub token, the model key and, by default, the network |
| `netproxy.py` | the sandbox's only way out: the hosts of `ALLOWED-HOSTS`, and the model API with the key added outside |
| `publish-check.py` | refuses text with bytes of the game image, and binary files, before anything becomes public |
| `prompt.md` | what a working session is told; the ticket follows it |
| `review.md` | what the reviewer is told; the ticket and the pull request's text follow it |
| `review-hints.sh` | lists the lines of a change a reviewer must settle: possible addresses, claims with a source, leftovers |
| `rework.md` | what a repairing session is told; the same and the last review follow it |
| `release.sh` | gives `ready` to unlabelled open tickets whose `Blocked by` tickets are all closed |
| `plan.md` | what the planner is told; the files it reads lie in `/in` |
| `plan-check.py` | refuses a proposed ticket without a source, limits or a check command, and one that exists |
| `stop-line.sh` | what ended a run of the game, as one line that is the same for the same missing thing |
| `labels.sh` | creates the labels the loop uses; run it once per repository |

## Use

```sh
sh tools/loop/labels.sh                  # once
build/romtool import <dump> --out build/import   # once; the loop stops without it
sh tools/loop/run.sh                     # dry run: prints the plan for the next ticket
DRY_RUN=0 MAX_TICKETS=1 sh tools/loop/run.sh
```

Settings are environment variables; `run.sh` lists them at its top. The model
and the thinking level are the defaults of your Pi configuration.

## Who may do what

| | session | driver |
| --- | --- | --- |
| runs | in the sandbox | on the host |
| writes | its own clone and `/out` | `runs/`, the branch, GitHub |
| GitHub token, home directory | no | yes |
| model key | no, the proxy adds it | the proxy reads it |
| network | `ALLOWED-HOSTS` and the model API | yes |

A session commits and writes `outcome`, `title` and `body.md` to `/out`.
The driver takes the commits as a bundle, checks them against the game image,
runs `preflight` on a fresh clone in the sandbox without a network, and only
then pushes. It never runs git or a script in the session's clone on the host.
Tickets and comments count only when the repository's owner wrote them.

What this does not cover: the sandbox shares the kernel with the host;
`publish-check.py` knows hex only and compares with `code.elf` only; and the
reviewer is the same model as the session it reviews, unless `REVIEW_ARGS`
names another.

A ticket without a pull request keeps its clones in `../worktrees/<run>/` for
a look; delete them when you are done.

## Review and merge

1. The work session's commits pass the checks above. Nothing is pushed yet.
2. A reviewer with a fresh context gets a throwaway clone, the ticket and the
   pull request's text, and the lines `review-hints.sh` found. Its verdict is
   `pass`, `fix` or `human`. A `pass` counts only when a second reviewer, who
   is not told of the first, passes the same commits (`REVIEW_PASSES`).
3. `fix` starts a repairing session; its commits pass the same checks and are
   reviewed again. After `MAX_REWORK` repairs (2) the maintainer decides.
4. The driver pushes the last tested commits, opens the pull request and posts
   every review on it.

With `MERGE=1` the driver then merges (squash), if all of this holds: the last
verdict is `pass`, no protected path changed, `main` is where it was when the
tests ran, and GitHub accepts it. In every other case the ticket gets
`needs-human` and the pull request waits. A missing or unclear verdict counts
as `human`.

Protected paths are the rules (`AGENTS.md` and its like), `ALLOWED-HOSTS`,
`tools/loop/`, the gate scripts with `tests/run.sh`, `tests/lib.sh` and
`tests/tools/`, and every deleted test file. A ticket that adds a test area
changes the gate, so it always waits for the maintainer.

Measured on 2026-12-16, with a stand-in for GitHub:

- #35 before its rework, whose faults the maintainer had found: without the
  list of lines one review of two found the title addresses and none the
  unsourced claim; with it three of three found both. One case is not a rate.
- #36 (8,700 lines), review and repair by the loop: fix, fix, pass, fix, so it
  ended with the maintainer. 22 minutes and 1.11 USD. The points were real and
  got fewer, but a change of this size does not pass in two repairs. Small
  tickets are what makes the switch useful.

- #43 as the loop's first run left it, with another title's address for the
  linear heap: two reviews of two had passed it. Neither asked whether the
  value held for this game. With that question, the list of memory addresses
  and `docs/titles/msr.md`, five of five gave `fix` and named the address, the
  condition on the page and the test that had copied the fault. Three of them
  had only the kernel release in `msr.md`, not the conclusion. 136 to 306
  seconds and 0.09 to 0.12 USD each. A fact that `msr.md` lacks was not tried.

Turn the switch on only after the trial's "keep": the reviewer's verdicts are
compared with the maintainer's decisions first.

## New tickets

Between two tickets the driver looks at the main branch. When it changed, the
driver builds it and starts the game for `PLAY_SECONDS` (60) in the sandbox.
`runs/frontier.tsv` keeps one line per commit: how far the game got.

A planner session starts in two cases: no open ticket is about the line that
ended the game, or no ticket is ready and none waits for its merge. A ticket
is about the line when it holds it, names the missing kernel call, or was
named by a planner before. The import map (`MAP_TICKET`, #28) names
everything and covers nothing.

The planner writes at most three proposals. `plan-check.py` refuses one
without a source, limits or a check command, one whose title exists, and one
with an unknown blocker; the check of what becomes public comes after. The
driver creates the rest with the label `planned`: `ready` when nothing blocks
it, `needs-human` when it would change the loop, the gate or the rules.
Nobody reads a new ticket before a session works on it; look at the label
`planned` now and then.

Measured on 2026-12-16 with the real tickets and a stand-in for GitHub: with
#18 open the line was covered and nothing was planned. With #18 hidden the
planner wrote three tickets in 6 minutes for 0.20 USD: the work of #18 in two
parts, and the two kernel calls the game reaches next, which no ticket had.

The loop stops when `STALL_LIMIT` (10) more states of main end the game at
the same line. Some parts do not move that line, the renderer for example;
raise the limit for them. `PLAN=0` turns all of this off.

## The trial

The loop starts as a trial with a fixed frame. The question: does the loop
close tickets at a lower cost than an attended session?

- Frame: the first ten import tickets, watched; two tickets done in an
  attended session as the comparison.
- Numbers, per ticket, from `runs/`: outcome, wall time, tokens and cost, and
  the maintainer's rework; from #38 on also the reviewer's verdict next to the
  maintainer's. Blocked and rejected tickets count in the cost.
- Verdict: keep, kill or needs-more. The loop runs overnight only after
  "keep".

## Not built yet

- a timer, a daily budget and a report
- a lock per device, so two loops never use one handheld
