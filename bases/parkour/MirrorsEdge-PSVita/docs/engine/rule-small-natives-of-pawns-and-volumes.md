---
title: Seven functions of the pawns and the volumes give the answers of the PC
kind: rule
scope: game
status: host-proven
commits: [ad55a0a6]
files: [src/core/me_player.cpp, src/core/me_sp01.cpp, src/core/me_parkour.cpp, src/core/me_ladder.cpp, src/core/me_ai.cpp, tools/pc_function_bench/cases_td.py]
games: [Mirror's Edge]
---
## Problem
The function bench found them. Each gave another answer than the PC function on the same inputs.

## Cause
Each was written from what its callers seemed to need, before the PC function was read whole.

## Change
| Function | PC | Ours before | Inputs that differed, of 4000 |
|---|---|---|---|
| `StopAllCustomAnimations` | 0x012b2370 | stopped the lower body too, and told no move. The PC calls `StopCustomAnim` for eight kinds of nine, so the move hears `OnAnimationStopped` | 3848 |
| `CanDropWeapon` | 0x012badd0 | always yes. The PC wants a box of 30 units beside the pawn free of the world, and `TossWeapon` leaves the weapon at his feet otherwise | 1994 |
| `GetMinCombatDistance` | 0x01236dc0 | the weapon's own value. The PC takes a temporary range first, and never goes past the preferred distance | 2739 |
| `SetCustomAnimsBlendOutTime` | 0x012b2200 | one kind. On the PC the face goes on into the canned kind, and that one into the canned upper body | 835 |
| `GetLadderLocation` | 0x012ab3b0 | the same sum in another order, 0.0002 units | 2192 |
| `IsPawnInArea` of a grenade area | 0x0124a0a0 | the height compared by a difference, not by its two bounds | 1 |
| `GetSprintAcceleration` | 0x012bd920 | `SpeedSprintEnergy` with a square root in single precision | 598 |

## Why it is safe
Each function keeps its callers and its arguments. The box of `CanDropWeapon` is the one the air barge already asks,
`me_box_meets_world`.

## Proof
`bench.py stop_all_animations can_drop_weapon min_combat_distance blend_out_time ladder_location grenade_area
sprint_acceleration`. All seven are the same as on the PC. Two of them with an accepted difference: the box of
`CanDropWeapon` up to 0.001 units, because `rot_axes` multiplies in another order than 0x004a0d70, and one step of
0.1 in the acceleration, which the PC rounds to tenths.

## Gain
A correction.

## Limits and reuse
Changes the game, not played yet. A policeman with a temporary range, or one whose weapon prefers less than its own
least range, now steps back at another distance.
