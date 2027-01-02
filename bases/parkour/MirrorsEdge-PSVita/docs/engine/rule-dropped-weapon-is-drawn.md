---
title: A dropped weapon is drawn where its body lies
kind: rule
scope: engine
status: host-proven
commits: [491316b5, 9549a8cd, f322a70e2]
files: [src/vita/me_characters.cpp, src/vita/me_characters.h, src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, src/vita/scene_app.cpp, src/core/me_rigid_body.cpp, src/core/me_rigid_body.h]
games: [Mirror's Edge]
---
## Problem
She threw a weapon away and it was gone. The weapon of a dead policeman was gone too. Both were in the game: they fell, lay
on the ground and could be taken again.

## Cause
The renderer looked for a weapon only in the hand of a body it draws (`MeWeaponPose::capture`). A dropped weapon is an actor of its
own, a `TdPickup`, and no code drew one.

What the PC does, READ in the scripts:
- `TdWeapon.DropFromEx` makes a `TdPickup` and gives it a copy of `DroppedPickupMesh`, the mesh that others see in a hand. The copy
  keeps the flags of its template (`rule-new-with-a-template.md`).
- It stays 1,000 seconds (`TimeThrownWeaponStaysInWorld`). In the last second, or 0.1 s after the throw when it has no rounds left, it
  goes to the state `FadeOut`. There it goes as soon as nobody has seen it for 0.1 s (`LastRenderTime`).
- `TdPawn.TossWeapon` throws it with 50 forward, 200 to the right and 80 down, turned by the view with its pitch.
- The engine sees a mesh with a physics asset by the box around its bodies in the world, and a sphere with half the diagonal of that box
  (GOG 0x00d1fb60, 0x00bd7de0, 0x00695b70), not by the bounds of the mesh in the package.
- It is never red. `TdWeapon.InitLOIMtrlInstances` colours the mesh in the hand only.

## Change
1. `me_dropped_weapons` lists the pickups that have a body and are in the picture, the nearest first, and sets their
   `LastRenderTime`. Before, an empty weapon went even while she looked at it. `Body::bounds` gives the box and the sphere of the PC.
2. The nearest four, at any distance like a person, get a row of the weapons of the policemen, who fill theirs from the first and come before them. No
   new memory. The rows have different sizes: a weapon keeps its row while that is free and large enough, else it takes the last free one with room, with
   a lighter level when only that fits. A mesh that is not cooked, or that finds no room, is named in the log once, as for a weapon in a hand.
3. A row keeps its weapon while it is chosen. The vertices are made again only when the weapon moves or changes its level of detail. In the
   prologue they are made once for each of the two slots of the ring.
4. The light is read when it leaves the hand and again when it rests, in the prologue too.
5. Each body has a number, `Body::made`, in the order in which they were made. It says which weapon a row has, since an address can come back, and it
   decides between two at the same distance. `Body::still` is the number of a rest: while it stays the same, the bones are not read.
6. The memory of a row stays when armed guards take rows away, so nobody is in it twice when they give them back. A weapon that finds no row, or is
   not cooked, leaves its turn to the next one.
7. In the prologue there is one row more, for one weapon, of the only mesh there.

`dropped_weapons_off.flag` (host: `ME_DROPPED_WEAPONS_OFF`) draws none, as before. The log prints `ME dropped_weapons_off=`.

## Why it is safe
- A frame without a dropped weapon costs one test of a size.
- The rows of the policemen and of her own weapon are filled before, as they were.
- What moves the weapon, what touches it and who may take it did not change. Only `LastRenderTime` is new for the scripts.

## Proof
MEASURED on the host, the first two against records of the PC (the shotgun thrown in the lobby of the Elevator level, 30 ticks a second):
- `me_flight_a_dropped_weapon_falls_as_on_the_pc`: in the first eleven ticks 0.153 units and 0.0007 units/s off. She stands 0.15 higher in ours.
  At rest 4.15 units and 3.40 degrees off, asleep in tick 38, on the PC in tick 28.
- `me_flight_an_empty_weapon_fades_as_on_the_pc`: thrown with the view 40 degrees down, the speed is within 0.01 units/s. It fades in tick 3, on the PC in
  tick 2. It stays while it is in the picture and goes four ticks after it was last seen.
- `me_flight_the_mesh_of_a_dropped_weapon_keeps_its_flags`: SetPickupMesh for every loaded weapon with a physics asset. Of 89 flags only those that
  the script sets differ from the template, and `bAttached`.
- `me_flight_a_dropped_weapon_is_drawn`, the shotgun thrown away at Elev_R1-St1: drawn on every tick from her hand to the ground,
  still after 65 ticks, lowest point 2.05 units under the floor line of her cylinder. At rest it is not skinned again, and its light was read twice. Behind her
  it has no row; when she looks again nothing is skinned. A blast of the level (`FireImpulse`, 150) under it does nothing at rest: the script has
  taken it out of the collision tree. Made loose again, it flies 5 units up and lies still after 18 ticks, with the same one body and the picture on it. Empty, it stays 60 ticks while she looks at it, and goes within five
  when nothing draws it.
- `me_weapon_visual_sp00_disarm_and_fire`, the pistol of the course: drawn for 80 ticks, lowest point 1.67 units over the floor.
- Wrong program: with `ME_DROPPED_WEAPONS_OFF=1` both are red (6 checks and 1 check).
- Wrong programs for the blast: a pickup taken for a loose prop of the level, and a blast that does not ask the collision tree. The case is red with each.
- `me_flight_dropped_weapons_share_the_rows`: five shotguns at one place. The four that were made first are drawn. With two rows left, the two nearest; with
  four again, the same four. When the two nearest have no cooked mesh, the next one gets the only row. One that is moved while nobody looks shows its new place.
- The prologue case also checks that a weapon at rest is not skinned again in a slot that has it, and that its light is read twice.
- `me_flight_the_mesh_of_a_dropped_weapon_keeps_its_flags` reads the cull distance of each weapon. All are 0, so no distance hides one.
- On g20 a974bbbc all 117 cases of weapons, disarms, grenades, blasts, props, doors, guards, rows and factories pass, none skipped.
- Wrong programs for the rows: entries looked up only among the free rows (four rows again show three), no turn for the next one, the addresses' order turned
  round, a rest without a number of its own, no memory of the two slots, no new light at rest. Each makes its check red.

Cost, instructions MEASURED on the host, time COMPUTED for the console with 6.9 ms for a million:
- 9,700 for each moving weapon in the picture on the game thread, 0.07 ms. Four: 0.27 ms. At rest its bones are not read; that saving was not measured.
- 88,000 more to skin the 3,593 vertices of the shotgun, 0.6 ms on the threads of the skin, only while it moves (about two seconds) or
  changes its level of detail. At rest nothing.
- One more draw call for each. The time of the GPU was not measured.

## Limits and reuse
- No body of ours casts a shadow, so a dropped weapon has none either. The PC gives it one.
- Four at a time. With eight armed policemen in the picture there is no row left for a dropped weapon.
- A pickup without a body is not drawn. Every weapon of the game names a physics asset, so each one has a body.
- It comes to rest 4 units and 3 degrees beside the place of the PC, because its body is the box of its mesh and not the shapes of the physics
  asset (`rule-grenade-and-dropped-weapon-body.md`).
- An actor first ticks in the tick after its spawn in ours, on the PC in the tick of its spawn. So the times of a pickup are one tick late.
  In ours every actor that is spawned in play waits like that (`World::tick` walks a copy of the list). On the PC only the pickup was measured.
- The PC deletes the empty weapon of the record in tick 9, when its bounds are still in the picture. The cause is not known. GUESS: the
  render thread writes `LastRenderTime` one or two ticks late, which at 30 ticks a second is most of the 0.1 s. Ours goes in tick 14.
