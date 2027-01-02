---
title: A blow throws the player
kind: rule
scope: game
status: host-proven
commits: [94ae989c]
files: [src/core/animtree.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman's blow took 25 points and left the player where they stood, held in the stumble for a second. On the PC it
throws them 80 to 310 units and often turns them towards the others.

## Cause
The stumble (move 35, move 55 after a second swing) is carried by the root of a clip in the first-person slot. The masks
of the player's animation tree hide that slot from the blended root, so the clip moved nothing. The same fault had been
met for the back roll.

## Change
- `recover_slot_root` reads the step of the clip from its slot, for the stumble as for the back roll.
- The player who stumbles is moved in their own tick, before their mesh, with the step the mesh took one tick before
  (0x00efc460). So the first tick falls with the speed they had. Since then every move of the player has
  this order: [the body of a pawn](rule-pawn-body-before-next-actor.md).

## Why it is safe
- Only `TdPlayerPawn` in moves 35 and 55 is concerned. The training partner and the policemen are not.
- The steps come from the clip. Nothing was tuned.

## Proof
`me_flight_plaza_blow_throws_the_player`: two blows of the PC recordings, 30 Hz.

| Blow | Carried | Stumble | Largest difference with the PC |
|---|---|---|---|
| From behind, `StumbleFwd`, along a wall | 230 units | 29 ticks after the blow | 0.1 unit on 5 places |
| From the front, `GetHitStumbleBwdFar` | 309 units | 23 ticks after the blow | 0.02 unit on 5 places |

Without the change the player does not move.

## Limits and reuse
- Move 55 follows the same path but no recording has a second swing.
- Other moves of the player that ask for the root of a clip were not compared here: `TdMove_StepUp`, `TdMove_AirBarge`,
  `TdMove_MeleeAirAbove`, `TdMOVE_Disarm`.
- For another game: when a slot is masked, take its root before the blend.
