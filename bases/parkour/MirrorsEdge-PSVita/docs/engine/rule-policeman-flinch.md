---
title: A policeman who is shot flinches
kind: rule
scope: game
status: host-proven
commits: [a1029cda, 34d819be, 80af449c]
files: [src/core/me_sp01.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman who was shot and lived did not move at all.

## Cause
`TdBotPawn.UpdateHitReaction` only lowered two values that nothing raised, and never wrote to the animation nodes.
The hit never started either: the script `PlayPhysicsBodyImpact` stops when `Mesh3p` has no physics instance.

## Change
- `UpdateHitReaction` as `0x01236510`: 0.08 s towards the side of the hit, then 0.6 s back. A hit below his middle bends
  him the other way.
- The body of a policeman gets a physics instance without bodies. Four calls that the scripts make on it when he dies do
  nothing: `me_ragdoll.cpp` moves the dead.

- 80af449c wrote `UpdateHitReaction` on another branch, with its bench case. The products of the axes are in the order of 0x004a0d70.
  The end uses the ease of 0x01171b10 as it is: its second half takes the power of a negative number.

## Why it is safe
Without a shot nothing is written. The second node ends with an aim that is not a number, as on the PC. Nothing draws it:
in `AT_Cop` that node (`HitReaction2`) does not read its `Aim`.

## Proof
- Function bench, case `hit_reaction`: the same bits as the PC function on 4,000 inputs, 10 branches of 10, with our table
  of sines on both sides. The case differed on almost every input before the change.
- `me_sp01_bot_flinches_from_a_shot`: a bullet moves the aim to 0.218, a blow with the hand does not. Five cases with a
  hit or a dead policeman still pass.

## Gain
| Case | Host | Vita |
| --- | --- | --- |
| Cost per policeman and tick | not measured | not measured |

## Limits and reuse
- The place and the look of the flinch were not compared with a film of the PC.
- A hit now draws one random number more, as on the PC, so a fight after a hit goes another way than before.
