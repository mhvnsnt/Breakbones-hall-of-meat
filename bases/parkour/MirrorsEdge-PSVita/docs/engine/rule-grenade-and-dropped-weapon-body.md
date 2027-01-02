---
title: A thrown grenade and a dropped weapon are moved by one rigid body
kind: rule
scope: engine
status: host-proven
commits: [3c6cb2e3, 7ceece6c, 4b395524, b9589a8a, 8dd1ddc8, d5c47809, 42a52a32, 423731ed, 9d0c57e8, b803766e, 213fbf4b, 811c0d23, e7dd5005, 5c3835f1, 512cc01f, 9fc7a957, b430c566, aea81ed9]
files: [src/core/me_rigid_body.cpp, src/core/me_rigid_body.h, src/core/natives_engine.cpp, src/core/world.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
A grenade thrown by a policeman went off in his hand. A dropped weapon hung in the air, at the height of the hand.

## Cause
On the PC the physics library moves both (`PHYS_RigidBody`, number 10). `SetRBLinearVelocity`, `SetRBAngularVelocity` and
`SetRBRotation` did nothing in ours, and no code moved an actor of physics 10 that is not a pawn.

## Change
1. `MeRigidBodies` holds one body for each such actor: shapes, centre of mass, inertia, speed, spin. The scene steps once a frame, after
   the actors, in steps of at most 0.02 s. The body meets the level through two rays of our own collision: down, and along its speed.
2. A pickup shows the place of the frame before, a grenade that of the frame: they tick before and after the scene on the PC.
3. `RigidBodyIsAwake` answers no when the body rests, which lets the script of the pickup go on.
4. `Controller.CanSeeByPoints` (0x00FA52A0) asks the sight radius and the field of view. The flashbang uses it to know who looks at it. Its ray is
   the one of the PC: the pawn asks, with the flags 0x22286, so a volume that stops other traces only does not hide her (`me_can_see_by_points`).
5. `PrimitiveComponent.AddRadialImpulse` (0x00D45C80) and `StaticMeshComponent.DisableRBCollisionWithSMC` (0x00D437E0) exist. A blast
   that reached a prop stopped the script of the prop.

6. A weapon whose physics asset is not on the console gets the box of its drawn mesh. A shape deeper in the ground than its skin (0.025 m) is
   pushed out by a fifth of the rest at each step, but not in the step of a bounce (9d0c57e8, not read on the PC).
7. A blast skips a component with `bIgnoreRadialImpulse`, and the length of its way is taken in double, as the PC does (213fbf4b).
8. `RB_RadialImpulseComponent.FireImpulse` (0x00D4A100) reaches a `KAsset`: the dead rat of the intro of chapter 1, which two blasts of the
   level throw. The rat is ONE stiff body, its nine joints are not simulated. Its skeleton is not on the console, so the largest box of its physics
   asset (the hip) stands for the whole body. GUESS: the box stands upright on the origin of the actor, which the level puts on the floor.
   With its middle on that origin, the ray along its speed met the floor from below and stopped the throw.
   The box needs no mesh, so none is asked for. The first form asked for the mesh of the rat all the same. No level keeps the mesh of such a prop
   when its package closes, a late request is an error, and the game stopped with it at the next change of zone, the office.
9. `PrimitiveComponent.AddImpulse` gives a body to a `KActor`: the loose door of the office, which her barge pushes. A `KActor` has the shapes of
   the `RB_BodySetup` of its mesh (a convex shape is taken as the box around its corners), the material of its component, and a mass, by which an
   impulse is divided. The actor turns with its body. Its 44 corner and edge points each ask a ray, because a door in its frame touches the post,
   the glass and the floor at the same time. A hull of the level has a skin too, so the touch starts 0.025 m earlier. The speed that an impulse
   gave since the last step does not count for a bounce. The last two were found with the recording, not read.

The same work was done on two branches, and both came into the game. d5c47809 is the first form of 3c6cb2e3, 9d0c57e8 of 4b395524, b803766e of
b9589a8a, 213fbf4b of 8dd1ddc8. 42a52a32 and 423731ed are the sight of 7ceece6c: before it, `CanSeeByPoints` was one ray, and a man saw a point at
any distance and behind his back.

## Why it is safe
- `drives()` names the two classes that move: `TdProj_Grenade` and `TdPickup`. Any other actor stays as it was. A `KAsset` gets a body only when a
  blast reaches it, and never when one of its joints or bodies holds it to the world.
- A level without such a body costs one test a frame, a body at rest one more.
- COMPUTED: a moving body at 30 frames a second asks 4 rays a frame, a moving `KActor` 88 (the door: 23 frames). The time on the console was not
  measured.
- A `KActor` has no body before the first impulse, so a level is as before until then.

## Proof
| | Old | New |
|---|---|---|
| Grenade of a policeman, distance from the hand to the blast | 0 | 256 units |
| Life left at the blast (PC, two recordings: 9.2333 s) | 9.233 s | 9.233 s |
| A blast on the prop of chapter 1 | the script stops | it ends |
| 0x00FA52A0, 4,000 inputs | not compared | same bits |
| 0x00FA52A0 past a `TdAIBlockingVolume`, whose own rule 0x0122CCB0 runs on the PC, 4,000 inputs | 2,772 other answers | same bits |
| the same past a `TdAIPawnBlockingVolume` (0x0122D1B0) | 1,684 other answers | same bits |
| 0x00D45C80, 4,000 inputs | missing | same bits |

- Two grenades recorded on the PC. The first is within 0.001 unit for its 21 ticks, bounce included. The second is within 0.001 until its
  bounce, then up to 0.573 off at the blast.
- The loose door of the office (`Escape_Off.KActor_4`). MEASURED on the PC: it does not move and stands 160 ticks after her blow from
  (5400, 1609), and after two seconds of a rifle; its body sleeps. Ours: the same, `me_flight_the_loose_door_of_the_office_stays_under_a_blow_and_bullets`.
- Her barge on that door (`me_flight_a_barge_moves_the_loose_door_of_the_office`), run and stand, against two recordings of the PC:

| | PC | Ours |
|---|---|---|
| Contact and first movement, run / stand | tick 7 / 10 | tick 7 / 10 |
| First speed | 182, -25, 16 | 213, -25, 1 |
| First spin | -2.79 | -2.80 |
| Its collision goes off | one tick later | one tick later |
| At rest after | 17 ticks | 23 ticks |
| Rest place | 5496.1, 1520.0, 12724.3 | 5478.7, 1536.5, 12730.3 |
| Rest turn (pitch, yaw, roll) | -403, 9815, -1333 | -724, 8479, -2337 |

  She runs through in both. Five seconds later the level hides it.
- The rat: `me_flight_two_blasts_throw_the_dead_rat`: 23 units up, at rest 133 units away. Its flight was not compared with the PC.
- The same case asks that no kept asset was missed. Without the change it is red with `CH_Rat.SK_Rat: native export was not retained before package
  release`, the line that ended four whole Flights at Office, tick 2259.
- READ, who asks for a mesh or a clip late (every caller of `ensure_mesh`, `animtree_cached_mesh` and `read_native_export` in `src/core` and
  `src/vita`). Only skeletal meshes and clips write the error that stops the game. A static mesh of a loose prop, the riot shield and a body of the
  level come from the collision, which writes none. A dropped weapon and a grenade ask the same cache that
  drew them. `warm_bot_meshes` and the sockets of effects look at the kept bytes first. The last caller without such a
  look was a sound in a clip without a bone, played at its place (`audio_runtime.cpp`). It now asks `animtree_kept_mesh`, and without the mesh
  the sound has the place of the component. No route has met it. `me_flight_a_sound_without_a_bone_asks_no_closed_package` plays one on the rat.
- The dropped shotgun rests on the ground after 43 ticks, and she picks it up.
- Cases of the player, against the branch below: 324 cases, none changed, 16 red with both. The two new ones pass.

## Limits and reuse
- The second grenade loses a little more speed in its bounce on the PC. Cause unknown.
- The packages of the weapons are not on the console, so a dropped weapon has the box of its drawn mesh instead of its own shapes. It
  flies as on the PC and rests 4 units and 3 degrees beside it (`rule-dropped-weapon-is-drawn.md`). The second body of the Minimi is left out.
- A body meets the level alone: no other body, no pawn.
- What a touch tells, and the mass in a blast, are in [the sheet of the loose props](rule-loose-props-of-a-level.md).
- The door rests 24 units and 7 degrees from the place of the PC, and leans 6 degrees more: its foot slides on the floor, on the PC it holds. The
  order in which the PhysX solver takes its contacts was not read. Other frictions and more passes did not bring the PC's place, so none was put in.
- No body moves another one. The eight props of The Edge were not tried.
- The blast of a flashbang does not pass walls: `HurtRadius` takes `CollidingActors` (native 321), and the script then asks `CanSeeByPoints` or `LineOfSightTo`. Test `me_flight_a_flash_does_not_pass_a_wall`: 40 damage in view, 12 with her back turned, 0 behind a wall.
- Left out by decision: the `KActor`s of the group `PhysXOnly`. The script of the game shuts them down when PhysX is off. The funnels
  (`RB_CylindricalForceActor`) push a thrown or dropped thing: [their sheet](rule-force-fields-push-loose-bodies.md).
- `VisibleCollidingActors` (native 312) still has no sight test in ours. The flashbang does not use it.
