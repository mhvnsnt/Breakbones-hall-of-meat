---
title: The cars of the traffic get the body that Kismet gives them
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [66070263, 06c3b0ac, 2f8c79a4]
files: [src/core/natives_engine.cpp, src/core/world.cpp, src/core/world.h, src/core/scene_binding.cpp, src/core/scene_binding.h, src/vita/render.cpp, src/vita/render.h, src/vita/level_resident.cpp, src/vita/me_sp01_vita.cpp, src/core/me_mesh_bodies.h, tools/me_sp01_cook.cpp, tools/me_sp01_play.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
The same few cars drove round and round below the roofs. On the PC a car comes back as a taxi, a van, a sedan or an SUV.

## Cause
At the end of each round Kismet runs a `SeqAct_RandomSwitch` with a `SeqAct_SetStaticMesh` behind each way. Two things stopped it:
- Our `SetStaticMesh` refused every actor with `bNoDelete`, and that is every `InterpActor`. The PC (0x00be5380) refuses only `bStatic`.
- Nothing told the picture. A scene held the mesh that the car was placed with, and no other.

## Change
- `SetStaticMesh` follows the PC in this game. The world keeps a short list of the actors that wear another mesh than their own.
- The scene cook adds each mesh that a `SeqAct_SetStaticMesh` can give, once for each level: one shared copy, whatever the number
  of cars. Its binding has `*` for the actor and the path of the mesh for the component. Its light is that of the first car.
- The live scene has one state for each binding, then one for each car that wears a shared copy. The renderer draws a copy once
  for each of its wearers, and skips the ones out of view by their box. A placed car that wears another mesh is hidden itself.
- The change to the second zone of the Edge asked for exactly 80 states. It now counts the placed actors, without the copies.

## Why it is safe
A scene without copies takes the same way as before, state for state. A mesh that the scene does not hold leaves the car as it was drawn.
New scenes need this program: an older one refuses the change of zone of the Edge, because it counts the copies as actors.

## Proof
Unit cases with the retail Edge on the host:

| Case | Checks |
| --- | --- |
| `mesh_changes_of_kismet_reach_the_picture` | 900 frames of traffic. In each one, every car is drawn with the mesh that its component holds, at its own place within .1 unit, once |
| `scenes_hold_the_bodies_that_kismet_gives` | the cooked scenes of both zones hold every mesh that Kismet names, with the triangles of the package, a box, and light |
| `mover_bindings_follow_actors_and_packages` | the kept states equal a new search by path |

MEASURED in the first one: 63 cars, 5 copies, 75 changes on 48 cars, no wrong frame. All 63 are placed as 34 taxis, 23 hatchbacks, 5 vans
and a bus. After 900 frames there are 17 taxis, 15 hatchbacks, 11 vans, 11 SUVs and 9 sedans.

RED before the change: with the old rule of `SetStaticMesh` the first case counts 0 changes. With the new rule and a scene plan that does not
follow the changes, all 900 frames are wrong. The Edge refused its second zone while the count was that of all bindings.

## Gain
The traffic changes as on the PC. The choice of the body is random there too, so the same car at the same second is not the aim.

Cost of the scenes, MEASURED with `--max-diffuse 128`: Edge zone 0 +81 KB, zone 2 +84 KB, Flight zones 1, 4, 5 and 6 +64 KB each, zone 8 +277 KB.
In the picture: the same number of cars, 21.2 thousand triangles in all of them instead of 20.7, COMPUTED. Not measured on the Vita.

## Limits and reuse
- Cook the scenes and their texture packs again, else nothing changes in the picture.
- A copy has the baked light of one car. MEASURED: .21 to .24 grey, as the placed cars.
- The collision of an actor follows its mesh since [a mover touches whom it covers](rule-a-mover-touches-whom-it-covers.md). For the traffic it
  changes nothing. MEASURED: all 63 cars of the Edge have `CollideActors` and `bCollideActors` off in our running game.
- Not played yet.
