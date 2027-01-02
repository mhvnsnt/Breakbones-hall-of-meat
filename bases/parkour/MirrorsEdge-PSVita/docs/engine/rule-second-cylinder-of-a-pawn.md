---
title: The second cylinder of a pawn stops other pawns
kind: rule
scope: game
status: host-proven
commits: [7e879ca7]
files: [src/core/actor_collision.cpp, tests/unit/test_actor_collision.cpp]
games: [Mirror's Edge]
---
## Problem
Faith could walk up to 60 units from the middle of a policeman. On the PC she stops at 75.

## Cause
A `TdPawn` has two cylinders: the `CollisionCylinder` he moves with (radius 30, height 90) and the
`ActorCylinderComponent` (45, 90). Ours only knew the first. On the PC the second one is in the octree as well, and
`ShouldTrace` of the pawn says who meets it:

| Function | Whose sweep meets the second cylinder |
| --- | --- |
| `ATdPawn::ShouldTrace` 0x012c3800 | a `TdPawn` |
| `ATdBotPawn::ShouldTrace` 0x012c3e00 | a `TdPlayerPawn` |

So Faith and a policeman stop at 30 + 45, and two policemen at 30 + 30. `BlockZeroExtent` is off, so no bullet and no
line of sight meets it.

In the defaults of the pawn classes `CollideActors`, `BlockActors` and `BlockNonZeroExtent` are on. `PursuitCop` has a
radius of 70. `TdBotPawn_JKSniper` and `TdBotPawnNoPhysics` have all flags off. Only two scripts change them,
`TdBotPawn.FullBodyRagdoll` (off) and `RemoveRagDoll` (on).

## Change
`second_cylinder` gives this body when the rule above holds and the flags of the component allow it. The move of a pawn,
the traces of the scripts and the walk test it after the first one and keep the earlier hit. The quick test that leaves
out a far pawn uses the larger of the two cylinders.

Cost, COMPUTED: one more cylinder for each guard within reach of a sweep of Faith, and one more (hers) for a sweep of a guard
near her. None for a guard against a guard, none for a ray. Every pawn of the list costs three more loads and two
comparisons in the quick test.

## Why it is safe
The flags are read at each sweep, so a dead guard has no second cylinder. A sweep that starts inside one can always leave.

## Proof
`actor_sweep_meets_the_second_cylinder_of_a_pawn`: contact at 75, 75 and 60, a miss at 76 to the side, no hit of the
second cylinder by a ray, by another actor and without its flag. Before the change the first contact was at 60.

MEASURED on the PC (reports/needs-copy/pc-free-list.md, 24 Dec 13:50, needs commit 225f78b, tapes `push` and `cover3`):
Faith stops at 75.02 units from a policeman who stands still at her height, and at 74.99 to 75.00 while she pushes for 40 ticks against one who stands 12
lower. The test expects these values. Two policemen come as near as 60 in twelve recordings. Not played yet.

In the squad of `Chase_SolarPanels` a guard ran past Faith within 78 units before. He now takes another way around her, so
the men stand in other places. Two tests relied on where they stood:
`me_flight_policemen_do_not_stand_like_boxers` had 32 rows of standing men with its seed, and over six seeds 3 to 107 before
the change too. It now names a seed with about 100. `me_flight_policemen_aim_with_their_chest` met a man who had just turned
on the spot. The spring of his chest lifted the rifle by 15.7 degrees, and by 0.3 with the spring off. That spring gives
the numbers of the PC in the function bench (`UTdSkelControlLazySpring::TickSkelControl`, a policeman). The test now leaves
out a man whose spring bends his chest by more than one degree, 25 rows in six seeds, and its limit for the others went from
4.5 to 3.5 degrees.

Three older tests swept a box of Faith at a policeman and expected the 30 wide cylinder: `me_training_sp00_combat_from_checkpoint`,
its 60 Hz form and `me_sp01_patrol_disarm_fire_and_drop`. They now expect the second one first, by the function above and
the 75 units measured on the PC, and the 30 wide one when its flag is off.

## Limits and reuse
Touches and the check of a place before a teleport still use the first cylinder alone. When both cylinders are hit at the
same time, as from above, ours names the first one. The order of the PC was not read.
