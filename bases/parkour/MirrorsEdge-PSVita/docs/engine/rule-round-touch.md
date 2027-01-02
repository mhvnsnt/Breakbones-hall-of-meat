---
title: Two upright cylinders touch as circles, in the order of the move
kind: rule
scope: engine
status: host-proven
commits: [b31a3457, d40303f1, 60554466]
files: [src/core/actor_collision.cpp, src/core/actor_collision.h, src/core/kismet.cpp, src/core/me_parkour.cpp, tests/unit/test_actor_collision.cpp]
games: [Mirror's Edge]
---
## Problem
In the Office fight Faith died about half a second later than on the PC. The scripted order of the fifth guard ended at
13.2 to 13.8 s, on the PC at 12.6 to 12.8 s, and the other guards wait for it.

## Cause
We tested the touch of two cylinders with their boxes. A trigger of radius 256 on the stairs, which makes the guards walk,
answered at 323 units from its axis instead of 286. The guard slowed down too early, then missed the place that he should
pass at full speed.

On the PC `AActor::IsOverlapping` (0x00b93a80) asks `UCylinderComponent::PointCheck` (0x00d33260): the distance across
is compared with the sum of the radii, the height with the sum of the half heights, both strictly.

## Change
- `bodies_touch`: two cylinders touch as circles. Every other pair keeps `shapes_overlap`.
- It is used where a pawn begins or ends a touch, where an actor is placed, in the overlap test of the moves of the player
  and for touch events with `bForceOverlapping`.
- When one pawn begins several touches in one tick, they start in the order of its moves. `UWorld::MoveActor` (0x00c12050)
  gets its contacts sorted by time (0x00c10f70), touches them in that order (0x00c12e66), then ends the pairs that no
  longer overlap (0x00b96660). `touch_time` finds the place along the recorded moves.

- An actor and what it stands on, or is carried by, never touch: `AActor::IsOverlapping` (0x00b93a80) answers no for them before it looks at
  their shapes (60554466).

## Why it is safe
- Alice keeps the boxes and the old order.
- The sweep that blocks a pawn against a pawn was already round.
- Only triggers whose box corner a pawn crosses answer later. None is lost on Flight, see the proof.

## Proof
All numbers are eight seeds of the Office from its checkpoint, old boxes (`ME_BOX_TOUCH=1`) against this change, same
program. The PC column is eight recordings.

| | boxes | circles | PC |
|---|---|---|---|
| death, median | 16.75 s | 16.35 s | 16.15 s |
| death, range | 15.6 to 18.2 | 14.4 to 16.8 | 15.3 to 16.5 |
| end of the order of the fifth guard | 13.2 to 13.8 | 13.0 to 13.3 | 12.6 to 12.8 |
| first shots of the three guards that wait | 14.0 to 15.5 | 13.8 to 14.3 | 13.4 to 14.0 |

- The end of the order is still 0.2 to 0.5 s late. Three ticks of it are the order of the Kismet chains, repaired apart.
- Seed 1 dies at 14.4 s: two guards bump on the stairs and swap places. They leave the lift with a wrong heading, a fault
  of its own, open.
- Chase: the eight seeds end the same. Four have the same census to the last bit, four differ by a few units after tick 530.
- Lift: the eight seeds are the same.
- Flight, three seeds: reaches the Plaza with both. Every trigger that Faith touched is still touched. Latest ones, in ticks
  of 1/30 s: `Escape_St1_Spt` Trigger_14 +11, Trigger_13 +7, `Escape_R1_Spt` Trigger_1 +4 or 5, Trigger_13 +3 or 4,
  `Escape_St1_Spt` Trigger_22 +4, Trigger_18 +3, Trigger_24 +2 or 3; about twenty others +1 or +2.
- Faith never starts two triggers in one tick on Flight. Twice she starts two volumes in one tick; those keep our order.
- Unit case `actor_touch_of_two_cylinders_is_round_in_mirrors_edge`: a corner that touched with the boxes, and two triggers
  entered in one move, which start in the order of the move. 253 cases on touch, collision, spawn, volume and Kismet: one
  failure, the same without this change (a file of the interface is missing on the test machine).
- Cost per tick: not measurable. While both runs are in the same state the mean differs by -0.06 to +0.06 million instructions
  (0.3 ms at most, either way); the median tick of the Office goes from 1.97 to 1.94, of Flight from 1.46 to 1.48.

- New reference of the state hashes of Flight, because Faith leaves `Edge_SB01_Mus` Trigger_0 at tick 602, two bodies apart
  only as circles. That is the first difference on the three seeds, read as her `Touching` list, which is one entry shorter.
  With `ME_BOX_TOUCH=1` the three old hashes come back. Same 42 actions, no death, the checkpoints at the same ticks up to
  `Chase`, the Plaza 87 to 196 ticks earlier.

| Seed | before | circles | + upper body blend, from tick 1,760 | + breath, from tick 540 | + [turn of a clip](rule-clip-turns-policeman.md), from tick 6,744 |
|---|---|---|---|---|---|
| 1 | 328a6048da0b9a33 | 0aafaa16a9469e57 | e7d06e5ce1d7f198 | b23dc824bf569834 | e31439739d5324b2 |
| 2 | 64f1ce95362c5eaa | 940205114d875dd7 | 48d977e026760227 | b314ca8b6f0c89bc | 53b31e7cd4310bb3 |
| 3 | 2a94a5cf9c3ac4dc | 32890c001100c566 | 3f44b41c8a629ea3 | 7047f374fd826dbc | 5dec1758f5046c39 |

The breath changes no place, speed, move or count of the route. The blend moves the route of seeds 1 and 3 after `Chase`.

- Function bench, cases `touch_pickup` and `touch_cylinder` (0x00b93a80): the same answers as the PC on 4,000 inputs each, with the actors that
  stand on one another. That rule alone was not played against the build before it: not proven in a level.

## Limits and reuse
- Volumes still begin after the triggers of the same tick, and at the end of the moves of the tick. On the PC all are in one
  list.
- `ME_BOX_TOUCH=1` brings back the boxes and the old order, to compare.
- For another UE3 game: a trigger that answers in the corners of its square is this rule.
