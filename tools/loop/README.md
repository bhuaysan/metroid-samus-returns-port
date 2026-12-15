# The loop

The outer loop gives Pi one ticket at a time. Each ticket gets a fresh
session, its own branch and its own worktree. The loop is new; nothing in it
comes from Okarina-RGDS.

**State: a skeleton.** `run.sh` has not run against Pi or GitHub yet. It
starts in dry-run mode and only prints what it would do.

## Files

| File | What it does |
| --- | --- |
| `run.sh` | picks the next `ready` ticket, starts Pi in a worktree, records the outcome in `runs/` |
| `prompt.md` | the text every session starts with; the ticket's title and body follow it |
| `stop-to-ticket.sh` | turns the last `STOP` line of a log into a ticket, once per line |
| `labels.sh` | creates the labels the loop uses; run it once per repository |

## Use

```sh
sh tools/loop/labels.sh                  # once
sh tools/loop/run.sh                     # dry run: prints the plan for the next ticket
DRY_RUN=0 MAX_TICKETS=1 sh tools/loop/run.sh
```

Settings are environment variables; `run.sh` lists them at its top. Set
`PI_ARGS` to the model and provider options of your Pi version (`pi --help`).

## Before the first real run

- Check that `pi --mode json -p "<text>"` works in your Pi version and what
  its event stream holds. `run.sh` only stores the stream in `runs/`; reading
  tokens and cost out of it is not built.
- Put the network filter in place. The loop itself does not restrict the
  network. Without the filter, the clean-room rule rests on `AGENTS.md` alone.
- Give `gh` a token that reaches this repository only.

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

- reading tokens and cost from Pi's event stream
- the reviewer session with a second model, and the merge
- a lock per device, so two loops never use one handheld
- setting `needs-human` when a pull request touches a protected path
