# The loop

The outer loop gives Pi one ticket at a time. Each ticket gets a fresh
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
| `stop-to-ticket.sh` | turns the last `STOP` line of a log into a ticket, once per line |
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

Turn the switch on only after the trial's "keep": the reviewer's verdicts are
compared with the maintainer's decisions first.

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

- new tickets from the game's own `STOP` lines (#39)
- a lock per device, so two loops never use one handheld
