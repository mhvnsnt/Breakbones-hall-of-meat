---
title: Draw frame N on another thread while the game computes frame N+1
kind: perf
scope: engine
status: vita-measured
commits: [15c8b1a7, a2e924d2, 388d371d]
files: [src/vita/frame_pipeline.h, src/vita/frame_pipeline.cpp, src/vita/game_app.h, src/vita/me_main.cpp, src/vita/skin_ring.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Game tick, skinning, draw submission and the wait for the GPU ran one after the other on one core.

## Cause
The renderer read the live world, so it could not run at the same time as the script.

## Change
At the end of the tick, the game copies what the renderer needs (camera, poses, mover matrices, particles, lights,
interface) in a snapshot. A render thread skins and submits it while the game computes the next tick. Skinned vertices
have two buffers; the previous GPU frame is finished before its buffer is reused.

## Why it is safe
The render thread reads only the snapshot and immutable assets: no object pointer, no script. The game waits for the
render thread before it changes shared state (level change, restart, screenshots). The simulation does not read
anything from the renderer.

## Proof
900 of 900 raw state rows are identical with and without the pipeline, on the console (388d371d).

## Gain
Alice L1, paced route, 3 display buffers, `present_sync gpu`, run att19 of 2026-11-15.

| Scene | Host | Vita |
|---|---|---|
| Wall cycle, median / p99 | not measured | 24.41 / 46.54 -> 17.98 / 39.13 ms |
| Late presents (3 vblanks or more) of 600 | not measured | 56 -> 28 |

With 3 skinning lanes in place of 2: 18.04 / 42.56 ms, no better.

## Limits and reuse
Adds one frame of latency to the picture. The CPU cannot submit while the GPU still draws the previous frame, because
of the finish; fences were studied, not done. [FRAME_PIPELINE.md](../FRAME_PIPELINE.md) says in places that the console
result is outstanding and that the option is off: this is old text. `game_app.h` has `pipeline = true`, and Mirror's
Edge always uses the pipeline.
