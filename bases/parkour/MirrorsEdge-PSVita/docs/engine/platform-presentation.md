---
title: Show frames with three buffers and wait for the GPU, not for the display queue
kind: platform
scope: engine
status: vita-measured
commits: [b966172a, d5c30728, 388d371d]
files: [src/vita/render.cpp, src/vita/presentation_options.h, src/vita/present_timing.h, src/vita/scene_app.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Turning on vertical sync made every frame last two vblanks, even when the work took less than one.

## Cause
Waiting until the display queue is empty means waiting for the flip, and so for the next vblank, before the CPU starts
the next frame. In a second problem, one log line per presented frame was written inside this wait.

## Change
- Three display buffers in place of two (2 MiB more of video memory).
- `present_sync gpu`: before it reuses memory, the CPU waits for the end of the GPU work only. The display queue
  protects the buffer on screen by itself.
- The interval between flips is counted from the last real flip (`sceDisplayWaitSetFrameBufMulti`).
- Frame times are kept in memory and written later.

## Why it is safe
The display callback owns the buffer it shows; the GPU gets a sync object for that buffer, so it cannot draw in it.

## Proof
Unit and trace tests on the order of buffers and callbacks with a slow log. State rows on the console: 900 of 900.

## Gain
Alice L1, run att19, 2026-11-15.

| Scene | Host | Vita |
|---|---|---|
| Wall cycle, `queue` compared with `gpu`, pipeline on | not measured | 33.37 -> 17.98 ms median |
| Wait with one log line per frame (att18) | not measured | 7.86 ms, of which 2.30 ms for the GPU |

## Limits and reuse
Copy as is. [VITA_RENDER.md](../VITA_RENDER.md) still shows a table with a double buffer from before this change.
