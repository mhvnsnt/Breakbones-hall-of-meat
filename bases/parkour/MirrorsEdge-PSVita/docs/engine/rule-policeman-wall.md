---
title: A policeman who walks into a wall tells his controller
kind: rule
scope: game
status: host-proven
commits: [58df5003]
files: [src/core/movement.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman who backed away from her and met a wall kept pushing against it until his order timed out. On the PC he
gives up at once and chooses another place.

## Cause
In the walking physics ours sent `HitWall` to the pawn for every contact, as for the player. The PC (0x00efe520) asks the
controller first, unless the pawn has `bDirectHitWall`, which only the player has. The falling physics had it right.

## Change
`walk_into_wall`, for a pawn with a controller and without `bDirectHitWall`:
- nothing when he is not pushed (acceleration 0);
- nothing when the contact is glancing: the wall and the way to `Destination` (0x00fa4440), both flattened, with a dot
  product over `MinHitWall`, -0.5 for a policeman;
- else `Controller.NotifyHitWall`. When its script answers yes, that is all. `TdAIController` does so when he backs up;
- else he goes down by `MaxStepHeight`, and `HitWall` is sent with the flattened normal.

The question to the controller and the way he wants are now shared with `fall_wall`, whose rule is unchanged.
This changes the game, and it was not played yet.

## Why it is safe
The player keeps `bDirectHitWall`. A pawn without a controller gets the plain event as before.

## Proof
The function of the PC alone against ours (`tools/pc_function_bench` of `me/guard-moves-bench`, case `hit_wall`):
4,000 inputs, the two events and the place. Before, 2,994 differed: `NotifyHitWall` was missing on 1,320 and `HitWall`
sent too often on 2,312. After, same, bit for bit.

## Limits and reuse
Bench only: no whole level, no console. The move down was compared in an empty world. Two parts of the PC are left out
because every policeman has them switched off: the try as a crouched pawn (`bCanCrouch`) and `AdjustFromWall`
(`bAdjustFromWalls`). Cost: one script event per frontal contact; not measured.
