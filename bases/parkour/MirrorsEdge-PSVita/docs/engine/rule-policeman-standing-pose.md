---
title: Policemen wait upright, not on guard like boxers
kind: rule
scope: game
status: host-proven
commits: [5bb5c256]
files: [src/core/animtree.cpp, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_me_training.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman who stopped to shoot or to wait stood with his fists up, his rifle 56 degrees beside the player.

## Cause
His tree has two waiting poses, `StandMeleeIdle` and `Stand`, under a `TdAnimNodeIdleAnimationSwitch`. The port had no
rule for this node, so it stayed on the first child.

## Change
The rule of the PC (0x0120e500, called by the tick 0x01213210): the first child when the class of the controller is
exactly `TdAi_Celeste` and she is in neither state `Taser` nor `Immobile`. The second child for everybody else.

## Why it is safe
- It is the only node of the policemen's tree that had a choice to make and no rule. All the others are named in
  `selector_kind_of`.
- It changes no decision. It moves the start of a bullet, the bone `RightHandIndex2`
  (`TdBotPawn.GetWeaponStartTraceLocation`), as on the PC. The share of hits stays the same (see the proof).

## Proof
Angle between the rifle and the player, for a policeman who stands still and sees the player, at the Plaza and in the
Office. One program reads the PC recordings and ours. On the PC the recorder refreshes the poses nobody looks at.

| Median (10 to 90 %) | PC, 2,060 rows | Before, 3,868 | After, 3,802 |
|---|---|---|---|
| Whole angle | 1.5 (1 to 7) | 54.2 (1 to 58) | 1.4 (1 to 7) |
| To the side | 0.6 (0 to 2) | -52.9 (-57 to 1) | 0.3 (0 to 1) |
| More than 30 degrees away | 0 % | 57 % | 0.2 % |

- `me_flight_policemen_do_not_stand_like_boxers`: 65 waiting ticks, all on `Stand`. Without the change, all 65 on guard.
- Hits on the player, eight seeds: Plaza 15 of 152 bullets (15 of 152 before), last lift 20 of 73 (20 of 71).
- 40 automatic routes of the chapter: 40 finished, no death.
- The training fight of the prologue, recorded on the PC: the partner waits on `Stand`. Three tests expected
  `StandMeleeIdle` and were corrected.

## Limits and reuse
- Celeste is in none of the recordings. Her side of the rule comes from the code only.
- For another UE3 game: list the node classes of a tree and compare them with the ones the port knows. An unknown one is
  silent and stays on its first child.
