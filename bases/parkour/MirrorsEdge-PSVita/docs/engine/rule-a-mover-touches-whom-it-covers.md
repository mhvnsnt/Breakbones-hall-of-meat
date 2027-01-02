---
title: A mover that blocks nobody touches whom it covers, with the mesh it wears now
kind: rule
scope: engine
status: host-proven
commits: [5a2748eb, d409b9b8, 6a7a1370, d732ddef, 932ed6e51]
files: [src/core/kismet.cpp, src/core/kismet.h, src/core/mover_push.cpp, src/core/mover_push.h, src/core/actor_collision.cpp, src/core/actor_collision.h, src/core/movement.cpp, src/core/movement.h, src/core/level_collision.cpp, src/core/level_collision.h, src/core/collision.cpp, src/core/collision.h, src/core/natives_engine.cpp, src/core/me_mesh_bodies.h, tests/unit/test_me_worn_mesh.cpp]
games: [Mirror's Edge]
---
## Problem
The ride on the roof of the train, chapter 4, had no danger. The bars of the tunnel went through her and she lost nothing.

A second case reverses the roles. A pawn crawls into a stationary sensor over a grating. The floor throws her up on the PC too,
but in our engine she could bounce repeatedly and cross the hole.

## Cause
Two faults, one behind the other:
1. Kismet gives some rings of the tunnel another mesh at each round, a bar or a plain ring. The picture followed (see
   [the cars](rule-kismet-gives-cars-their-body.md)), the collision kept the mesh that the ring was placed with.
2. A bar blocks nobody: `bCollideActors` on, `bBlockActors` off, and a `SeqEvent_Touch` that takes 20 of her health. READ at the
   end of `CheckEncroachment` (0x00c12f50): after the push, the mover begins a touch (0x00b967e0) with each actor that it covers
   and does not block. Ours left at once for a mover that blocks nobody.

The actor scan excludes static mesh components because the level supplies their geometry. The mover pass begins contacts only
when the mover moves. A stationary sensor that starts its own animation through Touch could therefore never start.

## Change
1. The collision of a level is cooked with each mesh that a `SeqAct_SetStaticMesh` of the level can give. `SetStaticMesh` tells the
   collision world in use, and the component answers with the hulls and triangles of its new mesh (PC 0x00be5380: out of the level,
   and in again).
2. `mover_check_encroachment` asks also for a mover that collides without blocking. It pushes nobody. Each pawn that its mesh covers
   gets `mover_touches_pawn`, once.
3. The pair ends in the actor pass of the pawn, when the mesh has left the pawn (0x00b96660). Before, that pass ended it in the same tick.

4. Kismet records movers with a registered touch event in registration order. During the pawn pass the live box gives a quick
   rejection and contact order. The current cooked body must overlap before the pair begins. The usual pair logic sends the
   callbacks and ends the contact. Level removal drops entries whose actor or last event left.

## Why it is safe
- Mirror's Edge only. The other game keeps its way.
- A mover with `bCollideActors` off costs one read of a flag. That is all the traffic below the roofs.
- A stationary mover can be entered by a pawn. An existing pair, a blocking component or a base relationship prevents a second start.
- A level without a `SeqAct_SetStaticMesh` cooks to the same file.

## Proof
All MEASURED on the host with the game data.

`me_campaign_bars_of_the_tunnel_hurt_her` starts chapter 4 at `Train_Ride`, puts her on the roof of the train and lets her stand, with her back to the bars:

| Program | Blows of 20 | Other damage |
| --- | --- | --- |
| this one | 6 | 0 |
| without the touch of a mover (red) | 0 | 0 |
| without the change of the mesh (this case stays green) | 3, all from bars that were placed as bars | 0 |

Facing the way of the train, as in a recording of the PC, a blow throws her as there: 20 of health and move 35 in the tick of the hit, 252.0 units
in 29 ticks, then move 1. The largest difference from the recording is 0.00 units. The first three blows come 238 and 95 ticks apart, on the PC
239 and 95, so the same bars hit her. She starts further ahead on the car than in the recording: the third blow throws her off its end, on the
PC the car goes on and she takes six.

`me_worn_mesh_gives_its_collision` gives the 7 actors of `Subway_Train_Spt` and `Subway_Roof_Spt` each of their meshes, 22 changes. After each
one 400 casts are compared with a level cooked with that mesh, bit for bit: 8,800 casts, 0 wrong. Without the change of the mesh 1,306 are wrong.

The rings draw their mesh again at every round, about every 240 ticks, for as long as she rides.

`me_campaign_crouching_over_a_grating_opens_it` uses the 30 Hz PC walk recorded on 25 December. In Subway_Ren_Spt the
sensor is export 1883. Its touch event 4123 starts Matinee 4043 on the separate floor 1884. The collision_off output leads to
action 4019. On the baseline the event count stayed zero and a second bounce occurred 11 ticks after the first. The check
requires one event, launch speed +261, heights 5824.5, 5770.0 and 5783.7 at +7, +13 and +14 ticks, and moves 14 and 3
at the far lip (y −11329). It does not check the Matinee output time against the pawn's collision change.

Not run: the full suite. No chapter was played from start to end with it.

A mover also takes the mesh of its package back, when no action of Kismet names that mesh: the test gives each actor its first mesh again at the end.

This change came into gameplay-g21 through me/bodies-done (worn-mesh 3322af20), with the new collision of chapter 4.

## Gain
The bars hurt, as on the PC.

## Limits and reuse
The new pawn pass tests end-of-tick overlap for registered InterpActors. A thin mesh passed completely between two ticks
is outside this check. On seed 1 the initial y speed after the throw was −90 versus about −144 in the PC notes. The pawn
passed z 5660 and settled hanging at 5631 versus 5660 in the PC notes. This test covers the missing contact and edge stop,
not full horizontal or final pose parity.

- Cook the collision of the level again: `Subway_Train_Spt.alc` grows from 3,420,028 to 4,876,936 bytes. With the old file the placed
  bars hurt, the changed rings keep their first mesh.
- Only pawns are touched. Projectiles and loose objects are not, as for the push.
- The ride was not compared with a recording of the PC. The rings draw their mesh at random there too.
- Not played on the console, and its cost there is not measured.
