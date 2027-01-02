---
title: Wait for the renderer before the pad is read, not after the tick
kind: perf
scope: engine
status: host-proven
commits: [1880d741]
files: [src/vita/present_timing.h, src/vita/scene_app.h, src/vita/scene_app.cpp, src/vita/me_main.cpp, tests/unit/test_frame_probe.cpp]
games: [Mirror's Edge]
---
## Problem
At 30 pictures a second about 115 ms pass from the reading of the pad to the picture that shows it. The mean press waits
17 ms more for its tick.

## Cause
The game thread reads the pad, ticks, then waits for the render thread. In the middle frame of the Flight it waits 18 ms with a
pad sample that is already old. The rest of the way is fixed by the pictures in flight, see
[one picture less in the queue](perf-one-picture-less.md). Means of a console run of 17,671 frames, by the model below:

| Step | ms |
|---|---|
| tick | 14.9 |
| wait for the render thread | 16.9 |
| snapshot | 1.6 |
| skin, wait for the GPU, draw calls | 12.0 |
| GPU | 26.9 |
| the finished picture waits in the queue | 25.0 |
| to the next refresh | 16.6 |

## Change
With `pad_late.flag` a part of that wait comes before the pad is read. `PadRoom` keeps the shortest wait of the last frames. A
shorter one counts at once, a longer one by a 64th per frame. The game waits that long, less 4 ms and at most 25 ms. It does
not wait after a pause, a menu or a first picture, nor while a level arrives. Without the flag nothing changes.

## Why it is safe
The order inside the tick is the same. The time step is counted from the point before the wait, so it does not shake. The room of
the streaming ends at the same moment as before. A route or a replay gives the same input to the same tick.

The sound of a tick is mixed up to 25 ms later. The lowest queue of a recorded run was 3,077 samples, 64 ms.

## Proof
Unit case `frame_probe_pad_waits_only_as_long_as_the_frames_before_had_to_spare`. The loop itself is compiled for the
console and has never run there.

## Gain
A model of the loop is fed with the recorded work of three console runs, about 17,700 frames each. Without the change it
gives 71 and 73 late pictures where the console counted 72 and 70, and the 132 ms that the console measured to the end of the
display call, one refresh after the picture appears.

| Way | Read to picture, mean | Late pictures |
|---|---|---|
| as before | 114 ms | 71, 73, 103 |
| this change | 105.5 ms | 2, 3 and 5 more |
| wait for the whole draw job first | 79 ms | 1,500 to 1,970 more |

- Host: only the model.
- Vita: not measured.

## Limits and reuse
Heavy scenes have nothing to spare and win nothing. The start of a tick in the frame record is the moment after the pad is read,
so start to flip is the delay itself.
