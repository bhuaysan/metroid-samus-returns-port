# The loop

The outer loop gives Pi one ticket at a time. Each ticket gets a fresh
session, its own branch and its own clone. The loop is new; nothing in it
comes from Okarina-RGDS.

**State: watched runs; three tickets of the trial are done.** `run.sh` starts
in dry-run mode and only prints what it would do; its tests use stand-ins for
`gh`, the sandbox and `git fetch`. After each session `summary.txt` carries the outcome, wall time,
tokens and cost, and `events.jsonl` is kept compressed as `events.jsonl.gz`.

## Files

| File | What it does |
| --- | --- |
| `run.sh` | the driver: picks the next `ready` ticket, starts Pi in the sandbox, tests and publishes the result, records the outcome in `runs/` |
| `sandbox.sh` | runs one command without the home directory, the GitHub token, the model key and, by default, the network |
| `netproxy.py` | the sandbox's only way out: the hosts of `ALLOWED-HOSTS`, and the model API with the key added outside |
| `publish-check.py` | refuses text with bytes of the game image, and binary files, before anything becomes public |
| `prompt.md` | the text every session starts with; the ticket's title and body follow it |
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

The session commits and writes `outcome`, `title` and `body.md` to `/out`.
The driver takes the commits as a bundle, checks them against the game image,
runs `preflight` on a fresh clone in the sandbox without a network, and only
then pushes. It never runs git or a script in the session's clone on the host.
Tickets and comments count only when the repository's owner wrote them.

What this does not cover: the sandbox shares the kernel with the host;
`publish-check.py` knows hex only and compares with `code.elf` only; and a
session can still weaken a test or a gate script in its own commits. The
maintainer's review catches that until the reviewer exists.

A ticket without a pull request keeps its clones in `../worktrees/<run>/` for
a look; delete them when you are done.

## The trial

The loop starts as a trial with a fixed frame. The question: does the loop
close tickets at a lower cost than an attended session?

- Frame: the first ten import tickets, watched; two tickets done in an
  attended session as the comparison.
- Numbers, per ticket, from `runs/`: outcome, wall time, tokens and cost, and
  the maintainer's rework. Blocked and rejected tickets count in the cost.
- Verdict: keep, kill or needs-more. The loop runs overnight only after
  "keep".

## Not built yet

- the reviewer session, and the merge (#38)
- new tickets from the game's own `STOP` lines (#39)
- a lock per device, so two loops never use one handheld
- setting `needs-human` when a pull request touches a protected path
