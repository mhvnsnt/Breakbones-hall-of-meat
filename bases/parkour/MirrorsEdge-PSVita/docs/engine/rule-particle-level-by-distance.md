---
title: An effect far away takes the level of detail that its distances name
kind: rule
scope: engine
status: proposed
commits: [ff1ea1b39, 418f1020]
files: [tests/unit/test_particle_tape.cpp, src/core/particle_visual.cpp, src/core/particle_program.cpp, src/core/particle_life.cpp]
games: [Mirror's Edge]
---
## Problem
Our effects always ran their first level. The PC gives a far effect a level with fewer particles.

## Cause
The clock side chooses level 0, which is right for what it counts. The picture took the same number.

## Change
- `LODDistances` of the system has one distance for each level. The level is the last one whose distance is not over the distance
  from the eye to the origin of the effect.
- An emitter without a level of this number uses its first one, as on the PC.
- An effect with another `LODMethod` than the automatic one keeps the level that the script gave it.
- Out of sight the level stays, and is chosen again when the effect is seen.

## Why it is safe
Levels change what is born from then on. The particles that live keep their numbers.

## Proof
- In the recordings of the PC on three routes, 7,474 effects in sight have the level that this rule gives.
- `particle_level_of_detail_follows_the_distance`: the same distances, plus a fountain of 8 births a second near and 2 far.
- A particle keeps the life of the level of its birth. MEASURED in the recordings: `particle_plumes_rise_as_on_the_pc` has 1,907 samples of
  particles whose birth is recorded, 351 of them under another level by then. All lives lie in the range that our level of
  the birth gives, within 1 %. The case was red before, because it asked the level of the moment. It prints the heights and does not check them.

## Limits and reuse
The PC looks at the distance at an interval (`LODDistanceCheckTime`), ours each time it steps the effect.
