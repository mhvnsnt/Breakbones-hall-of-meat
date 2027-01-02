---
title: Give opaque materials a shader without discard
kind: perf
scope: engine
status: vita-measured
commits: [88c86270, a497e7f0]
files: [src/vita/render.cpp, src/vita/game_app.h]
games: [Alice, Mirror's Edge]
---
## Problem
The GPU shaded walls that are hidden behind other walls.

## Cause
The SGX543 finds the visible surface of each pixel before it shades, but only for shaders that cannot change
visibility. One shader served all materials and contained `discard` for foliage, so nothing could be removed.

## Change
Two sets of fragment programs. Opaque materials use the one without `discard`. The scene is drawn in three passes:
opaque, masked, blended. At start the renderer inspects each opaque program and refuses one that contains `discard`.

## Why it is safe
A material goes in the masked pass if its flags say so. Depth test and depth writes are the same. Blended materials
keep their order from back to front.

## Proof
Host renders are identical byte for byte, and 900 of 900 state rows on the console (`docs/OPAQUE_HSR.md`).

## Gain
Alice, console kits of 2026-11-16, medians until the fragment work is done.

| Scene | Host | Vita |
|---|---|---|
| W1, view 0 | not measured | 67.08 -> 38.49 ms |
| W1, view 1 | not measured | 29.89 -> 17.09 ms |
| L1 | not measured | 29.69 -> 16.66 ms |
| L1 in game, submit to done | not measured | 30.69 -> 20.71 ms |

The wall cycle of L1 did not move (18.16 -> 18.13 ms): the CPU was then the limit.

## Limits and reuse
Applies to every tile-based GPU. Never write depth from a shader or use `discard` for a fade in the opaque set. The
header of [OPAQUE_HSR.md](../OPAQUE_HSR.md) says the option is off by default; the end of the same document and
`game_app.h` (`hsr_opaque = true`) say it is on.
