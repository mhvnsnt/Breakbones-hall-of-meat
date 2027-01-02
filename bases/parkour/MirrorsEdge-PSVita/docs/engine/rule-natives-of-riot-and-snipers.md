---
title: Seven natives of the policemen that ours did not have
kind: rule
scope: game
status: host-proven
commits: [4b0d4bc9]
files: [src/core/me_sp01.cpp, src/core/me_ai.cpp, tools/pc_function_bench/cases_td.py]
games: [Mirror's Edge]
---
## Problem
The scripts of the riot squad, of the snipers and of the melee call natives that ours did not register.

## Cause
The first chapters do not use them.

## Change
| Function | PC | Rule |
|---|---|---|
| `TdAIController.IsMoving` | 0x011e7e70 | not when his walk is over and his move is a walk or a turn on the spot |
| `TdAI_Riot.IsWide` | 0x011eaf30 | the fourth or the fifth place of the wall of shields is taken |
| `TdAI_Riot.SetBestAnchor` | 0x011e8040 | the first man of a wide wall looks for a node with `FormationCollisionRadius` |
| `TdAIAnimationController.IsInMeleeState` | 0x0120cfa0 | `AnimationState` is 2 |
| `TdAIAnimationController.IsBusyMelee` | 0x0120d1d0 | the upper body plays `StandToMeleeStand` or `StandMeleeToStand` |
| `TdBotPawn.GetIgnoreMoveInput` | 0x01232fd0 | `bAIIgnoreMoveInput` |
| `TdAI_Sniper.CheckFireCondition` | 0x011eaf50 | once the aim has settled on something that explodes, he fires without the other tests |

`TdAI_Tutorial.SetBestAnchor` (0x011e80d0) does nothing on the PC and is registered as such.

## Why it is safe
Only the classes named above reach the new code. `Clients` can be shorter than five places here, the PC reads
without asking.

## Proof
`bench.py is_moving riot_is_wide in_melee_state ignores_move_input`: the same bit for bit, and none of them can run
on the engine before this change. `SetBestAnchor`, `IsBusyMelee` and `CheckFireCondition` follow the code of the PC
and have no case yet.

## Gain
A correction.

## Limits and reuse
Changes the game, not played yet. Riot policemen stand in Mall_Mall and Subway_FanP, snipers in the chapters 2, 6
and 9.
