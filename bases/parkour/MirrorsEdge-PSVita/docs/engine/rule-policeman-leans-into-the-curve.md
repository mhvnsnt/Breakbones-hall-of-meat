---
title: A running policeman leans into the curve
kind: rule
scope: game
status: host-proven
commits: [866171a4]
files: [src/core/me_sp01.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman who turned while he ran leaned to the outside of the curve. It could be seen since his lean reaches the pose
(866171a4).

## Cause
`UpdateLeaning` was read with the wrong side of a comparison: the sign of `CurveSteepness` was inverted. The size was
right.

## Change
In `td_bot_update_leaning`, the sign is that of (`OldYaw` - `Yaw`) / dt, and +1 for zero. The reader of the value, the
lean node, already had the sign of the PC and is unchanged.

This changes the game: the boxes that stop bullets follow his bones, so they lean with him to the other side. His view
point changes only in cover, where it is the bone of his eye. Elsewhere it comes from his centre and does not move.

## Why it is safe
Only policemen call this function. A policeman who does not turn, or who stands, has a lean of zero as before.

## Proof
Three independent ones, 2026-12-24:
- the code: function 0x01236220 for the sign, 0x012100b0 for the node that reads it (`Aim.X` = -`CurveSteepness`);
- the PC function run alone against ours on the same 4,000 inputs (`tools/pc_function_bench` of `me/pc-function-bench`,
  case `update_leaning`): the sign was wrong before; after, no value is more than 1.8e-7 away;
- two recordings of the running PC game, `Office_AfterCS` stand and arm: 694 ticks hold a turn and a lean, and all 694
  have the new sign. For example `TdBotPawn_Assault_3` of stand, tick 244: turn 560, `CurveSteepness` 0.5465, `Aim.X`
  -0.5633.

The test `me_flight_policemen_turn_at_the_speed_of_their_template` counts the leans to the outside: 268 of
268 before, 0 after.

## Limits and reuse
The value can differ from the PC in its last bits, because ours rounds each step to a float. For a time, a run speed or a
`RotationSpeedForMaxLean` of 0, ours gives no lean and the PC divides; the game never has them. 866171a4 is the commit
that made the lean visible; the repair is the commit that adds this entry. Not checked on the console.
