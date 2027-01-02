---
title: The turn of a clip turns the policeman who plays it
kind: rule
scope: engine
status: host-proven
commits: [18a0eecb]
files: [src/core/animtree.cpp, src/core/pose_plan.cpp, src/core/pose_plan.h, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
Two of the three guards who come out of the lift of the Office kept the heading of the lift. On the PC the clip turns one
by 41 degrees and the other by 45. In three seeds of eight they left with that wrong heading, bumped on the stairs and swapped
places, and Faith died up to two seconds too early.

## Cause
We took the movement of the root of a clip for a policeman, never its turn. On the PC (`RootRotationOption` of the
sequence node, 0x00d03200 and 0x00d03f27) each axis is kept, discarded or given away. In the last two cases the root keeps the
rotation of the first frame. With `RMRM_RotateActor` the skeleton tick (0x00d23c5d) gives the turn to the owner of the mesh.

## Change
- A clip of a policeman whose rotation is given away reports its yaw since the last tick beside its movement. Both are
  weighted alike when clips blend, in the planned pose and in the direct one.
- `turn_with_clip` adds that yaw to `Rotation`, and writes the result in `DesiredRotation` and in the yaw of the
  controller. The controller gets it in `DesiredRotation` too with `bForceDesiredRotation`.
- The root of the pose keeps its first rotation when all three axes are discarded or given away. Before, that was done only
  together with an option of the movement.
- The pose of a policeman in that mode is planned with its root in the tick, also when his movement is ignored.

## Why it is safe
- Only policemen took the new path here. Faith followed later, with [her own entry](rule-clip-turns-its-owner.md). Alice never
  reaches it.
- The three axes are read as one: the scripts set them alike.
- Chase and the lift of the chapter have the same census to the last bit before and after, three seeds each.

## Proof
Eight seeds of the Office from its checkpoint, still player, before and after, against eight recordings of the PC. The
yaw is compared every 0.2 s while the clip plays, in seven of them.

| | before | after | PC |
|---|---|---|---|
| mean error of the yaw, first guard | 23.5 degrees | 2.2 | |
| mean error of the yaw, second guard | 13.1 to 16.4 | 2.1 to 4.4 | |
| mean distance to his place on the PC, first guard | 17 units | 10 | |
| same, second guard | 24 | 4 | |
| same, fifth guard, worst seed | 213 | 43 | |
| death, median | 16.6 s | 16.1 s | 16.2 s |
| death, range | 14.3 to 16.7 | 15.8 to 17.1 | 15.3 to 16.5 |

- `me_flight_policemen_turn_with_the_clip_that_brings_them_out` compares the first and last heading of both clips with
  the PC.
- Whole Flight with the state hash: the first difference is tick 6,744 to 6,749 on the three seeds, `AimingRotation` of a
  policeman of the Office. Same 42 actions, no death, the same ticks at every checkpoint up to `Chase`.
- Cost: not measurable in instructions per tick, Office, Chase and Flight.

## Limits and reuse
- What is left of the yaw error is time: our order comes two or three ticks late, the chains of Kismet, repaired apart.
- One seed of eight still dies at 17.1 s, 0.6 s after the latest of the PC.
- A clip that turns about another axis than the vertical turns nobody.
