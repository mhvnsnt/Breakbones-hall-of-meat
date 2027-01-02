---
title: A pawn on a bone, or without collision, is in the volume of its base
kind: rule
scope: engine
status: host-proven
commits: [14e8ae1d, 43e5c274]
files: [src/core/actor_collision.cpp, tools/pc_function_bench/cases_touches.py, tools/pc_function_bench/host_collision.cpp]
games: [Mirror's Edge]
---
## Problem
The physics volume of a pawn decides its gravity and tells volumes and guards that somebody came or left
(`TdBotPawn.PhysicsVolumeChange` keeps a guard moving). For a pawn that hangs on a bone, a guard in a helicopter, ours
looked at the volumes around it.

## Cause
`resolve_pawn_zone` had only the search among the touched volumes.

## Change
`pick_pawn_volume` starts as 0x00c11cb0 does. A pawn with a base and a bone of that base, or a pawn that collides with
neither the world nor actors, is in the volume of its base. Without a base it is in the plain volume of the level.

## Why it is safe
All other pawns keep the same search: the highest priority wins, and the first of equal ones.

## Proof
Bench cases `pawn_zone` and `pawn_zone_guard` (0x00c13c20 with 0x00c11cb0 inside): MEASURED,
function bench, 4,000 inputs each: 1,196 differ before the change (1,085 of them in the range of the game), now none.

## Gain
Host: a result equal to the PC. No time was measured.
Vita: not run.

## Limits and reuse
The volume of the head (`HeadVolume`) is not compared. Without collision with actors the PC asks the octree instead of
the list of touches; the case does not cover that search.
