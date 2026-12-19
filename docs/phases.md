# Phases

The port is built in phases. Each phase is a milestone on GitHub. The
unattended loop (`tools/loop/`) works through one milestone at a time and
merges its tickets into the branch `milestone/<number>-<name>`. The maintainer
merges that branch into `main` with one pull request.

A milestone's description ends with its goal, which the loop checks:

- `Goal: tickets`: done when all of its tickets are closed and the planner,
  asked once more, finds nothing the milestone still asks for;
- `Goal: the run ends with /<expression>/`: done when all of its tickets are
  closed and the game's run on the host ends with a matching line.

The rows named below are rows of the import map in #28. The order on GitHub
is not the order of the work: milestone 6 came after milestone 5 was made,
and is worked before it.

| Order | Milestone | Goal | State |
| --- | --- | --- | --- |
| 1 | 1, Phase 1: Kernel | the run ends with a request for a service | on `main` |
| 2 | 2, Phase 2: Renderer on the host | tickets | on `main` |
| 3 | 3, Phase 3: Services | 1800 frames on the host without a stop | on `main` |
| 4 | 4, Phase 4: Boundary and savestates | tickets | on `main`, in part |
| 5 | 6, Phase 4b: Savestates and the rest of the boundary | tickets | on `main` |
| 6 | 5, Phase 5: App on the devices | not set | waits |

## Phase 1: Kernel

The kernel calls the game needs until it asks for its first service:
threads, synchronisation, IPC and `srv:`.

- Tickets: #18, #19, #49, #50.
- On `main` through #54 (merge commit `a714308`).

## Phase 2: Renderer on the host

The PICA200 replay renderer with its tests on llvmpipe, up to the complete
`pica-replay` tool.

- Tickets: #22 to #27, #64, #68.
- On `main` through #63 (merge commit `7edd9c7`).

## Phase 3: Services

The services of rows 14 to 24, in the order the game asks for them, until it
runs on the host for 1800 frames without a stop.

- Tickets: #20, #73 to #75, #79 to #81, #85 to #87, #90, #91, #94 to #96,
  #99, #100, #105 to #107, #109, #110.
- On `main` through #115 (merge commit `2866b2f`).
- Result: the run ends with `guest: END after 1800 frames`. After its start the
  game makes no more service calls and sends no GX command list; it waits on
  VBlank and audio until the end (measured on `main` at `2866b2f`).

## Phase 4: Boundary and savestates

Rows 25 to 28: the trace tooling, the boundary to the app and savestates.

- Tickets: #118 (row 25, `--svc-trace`, `tools/trace-diff.py`,
  `tools/azahar-svctrace.py`), #119 (the capture core), #120 (`pica-live` and
  the frame queue, the first part of row 26).
- On `main` through #126 (merge commit `a0f9dad`).
- The milestone ended after these three tickets, the first ones the planner
  wrote; the rest of rows 26 to 28 went to milestone 6. Since #128 the loop
  asks the planner once more before a goal of tickets ends.

## Phase 4b: Savestates and the rest of the boundary

Milestone 6. The parts of row 26 that #120 kept out (boundary input and app
events, the guest side of the audio ring), the kept svc-line ring and the
fatal-signal writer in `svc.cpp`, the savestate core (row 27), and savestates
of services and frame records (row 28). The game makes no service calls after
its start, so these are tested with test programs.

- Tickets: #129 to #131, #137 to #139, #143 to #145.
- On `main` through #151 (merge commit `ec07f4f`).
- The milestone also brought rows 18 (`y2r:u`, #139) and 24 (the DSP mixer and
  voices, #137) of the import map.

## Phase 5: App on the devices

Milestone 5. The Android app on the RG DS, then the RG DS Plus. It needs the
maintainer at the device. Before it starts, it needs a goal and rows of the
import map for the app. A picture of the game on the device needs the game to
draw: why it only waits after its start is found with Azahar, outside the
loop.
