---
title: A touch tells the one who moves first, and the event of the level comes before the script
kind: rule
scope: engine
status: host-proven
commits: [8804d750]
files: [src/core/actor_collision.cpp, tools/pc_function_bench/cases_touches.py, tools/pc_function_bench/host_collision.cpp]
games: [Mirror's Edge]
---
## Problem
Two actors that begin to touch each run a script (`Touch`) and may each fire an event of the level (`SeqEvent_Touch`).
Ours ran the script of the volume first and fired the event of the level last. A volume that kills had already killed
the visitor, and the event refuses a dead visitor: it never fired. A pawn in a volume heard nothing at all.

## Cause
The order came from an older game. `volume_begin` told the volume only.

## Change
For Mirror's Edge `begin_pair` and `end_pair` follow the PC:
- 0x00b967e0 with 0x00b966c0: for the mover, then for the other: event of the level, entry in `Touching`, script
  `Touch`. A script that ends the pair stops there: the other hears nothing.
- 0x00b93f10: script `UnTouch` of the mover, event of the level of both, script of the other.
- Both scripts get the same normal. `PostTouch` comes only from the list of late touches, no longer from here as well.

## Why it is safe
Which pairs begin and end did not change. The other games keep their order.

## Proof
Bench cases `touch_pair`, `touch_pair_volume`, `touch_left`, `touch_left_volume`: MEASURED, function bench, 64 inputs each. Before the
change 64, 56, 64 and 64 differ from the PC, now none.

## Gain
Host: a result equal to the PC. One more script call for each volume that a pawn enters or leaves. No time was measured.
Vita: not run.

## Limits and reuse
On the PC the partner is still in the list `Touching` while the script `UnTouch` runs. Ours takes it off both lists
first, so that a script that ends the pair again finds nothing. How many volumes of the game kill and also carry an
event was not counted.
