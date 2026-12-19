# The loop

The outer loop gives Pi one ticket at a time, and writes new ones from what
stops the game. Each ticket gets a fresh
session, its own branch and its own clone. The loop is new; nothing in it
comes from Okarina-RGDS.

`start.sh` is the command for a run nobody watches: it works through one
milestone and reports. `run.sh` alone starts in dry-run mode and only prints
what it would do. The tests use stand-ins for GitHub, Pi and the sandbox.

After each ticket `runs/<run>/summary.txt` carries the outcome, every verdict,
the repairs, whether a protected path changed, whether it was merged, and
time, tokens and cost, as a sum and per session. Each session has its own
folder there with its prompt, its `/out` files and `events.jsonl.gz`.

## Files

| File | What it does |
| --- | --- |
| `start.sh` | works through one milestone: `run.sh` with the settings for it, on a computer kept awake |
| `milestone.sh` | the part of `run.sh` that knows milestones: which one, its branch, its goal, its end |
| `report.py` | the maintainer's report, in German, from what the driver recorded |
| `retro.md` | what the last session of a milestone is told: look back, suggest, and list what is still left over |
| `run.sh` | the driver: picks the next `ready` ticket, starts Pi in the sandbox, tests and publishes the result, records the outcome in `runs/` |
| `sandbox.sh` | runs one command without the home directory, the GitHub token, the model key and, by default, the network |
| `netproxy.py` | the sandbox's only way out: the hosts of `ALLOWED-HOSTS`, and the model API with the key added outside |
| `publish-check.py` | refuses text with bytes of the game image before anything becomes public, and binary files that the public reference commit does not have |
| `prompt.md` | what a working session is told; the ticket follows it |
| `review.md` | what the reviewer is told; the ticket and the pull request's text follow it |
| `review-hints.sh` | lists the lines of a change a reviewer must settle: possible addresses, claims with a source, assumptions, pages that are not listed, leftovers, checks removed from `tests/`, checks of the reference an imported test lacks |
| `rework.md` | what a repairing session is told; the same and the last review follow it |
| `release.sh` | gives `ready` to unlabelled open tickets whose `Blocked by` tickets are all closed |
| `plan.md` | what the planner is told; the files it reads lie in `/in` |
| `plan-check.py` | refuses a proposed ticket without a source, limits or a check command, and one that exists |
| `stop-line.sh` | what ended a run of the game, as one line that is the same for the same missing thing |
| `play.sh` | builds the guest and plays the game, for the driver and the planner alike |
| `labels.sh` | creates the labels the loop uses; run it once per repository |

## Use

```sh
sh tools/loop/labels.sh                  # once
build/romtool import <dump> --out build/import   # once; the loop stops without it
sh tools/loop/start.sh                   # the first open milestone, to its end
sh tools/loop/start.sh 3                 # or a certain one
sh tools/loop/start.sh --provider oc 6   # the model through OpenCode Go; ds, the default: DeepSeek
touch runs/STOP                          # stop after the ticket in work; ^C stops at once
sh tools/loop/run.sh                     # dry run: prints the plan for the next ticket
DRY_RUN=0 MAX_TICKETS=1 sh tools/loop/run.sh      # one ticket, no milestone
```

Settings are environment variables; `run.sh` lists them at its top. The
provider (`--provider` or `PROVIDER`) picks the model API, the key in Pi's
`auth.json` and the model; `MODEL` names another model of it. The thinking
level is the default of your Pi configuration.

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
then pushes. A session runs `preflight.sh --since origin/main`, the areas it
touched: the full stage in each of 16 sessions of the first milestone took a
quarter of their time. It never runs git or a script in the session's clone on the host.
Timing tests fail when other programs load the machine: the driver waits for a
load below `LOAD_LIMIT` (the number of cores) before its preflight, at most
`QUIET_WAIT` (1800 s), and runs a preflight that is red under load once more
when the load drops, before a session repairs anything. The first log stays as
`preflight-busy.log`.
Tickets and comments count only when the repository's owner wrote them.

What this does not cover: the sandbox shares the kernel with the host;
`publish-check.py` knows hex only and compares with `code.elf` only; and the
reviewer is the same model as the session it reviews, unless `REVIEW_ARGS`
names another.

A ticket without a pull request keeps its clones in `../worktrees/<run>/` for
a look; delete them when you are done.

## Milestones

A milestone on GitHub is one phase of the port; a ticket belongs to it through
its milestone field. Its description ends with a line the driver can check:

    Goal: tickets
    Goal: the run ends with /^guest: STOP GetServiceHandle/

With the first a milestone is complete when all of its tickets are closed and
the planner, asked once more on that state of the branch, writes no new one.
The second asks instead that all of its tickets are closed and that the line
which ends the game matches the expression (`grep -E`). A milestone without
such a line does not start.

1. The driver makes the branch `milestone/<number>-<name>` from `main`, or
   merges `main` into it when it exists.
2. It takes the milestone's `ready` tickets, the lowest number first. Each
   keeps its own branch and pull request, to the milestone's branch. What
   passes the review is merged there and the ticket is closed; `main` is never
   touched.
3. When no ticket is ready, it looks at the pull requests that wait for the
   maintainer. One that no longer merges, because others were merged since,
   gets a session that merges the milestone's branch into it and repairs what
   the last review left. The result is tested and reviewed like any work, and
   merged when it passes; the maintainer still merges it when a review asked
   for a decision or a protected file changed. Each state of the two branches
   is tried once (`runs/renewed.txt`).
4. While the goal is not reached, the planner writes tickets into the
   milestone: when no ticket is about the line that ends the game, and when no
   ticket is ready and none waits for the maintainer. For a goal of tickets it
   is asked once more when every ticket is closed, and compares the
   milestone's text with the branch.
5. When it is complete, the driver tests the branch as a whole, opens one pull
   request to `main`, lets a last session look back, and ends. The maintainer
   merges with a merge commit; the next start closes the milestone and takes
   the next one.

It ends earlier when everything left waits for the maintainer, when
`MAX_BLOCKED_IN_A_ROW` or `STALL_LIMIT` is met, or when the model API stays
away. The next start goes on from there: a pull request the maintainer merged
into the milestone's branch closes its ticket, and a ticket a dead driver left
`in-progress` is given back.

Every end writes `runs/reports/<time>-milestone-<number>.md`: what is done,
what it cost, how far the game got, what waits for the maintainer and why, and which of it conflicts. It
stays on this machine. There is no limit on cost and no timer.

Measured on 2026-12-17 with real sessions and a stand-in for GitHub:

- A milestone with #22 alone, from the start to the report: the work, a review
  that gave `fix`, a repair, two that passed, the merge, the pull request to
  main and the look back. 27 minutes of sessions, 0.78 USD.
- A kernel milestone without a ticket, stopped after one: the planner wrote
  three tickets into it (270 seconds, 0.21 USD) and the first was done, passed
  twice and merged (0.47 USD).

- The state of #51 as it waited, in conflict and with one false comment: one
  session merged and repaired it, two reviews passed it, it was merged, and
  the milestone reached its goal. 8 minutes of sessions, 0.23 USD. No session
  ran the full preflight.

Milestones are worked in order. A closed ticket counts as done for its own
milestone; its code reaches another one only through `main`.

## Skills

The sessions use Matt Pocock's skills from `~/.agents/skills` (`SKILLS`). The
sandbox mounts only those a session needs, read-only; Pi sees no other.

| Session | Skills |
| --- | --- |
| work, repair | `tdd`, `diagnosing-bugs`, `codebase-design` (which `tdd` refers to) |
| review | `code-review`: its two axes, one after the other |
| plan | `to-tickets`: its rules for cutting work |
| look back | `retro`, `writing-for-agents` |

They are written for a session with a person, subagents and GitHub; the
prompts say what wins. Left out: the skills that interview somebody
(`grilling`, `grill-me`, `grill-with-docs`, `triage`, `wayfinder`, `wizard`),
and `implement`, `implement-spec` and `to-spec`, whose part the driver, the
milestone's branch and its description have.

## Review and merge

1. The work session's commits pass the checks above. Nothing is pushed yet.
2. A reviewer with a fresh context gets a throwaway clone, the ticket and the
   pull request's text, and the lines `review-hints.sh` found. Its verdict is
   `pass`, `fix` or `human`. A `pass` counts only when a second reviewer, who
   is not told of the first, passes the same commits (`REVIEW_PASSES`).
   Before that, commits that are not green get a repairing session with the
   end of the driver's log; it counts as one of the repairs below.
3. `fix` starts a repairing session; its commits pass the same checks and are
   reviewed again. After `MAX_REWORK` repairs (3) the maintainer decides.
4. The driver pushes the last tested commits, opens the pull request and posts
   every review on it.

With `MERGE=1` the driver then merges (squash, with the pull request's title
and text as the message; the branch's commit messages do not reach the target
branch, and the reviewers judge the text instead), if all of this holds: the last
verdict is `pass`, no protected path changed, the target branch is where it was when the
tests ran, and GitHub accepts it. In every other case the ticket gets
`needs-human` and the pull request waits. A missing or unclear verdict counts
as `human`, with one exception: a reviewer that runs out of time
(`REVIEW_TIMEOUT`, 30 minutes) says nothing about the commits, and another one
reviews them again, `REVIEW_RETRIES` times per ticket (1). Its verdict is
listed as `timeout`. Each reviewer is told its time. The reviewers of #177 and
#178 (5,400 and 8,900 lines) ran out of it, and the maintainer had to review.

What a ticket asks and its work does not bring stands in the session's
`/out/later.md`, one line `- #<number>: <what is missing>` for each thing, with
the open ticket that has to bring it. The sessions find the open tickets in
`/in/tickets.md`. The list goes into the pull request and to the reviewers, who
give `fix` when something comes later and no line says so. At the merge, by the
driver or in a milestone by the maintainer, the driver writes it as a comment
on the later ticket, and so into that ticket's session. A line that no open
ticket takes keeps the driver from merging. At the end of a milestone the last
session looks whether everything came, and the report has the answer under
"Liegen geblieben". In Phase 2 parts of four renderer tests were lost because
only the text of three pull requests named them (#64). Without a milestone
nothing is written on the later ticket when the maintainer merges by hand.

Protected paths are the rules (`AGENTS.md` and its like), `ALLOWED-HOSTS`,
`tools/loop/`, the gate scripts with `tests/run.sh`, `tests/lib.sh` and
`tests/tools/` and `tests/loop/`, and every deleted test file. A ticket that adds a test area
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
  Again on 2026-12-17 with the skill `code-review`, and the kernel release but
  not the conclusion in `msr.md`: three of three, 160 to 177 seconds and 0.11
  USD each.

In a milestone the switch is on, because its branch is not `main`. For runs
without a milestone it stays off until the trial's "keep": the reviewer's
verdicts are compared with the maintainer's decisions first.

## New tickets

Between two tickets the driver looks at the main branch. When it changed, the
driver builds it and starts the game in the sandbox with `play.sh`. The run ends
at the first thing that is missing, after `PLAY_FRAMES` (1800) frames, or after
`PLAY_SECONDS` (600). The game gets `--frames`, its files and an empty save
folder as soon as the guest knows these options. A run that did all its frames
ends with `guest: END after 1800 frames`, and a milestone's goal can ask for
this line; when the goal asks for another number, the loop stops and says so.
`runs/frontier.tsv` keeps one line per commit: how far the game got.

A planner session starts in two cases: no open ticket is about the line that
ended the game, or no ticket is ready and none waits for its merge. A ticket
is about the line when it holds it, names the missing kernel call, or was
named by a planner before. The import map (`MAP_TICKET`, #28) names
everything and covers nothing.

The planner writes at most three proposals, each up to about 2,500 lines of
change with its tests; it counts the reference files and splits a larger row.
`plan-check.py` refuses one
without a source, limits or a check command, one whose title exists, and one
with an unknown blocker; the check of what becomes public comes after. The
driver creates the rest with the label `planned`: `ready` when nothing blocks
it, `needs-human` when it would change the loop, the gate or the rules: when
"What comes" names such a path that "What stays out" does not name too. A
ticket that only cites `AGENTS.md` there and keeps it out is `ready`.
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

- a check of a finished milestone's whole change by a reviewer; each ticket
  was reviewed alone
- a lock per device, so two loops never use one handheld
