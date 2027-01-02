---
title: The red help and the smoke of a shot go with a thing that moves
kind: rule
scope: engine
status: host-proven
commits: [ec369d3c]
files: [src/core/me_runner_vision.cpp, src/core/particle_life.cpp, tools/pc_function_bench/cases_contact.py, tools/pc_function_bench/host_follow.cpp]
games: [Mirror's Edge]
---
## Problem
Two things stayed where a moving object was at the start:
- the place from which the red help of the runner measures how near she is;
- the smoke and dust of a shot on a man, a lift, a door or a car, which hung in the air behind it.

## Cause
Three functions of the PC were missing. `AKActor::TickSpecial` (0x00ea0c10) and `ASkeletalMeshActor::TickSpecial` (0x00d255d0) write
the place of the actor in its help. `UEmitterPool::TickSpecial` (0x00b542b0) moves each effect that was given a base. The
script of the weapon gives one: `TdWeapon.SpawnImpactEffects` passes the actor that the shot hit.

## Change
- `runner_vision_follow` copies the place, for these two classes and those made from them, once a tick.
- `pool_follow_bases` writes the place and the turn of each effect before the particles run, and lets it go when its base is deleted.

## Why it is safe
- The help costs one copy for each such object with a help in the level. The pool costs nothing without an effect on a base.
- The script takes an effect out of the list when it ends, and gives no base for a thing that cannot move.

## Proof
Bench cases `help_of_a_crate`, `help_of_a_person`, `help_of_a_lift` and `smoke_follows`: the same bit for bit. Not played.

The tick of an InterpActor (`0x00e3c010`) also tells a controller that its mover has stopped. No map of the game has a
LiftCenter and no script outside the engine names WaitForMover, so ours leaves that half out.

## Limits and reuse
The pool of the PC also gives spare meshes and materials back. Ours keeps none.
