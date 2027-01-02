---
title: Draw the plastic strip doors although PhysX is off
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [4c3a11a1, b0163d39, ed8ac999]
files: [tools/me_strip_door.h, tools/me_sp01_cook.cpp, tests/unit/test_me_strip_door.cpp, tests/unit/test_me_scene.cpp, tools/image_check/flight_end_exceptions.tsv]
games: [Mirror's Edge]
---
## Problem
At the end of Flight, by the lift `Elev_R1-St1`, the PC shows doors of translucent plastic strips, and the player sees
the policemen through them. The port drew only the metal frames.

## Cause
The strips are cloth actors in the actor group `PhysXOnly`. The script of the game shuts such an actor down when
`GameInfo.IsPhysXEnhanced` is false. The port answers false, like a PC with PhysX off, and that answer stays: it also
decides which effects, lights and actors a level loads.

## Change
One exception, in the scene cook. The cook draws the strips at rest as scenery of the zone. The actor stays shut down at
run time, so nothing in `src/core` or `src/vita` changes.

- **Rule, without names.** A placed `SkeletalMeshActor` with `bPhysXMutatable`, in the group `PhysXOnly`, with cloth
  simulation and one section. Every separate part of its mesh is a ribbon: at least four times as high as wide, and it
  hangs from vertices that the cloth solver never moves. A door is three ribbons or more side by side. Flags, sheets and
  litter hang alone or are one piece, so they stay out.
- **Replacement.** If an actor of the opposite group `PhysXRemove` stands in the box of a door, the door is left out.
- **Draws.** The strips of a door with one material share a draw, so a door sorts as one pane. A mesh with a second UV
  set has a stain over the whole door and gets its own image and draw.
- **Material.** The compiled material graph gives colour, opacity and both sides, as for any other surface. The image
  has twice the usual size, or the bright rims of the strips are lost.

| Chapter | Level | Doors | Actors | Triangles |
|---|---|---:|---:|---:|
| Flight, lift | `Escape_R1-St1_Spt` | 4 | 13 | 4692 |
| Flight, office | `Escape_R1_Spt` | 4 | 4 | 1536 |
| Edge | `Edge_Pt1-Pt2_Slc` | 1 | 3 | 468 |
| Mall | `Mall_R2-Mall_Slc_Spt` | 1 | 10 | 1924 |
| Factory | `Factory_Facto_Spt` | 3 | 3 | 336 |

The other chapters have none. The strips of the office are white and opaque in the material of the PC: one does not see
through them.

## Why it is safe
- On the PC the strips do not block pawns or rigid bodies (`BlockActors`, `BlockNonZeroExtent` and `BlockRigidBody` are
  0). In the port they have no collision at all, so they stop no player, bullet or line of sight.
- Blended draws come after the opaque scene, the player and the policemen, back to front, without depth writes. A pawn
  behind a door is seen through it. A pawn in front hides it.
- No `PhysXRemove` actor stands at any of the 13 doors.
- The draw audit loses no row in Flight E4 to E7 and Edge. It gains only the strips.

## Proof
- `me_strip_door_*` (3 tests) check the rule on made-up cloth. `me_scene_campaign_strip_doors` finds exactly the doors of
  the table in the packages.
- `me_scene_flight_draws_the_strip_doors` is red on a stage cooked before this change (0 of 20 draws) and green after.
  **It stays red on any older stage.**
- `me_path_view` at two recorded cameras of the PC game with PhysX on, with the exposure and the colour curve of the PC.
  Mean distance on the pixels that the strips cover, 0 to 1:

| Camera | Before | After |
|---|---:|---:|
| lift side, strips close | 0.128 | 0.081 |
| corridor, looking north | 0.172 | 0.197 |

In the corridor the whole picture of the port is brighter than the PC, by 0.22 where there are no strips. A lighter
strip adds to that error, although the strips themselves are at the right place.

- `image_check` for the end and the office of Flight and `cook_check` for Flight and Edge: no red. Two new rows in
  `flight_end_exceptions.tsv`: that check has no colour curve.

## Gain
A missing part of the picture. The cost, at 960 by 544:

| Zone | Draws | Batches | Scene file and its levels of detail | Images | Static CDRAM |
|---|---:|---:|---:|---:|---:|
| E4, E5 | 4 | +1 | +70 KB | +56 B | +256 KB in E4, 0 in E5 |
| E6 | 8 | +5 | +346 KB | +44 KB | 0 |
| E7 | 4 | +4 | +276 KB | +44 KB | +256 KB |
| Edge z0, z2 | 2 | +2 | +29 KB | +109 KB | 0, +256 KB |

A door fills up to 1.0 screen of blended pixels while the player walks through it, 0.4 at 3 m and 0.1 at 9 m, in two
layers at most.

## Limits and reuse
- The strips do not move. A sway needs a new vertex program, and those are compiled only on a console.
- The PC bends the picture behind a strip and reflects a cube map. The port uses one constant value for the cube
  and no refraction, so its strips are plainer.
- The translucent parts of a policeman are drawn after the scene. They show in front of a strip.
- Not run on a console: no frame time there, and no policeman behind a strip in a live game.
- A game with other cloth scenery can reuse `ribbons` and `doors`. They need the vertices, the triangles and the pinned
  vertices only.
