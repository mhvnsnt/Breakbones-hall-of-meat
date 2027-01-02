---
title: The encoded sounds of a zone leave with it
kind: perf
scope: engine
status: host-proven
commits: [322b31e2]
files: [src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/core/audio_prefetch.cpp, src/core/audio_prefetch.h, src/core/me_sp01.cpp, src/core/me_sp01.h]
games: [Mirror's Edge]
---
## Problem
On the console the encoded sounds took 22.3 MB in the second zone of Flight and 40.4 MB in the sixth, of a heap of 250 MB.

## Cause
A wave was read at its first request and kept until the end of the chapter.

## Change
After levels have left, `AudioRuntime::release_waves` frees a wave when all of this is true:
- its package left and is neither loaded nor asked for again;
- no cue that was used and is still loaded names it;
- no voice plays it, in the game or in the mixer thread.
The mixer thread rests during this. Its output goes on from what is already mixed. A death frees nothing: the same
levels come back at once.

A package that was never loaded keeps its waves. The bank reads the start of the next zone early, and its levels are not
yet asked for when the old ones leave. A first version freed them and cost 33 more reads on the route.

## Why it is safe
Each play already asks for its waves first, so a freed wave is read again like at a first play. A voice holds its wave.

## Proof
- `me_flight_sounds_of_a_zone_leave_and_come_back`: from the office to the Avenue and back. Nothing of the office
  remains at the Avenue, the sounds of a loaded level stay, and they play again after the return without an error.
- Flight route from start to Plaza: 531 reads outside the plan before and after. No wave is freed and read again.

## Gain
| Flight route, most encoded sound held | Host | Vita |
|---|---|---|
| zone 6, when it leaves | 44.5 to 25.4 MB | not measured |
| zone 8 | 53.5 to 9.4 MB | not measured |

| Flight route, peak of the heap in the console model, with the collection of destroyed actors | Host | Vita |
|---|---|---|
| start to zone 2 | 221.2 to 213.2 MB | not measured |
| zone 6 to 7 | 254.0 to 202.5 MB | not measured |
| zone 7 to 8 | 265.9 to 201.3 MB | not measured |

The limit of the console is 250.6 MB. The pass takes 0.3 to 27 ms on the Mac host.

## Limits and reuse
A player who goes back pays the first read of a sound again, one read for each wave when it plays. On the test from the
Avenue back to the office these were 7 reads in the first second.
