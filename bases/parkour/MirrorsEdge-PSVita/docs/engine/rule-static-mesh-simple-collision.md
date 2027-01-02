---
title: Static meshes use their simple collision unless the package says no
kind: rule
scope: engine
status: host-proven
commits: [c7d582a7, 35cd84cd, ae5212a1]
files: [src/core/collision.cpp, src/core/level_collision.cpp, src/core/natives_engine.cpp, src/core/me_title.cpp, tools/me_cook_collision.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
With the wrong choice of shape, a player is stopped by details that the original ignores, or goes through others.

## Cause
A static mesh has two collisions: triangles (kDOP tree) and simple shapes (`BodySetup`). Two flags choose between them.
They are written in the package only when they differ from the default, and **the default is true**.

## Change
- `UseSimpleLineCollision` for rays, `UseSimpleBoxCollision` for sweeps with a size. No tag means true.
- True and no `BodySetup`: the query hits nothing. It does not fall back to the triangles.
- False: the triangles are used.
- `Actor.FastTrace` of the scripts follows the rule in Mirror's Edge. It asks with 0x2286 (0x00eefe70): no bit forces
  the triangles, unless the trace is one of a bullet (0x20000). Before, both shapes answered.

For Mirror's Edge the cooked files of the chapters do not hold the choice: the reader takes the default, true, for every
mesh. The file of the title map holds it (`MeTitle::cook_collision`), because its floor turns `UseSimpleBoxCollision` off
and has no simple shape. The two tags were not read from PC packages before, and the triangles of a marked PC file were
taken with the wrong winding when back faces are ignored: both are corrected. Alice keeps the older behaviour, both shapes together
(see [the rejected source](rejected-cooked-flags-collision.md)).

## Why it is safe
The choice depends on the type of query, so both shapes stay in the file.

## Proof
Alice, recompiled Xbox code: sub_82740C68 (defaults), sub_82745730 (line), sub_82746078 (point). Mirror's Edge, PC
executable: 0x00be3dda (defaults), 0x00dbaf6d (choice by size), 0x00dbafae (no hit without `BodySetup`).

`FastTrace`: at the foot of the stairs `S_H286_Stairs_L4u` of the Plaza the simple shape gives the floor at z 432.00, the
triangles 434.00, and the policeman's test ends at 432.61. With both he found ground there; the PC finds a drop and
freezes him. `me_flight_plaza_policemen_start_and_stop_as_on_the_pc` checks the place where he stays,
(5735.07, 63527.63). Closest approach of this policeman to the player, five seeds: PC 6283, before 119 to 700, after
6280.

Title map: MEASURED on the PC, the player falls from z 420.796 at tick 5 and stands at (-79.898, -467.835, 96.617) before
tick 25. Before, ours fell without end (z -34360 after 300 ticks). Now she lands at tick 20 at (-79.898, -467.835, 96.617).
`test_the_player_of_the_title_stands_on_its_floor` keeps it. Not seen on the console.

## Limits and reuse
Meshes that stop a body and turn the simple box off are ignored by the files of the chapters. COUNTED with
`AMR_COLLISION_CENSUS`: 0 of 2411 placements in the training; 1 of 4418 in the prologue, on an actor that does not
collide. The chapters 2 to 9 are not counted.

`Actor.Trace` and the sight tests of the policemen still ask for both shapes: not compared with the PC yet.

Same rule found in two games three years apart, so expect it everywhere. Queries that force complex collision are not
complete. Detail: [COOKED_COLLISION_FLAGS.md](../COOKED_COLLISION_FLAGS.md).
