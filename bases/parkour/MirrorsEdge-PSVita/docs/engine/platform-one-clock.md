---
title: Every moment in the engine comes from one clock
kind: platform
scope: engine
status: host-proven
commits: [9f2425cb, 43c6f91f]
files: [src/core/engine_clock.h, src/core/activation_timing.h, src/core/streaming.cpp, src/vita/scene_app.cpp, tests/test_one_clock.py]
games: [Mirror's Edge]
---
## Problem
On the Vita the [preparation of the next levels in the room of a frame](perf-elastic-preparation.md) never saw any room. The
levels of `Escape_R1` were shown 24.6 s after the game asked for them, 10.8 s with the rule before.

## Cause
The display loop gave the end of the frame in the time of the process. The streaming compared it with
`std::chrono::steady_clock`. In our SDK that clock calls `gettimeofday`: it is the date, about 1.8e15 microseconds. The
end of the frame had always passed. Both were plain 64-bit numbers, so the compiler had nothing to say, and the host model
has its own single clock.

## Change
`engine_clock_us()` is the only function that gives a moment as a plain number. On the Vita it is the time of the process,
which the renderer already used everywhere. `activation_clock()`, the workers and the `now_us()` of the Vita programs all
call it. Moments that keep the type of `std::chrono` stay as they are: the compiler refuses to mix those.

## Why it is safe
All other uses subtract two readings of the same clock, and both clocks count microseconds.
With the old streaming budget, the default, no moment of the display loop reaches the streaming, so nothing changes there.

## Proof
`tests/test_one_clock.py` refuses a second clock in `src`. It names six files on the code before this change.

Code that only the console runs: the include of `psp2/kernel/processmgr.h`, and `sceKernelGetProcessTimeWide` in
`engine_clock_us`, where the host reads `steady_clock`. Both ran in all of trial 12 (30 launches, the whole Flight twice).

## Gain
| Part | Host | Vita |
| --- | --- | --- |
| Room of a frame seen by the streaming | does not apply | not measured |

## Limits and reuse
The nanoseconds of the two profilers and the time of a camera probe keep their own source. None is compared with a
deadline.
