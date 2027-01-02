---
title: Keep the touch index when the private linker of an arrived level goes
kind: perf
scope: engine
status: vita-measured
commits: [59bf1b9b, 8ecd5557]
files: [src/core/linker.h, src/core/linker.cpp, src/core/actor_collision.h, src/core/actor_collision.cpp, src/vita/me_main.cpp, tests/unit/test_actor_collision.cpp]
games: [Mirror's Edge]
---
## Problem
In the frame after each of the seven levels that arrive after the Office, collision took 21 to 28 ms more than in the
frames around it (trial 8, three runs). A level of 281 records cost as much as one of 11,000.

## Cause
A level is prepared in a linker of its own. When the level goes live that linker is destroyed, and each destroyed linker
raised `linker_generation()`. The collision code reads that counter as "memory was freed, trust no address". So it
bound 53 to 70 classes again, built the touch index of every actor and made the actor lists of the traces.

## Change
`object_generation()` counts only what frees objects: a package that leaves, and a linker that is destroyed with objects
of its own. A linker that has given its objects away does not count. A package that is linked again adds objects and frees none, so it does not
count either. The collision code follows this counter. The others still follow `linker_generation()`.
ME_ARRIVAL_INDEX_SLOW on the host or arrival_index_slow.flag counts as before.

## Why it is safe
An arrival that is cancelled still owns its objects, and counts. No address of the live world goes with an empty linker.
Actors that come with the level are a change of the actor list, which the index follows anyway.

## Proof
Every actor is the same as in the program without this branch, seeds 1 to 3 from Start to Plaza, two routes with deaths and
the Office window at the console's speed, seeds 1 to 3. ME_CHECK_LEVEL_INDEX binds each kept class again and builds the
whole index after each change: 1,692 changes, 6.8 million actors, 0 differences. With the switches on, the frames cost what the former program costs.
The test touch_broadphase_stays_when_an_empty_linker_goes counts the builds for an empty linker, a linker with objects and
the switch.

## Gain
Host, MEASURED, Office window at the streaming speed of the console (ME_STREAM_CONSOLE), seed 1, collision above the ticks
around it, million instructions: 4.00, 3.55, 3.58, 3.98, 4.57, 4.63, 5.29 to 1.06, 0, 0.13, 0, 0, 0, 0,
both steps on. The console order of the streaming on me/trial-12 gives 3.35 to 5.36 before and 0 to 1.07 after.
Identical runs differ by 0.01 to 0.04 in the mean of a zone.

COMPUTED at 5.4 ms per million: 15 to 29 ms less in each of the seven frames.

### Vita, trial 12
MEASURED, trial 12, run 2, 24 December, 2,700 ticks from the checkpoint `Office_AfterCS`, three launches with `arrival_index_slow.flag` and `departure_index_slow.flag` and
three without. The spread is the largest difference between launches of the same arm. A change under twice the spread is
"not proven". The two changes were measured together: this one and [the departures](perf-touch-index-departure.md).
"Held at 30" is the share of play time in seconds with 29 pictures or more.

| Figure | Before | Change | Spread |
| --- | --- | --- | --- |
| Frames 1680 to 2000 (levels leave and arrive), collision, total | 932 ms | -277 ms | 5 ms |
| The same frames, tick, total | 5,550 ms | -287 ms | 40 ms |
| The same frames, time on screen, total | 11,109 ms | -162 ms | 33 ms |
| Longest picture of these frames | 110 to 116 ms | 97 to 98 ms | 6 ms |
| Whole window, collision, own time, p90 | 8.92 ms | -0.28 ms | 0.06 ms |
| Whole window, tick, p90 | 30.58 ms | -0.14 ms, not proven | 0.16 ms |
| Whole window, picture interval, p90 | 35.80 ms | -0.06 ms, not proven | 0.13 ms |
| Worst second | 22.4 to 22.8 FPS | 23.5 to 23.6 FPS | 0.4 FPS |
| Held at 30 | 94.0 to 94.8 % | 95.7 to 95.9 % | 0.8 %, not proven |

## Limits and reuse
Other caches still drop their contents at each arrival because of `linker_generation()`. MEASURED together in most
publication ticks: 0.09 to 0.23 million, of which the Kismet fields up to 0.10.
