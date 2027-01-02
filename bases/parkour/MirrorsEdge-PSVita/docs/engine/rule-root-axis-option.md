---
title: The death clip of the player stops moving her after two seconds
kind: rule
scope: game
status: host-proven
commits: [8af73e30]
files: [src/core/natives_anim.cpp]
games: [Mirror's Edge]
---
## Problem
`AnimNodeSlot.SetRootBoneAxisOption` did nothing. `TdPlayerPawn.TurnOffRootMotion` calls it for both of her bodies, two seconds after a
death clip begins or after a dead body lands.

## Cause
The native was an empty line of a table. The clip kept the root options that it had at its start.

## Change
The native writes the three axes into `RootBoneOption` of the clip that the slot plays, as `0x00cf32a0` does. Child 0 is the tree below the
slot and no clip of it, so nothing happens there.

## Why it is safe
Only that script function calls it. It writes three bytes of one clip.

## Proof
Bench case `root_axis_option` (`tools/pc_function_bench/cases_level.py`): the same bytes as the PC on 4,000 inputs, 4 of 4 branches. It was
red with the empty native. No game was played with it.

## Gain
| Case | Host | Vita |
| --- | --- | --- |
| Cost | not measured | not measured |

## Limits and reuse
Any slot of the game can use it. `AnimNodePlayCustomAnim` has a script function of the same name, which is not this native.
