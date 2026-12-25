# Render CPU time and repeated presents (#335)

RG DS, 2026-12-24, Vulkan at panel size. In recorded play the render thread
saved 3.64 ms of CPU per guest frame in the slowest quarter (16.64 to 13.00).
The mean guest rate rose from 55.67 to 57.97 frames/s. The renderer does less
work on memory records. The app presents a pair when either screen can have
changed. The renderer allows five Vulkan submissions in flight. The thread
count and the guest's frame queue are unchanged.

## Where the time went

In a heavy scene, Simpleperf task-clock samples on the render thread put
27% in the Mali driver (8.5% starting passes and 5.6% issuing draws), 9.7%
in copies and 4.8% in comparisons. Checking decoded textures for writes took
3.3% and synchronising targets took 2.9%. Copies from frame replay alone took
4.6% and comparisons at bind and clear took 2.8%.

- Test page counts before scanning textures. A saturated count stays positive,
  so it can only cost an extra scan. Check for any held bytes before walking
  groups of render targets.
- Reuse a free texture of the requested shape across screen size changes.
  Allocate staging pixels only when uploading. The two optimised scripted
  runs below needed no uploads from memory in the measurement window.
- Reuse the planner's test for a repeated word. After synchronising any pending
  writes, the renderer can recognise ranges where VRAM still holds a fill. A
  matching word saves the copy and a load covered by a fill needs no scan.
  An overlapping write, including a GPU write-back, invalidates the range.

In that profile the plan thread spent 14.8% copying, 13.8% comparing and 5.8%
hashing. It needs an independent image of memory to look ahead. Remembering
fills there too took 6.01 and 5.73 ms per frame to number frames against
6.02 and 6.14 ms without it in two short pairs from a saved state. The render
thread's wait for plans did not fall consistently. Only the renderer remembers fills.

## Scripted play

Two pairs from boot in the order shown, fresh save directories, four seconds
of warm-up and 214 seconds measured. Both builds include milestone 8 through `9e94e3f`.
These runs precede the change to presentation. The gameplay windows end in
guest frames 6200 through 11800. Rates use the elapsed time in the app's
`LEDGER` lines. The slow quarter takes the windows with the lowest rates,
rounded down to whole windows. This differs slightly from sorting by guest
frame count in nominal one-second intervals. Times below are milliseconds
per guest frame in that quarter.

| Build | Guest frames/s overall | Render thread CPU | Replay CPU | Parse + draw + transfer, elapsed | Present + swap, elapsed |
| --- | ---: | ---: | ---: | ---: | ---: |
| Base 1 | 57.55 | 14.85 | 13.08 | 14.15 | 2.67 |
| Optimised 1 | 58.31 | 11.79 | 10.05 | 11.77 | 4.65 |
| Base 2 | 57.12 | 15.33 | 13.49 | 14.66 | 2.24 |
| Optimised 2 | 57.76 | 11.98 | 10.18 | 12.14 | 4.49 |

The render thread saved over 3 ms of CPU time per frame in both pairs. Much of the
elapsed time moved into waiting for the display. Across the full runs the median
from receiving a frame to showing it on the top panel rose by 1.6 and 1.5 ms.
The 95th percentile fell by 6.0 and 1.9 ms. These timings include repeated
pictures. In pair 1, the top screen had 6951 presents including 689 repeats before,
7596 including 1296 repeats after. Pair 2 had 6879 including 673 repeats before,
7399 including 1122 repeats after. A present can reload the same framebuffer without
changing a pixel. The repeat count uses the individual screen's change counter.

## Device load

In the second pair, sampling began around guest frame 10800. The four CPU cores
reported 1992 MHz and the GPU 800 MHz in both runs. The following percentages are
from differences in Linux scheduler counters, in units of one core. Reading the
threads in sequence took time, so the two samples span approximately 23 and 21
seconds. Individual threads are included in their process totals.

| CPU time | Base | Optimised |
| --- | ---: | ---: |
| Whole device, out of 400% | 364% | 351% |
| App | 153% | 142% |
| Render thread | 83% | 69% |
| Plan thread | 35% | 37% |
| Mali command backend | 20% | 21% |
| Guest process | 64% | 67% |
| SurfaceFlinger | 24% | 28% |
| Hardware composer process | 14% | 15% |

## Recorded play

Same device, panel size and recording from boot, four seconds of warm-up and
1160 seconds measured. The baseline is the earlier #331 run on this device.
The renderer-only build also deferred staging allocations. The per-screen
build (`f430952`) includes the clear offset fix and checks each screen
before presenting the pair. The last build differs only in the limit on
Vulkan submissions in flight, five instead of eight. Both slot counts in
the tables below use per-screen counters.
These windows end in guest frames 48900 through 61100.

| Play | Guest frames/s | Draws/frame | Render CPU, ms/frame | Replay CPU, ms/frame | Present + swap, ms/frame |
| --- | ---: | ---: | ---: | ---: | ---: |
| All, #331 | 55.67 | 72.49 | 14.06 | 12.42 | 2.78 |
| All, renderer only | 57.61 | 72.77 | 11.13 | 9.54 | 5.54 |
| All, 8 slots | 57.83 | 72.31 | 10.67 | 9.13 | 2.44 |
| All, 5 slots | 57.97 | 72.20 | 10.63 | 9.05 | 1.44 |
| Slow quarter, #331 | 50.77 | 104.95 | 16.64 | 14.98 | 1.47 |
| Slow quarter, renderer only | 53.91 | 104.30 | 13.22 | 11.66 | 4.26 |
| Slow quarter, 8 slots | 54.32 | 103.59 | 13.14 | 11.60 | 3.70 |
| Slow quarter, 5 slots | 54.27 | 102.23 | 13.00 | 11.39 | 1.59 |
| At least 100 draws/frame, #331 | 52.63 | 110.37 | 16.62 | 14.99 | 1.37 |
| At least 100 draws/frame, renderer only | 55.60 | 110.39 | 13.50 | 11.96 | 4.17 |
| At least 100 draws/frame, 8 slots | 55.56 | 111.03 | 13.54 | 11.99 | 3.97 |
| At least 100 draws/frame, 5 slots | 55.90 | 110.61 | 13.58 | 11.97 | 1.66 |

With at least 100 draws per guest frame the last build saved 3.04 ms of CPU
per frame at almost the same draw count as #331. From successive window
timestamps the intervals below 50 guest frames/s were 13 of 215, 5 of 207,
4 of 207 and 4 of 207 respectively. The lowest readings were 33.2, 27.6,
45.6 and 24.7. All four windows included a pause around frame 50660 but
covered different parts of it. In the last run the render thread spent 875
of 1015 ms waiting for frames. The same 100 guest frames, 50601 through
50700, took 22.64, 22.42, 22.63 and 22.53 ms per frame respectively.

Over the 122 complete 100-frame blocks starting at 48901 the guest reported the
following elapsed times. The game and its services run guest logic and handle
write faults. The capture compares tracked pages to find changes and copies the
changed records to the renderer. These stages are unchanged in this patch.
The averages for heap pages compared, write faults and record bytes per frame
agree in all four runs. Guest stage times include descheduling.

| Guest ms/frame | #331 | Renderer only | 8 slots | 5 slots |
| --- | ---: | ---: | ---: | ---: |
| Game and services | 6.05 | 5.69 | 5.75 | 5.60 |
| Capture comparison | 4.80 | 4.64 | 4.59 | 4.55 |
| Capture copy | 1.64 | 1.49 | 1.56 | 1.54 |
| Wait for pacing | 4.62 | 4.92 | 4.86 | 5.05 |
| Wait for a free frame slot | 0.86 | 0.62 | 0.54 | 0.52 |

Over 1160 seconds the last build avoided scanning 74.85 GB and copying 56.90 GB.
Receive-to-panel times start when the app gets the frame. They exclude the
guest's time to produce it and the wait in the frame queue. The earlier runs
include repeated pictures. Each column represents one run. Input-to-panel
latency was not measured.

| Full recording | #331 | Renderer only | 8 slots | 5 slots |
| --- | ---: | ---: | ---: | ---: |
| Top presents / repeats | 39292 / 5122 | 42963 / 8353 | 34766 / 0 | 34760 / 0 |
| Top intervals matching guest VBlanks | 69.91% | 61.74% | 92.56% | 92.94% |
| Top receive-to-panel median / p95, ms | 69.5 / 90.0 | 73.1 / 90.8 | 60.2 / 98.7 | 60.2 / 87.2 |
| Bottom receive-to-panel median / p95, ms | 70.4 / 90.4 | 75.2 / 91.7 | 61.5 / 99.2 | 61.6 / 87.9 |
| Missing top present timestamps | 12 | 39 | 289 | 177 |
| Audio underruns | 544 | 402 | 396 | 383 |

The change to presentation lowered median latency but raised the 95th
percentile. With eight submissions in flight, 239 of the 245 logged late
top pictures taking over 90 ms missed their queued refresh. The late log is
a limited sample. Reducing the limit to five brought the 95th percentile
below the original reading on both panels. The number of missing timestamps
remains higher than on #331.

## Present only a changed pair

The default presentation rule now uses the two per-screen counters. A new
framebuffer address or a write to either displayed buffer is enough to present
both screens. Every guest frame still runs, including reloads of an unchanged
framebuffer. The first pair on fresh surfaces is always presented.

Two further scripted runs on the RG DS, same settings and order as above.
The only difference between the builds was which counters the app used.
CPU and guest rate cover the gameplay windows. The other rows cover the full
214 seconds.

| Measure | Combined counter | Per-screen counters |
| --- | ---: | ---: |
| Guest frames/s | 58.17 | 58.66 |
| Render CPU, ms/guest frame | 11.54 | 11.14 |
| Present + swap elapsed, ms/guest frame | 4.52 | 2.15 |
| Presents on each screen | 7537 | 6349 |
| Repeats on each screen | 1239 | 0 |
| Top receive-to-panel median / p95, ms | 70.9 / 90.6 | 59.8 / 88.3 |
| Bottom receive-to-panel median / p95, ms | 74.0 / 91.6 | 60.9 / 88.4 |
| Audio underruns | 331 | 228 |

The populations differ. Previously the timing statistics included repeated
presents. Top intervals matching the guest's VBlank spacing rose from 65.40%
to 84.74%. Intervals of three or more refreshes rose from 165 to 510, with
8 and 96 missing present timestamps respectively. A repeated picture can split
a long interval without changing what is visible on the panel.

## Limit Vulkan submissions in flight

An offscreen frame no longer necessarily causes a swap. The render thread
can get further ahead of the display. Each Vulkan submission owns a slot
until its fence signals. A smaller ring bounds that lead, at the risk of
waiting for a free slot.

The RG DS runs alternated limits from the same saved state near guest frame
60800, with four seconds of warm-up and 50 seconds measured. The guest rate
covers windows ending in frames 61100 through 63900, at 103.8 draws per frame.
Top receive-to-panel latency uses all 50 seconds.

| Slots, in run order | Guest frames/s | Median, ms | p95, ms |
| --- | ---: | ---: | ---: |
| 8 | 58.70 | 68.5 | 91.5 |
| 6 | 58.74 | 64.5 | 84.1 |
| 8 | 58.82 | 67.2 | 96.9 |
| 6 | 58.02 | 70.4 | 99.2 |
| 5 | 58.65 | 67.4 | 84.6 |
| 8 | 58.60 | 68.9 | 94.5 |
| 5 | 58.65 | 67.0 | 88.3 |
| 8 | 58.78 | 69.1 | 99.0 |

Five slots lowered p95 in both pairs and in the full recording above. Six
did so in one pair. Another experiment called `glFlush` on an unchanged
frame with eight slots. Its p95 was 98.6 and 98.9 ms against 97.4 ms in
between with no extra flush. The app leaves those submissions to vkgl.

## Picture checks

Vulkan on llvmpipe at panel size, with the plan thread and the plan checker on.
From boot, a run to guest frame 12401 produced 12303 pairs of images once both
screens were loaded. All their checksums matched the milestone in guest memory
and on the two panel textures with eight slots and again with five. No
replay reported plan differences.

From a saved state, 356 pairs matched their respective baselines on both GLES
and Vulkan, at 1x, panel size and 2x. The checks cover memory and both textures.
Use `pica-replay` or `pica-replay-vk` in digest mode with
`PICA_REPLAY_DIGEST_SHOWN=1`, `PICA_REPLAY_AHEAD=1` and `PICA_REPLAY_PLAN_CHECK=1`.
Set `PICA_REPLAY_NATIVE` to 0, 1 or 2 respectively.

With synchronisation validation on at panel size, each Vulkan run produced
35420 instances of `Undefined-Value-ShaderOutputNotConsumed-DynamicRendering` (the unused shader
outputs accepted by `tests/vkgl/run.sh`), no other validation messages and no
plan differences.

A separate synthetic test on GLES and Vulkan starts a repeated word one byte
before a held colour buffer. Using the first word of the record to clear that
buffer gave a different colour from VRAM. The clear now uses the word at the
start of the buffer, including when a later record repeats part of the fill.
All 155194 memory records after the saved state and all 3870716 in the longer
host recording started on a word boundary.

A second check reads the panel textures directly. Reading guest memory too
would write the rendered image back to memory at 1x, affecting the next load.
The combined framebuffer counter advanced 6060 times in the long recording
and 176 times after the saved state with neither individual screen counter
advancing. In both recordings every texture checksum change had a corresponding
advance of that screen's counter.
