---
title: A ray that starts inside a volume or in solid BSP touches it at once
kind: rule
scope: engine
status: host-proven
commits: [7a61658c]
files: [src/core/collision.cpp]
games: [Mirror's Edge]
---
## Problem
In the vent of Flight, a jump at two walls left Faith hanging in the middle of the wall:
z 12980.2 at x 3505.8 and 12995.7 at x 4097.3. In the PC game she runs on up to the real ledge, 13091.7 and
13059.7. A fall along the same walls was caught at those places too, where the PC lets her fall to the floor.
The prologue has the same fault at the lip of the roof at z 5800: a fall past it was caught 40 units lower.

## Cause
Both walls have a beam inside, under the ledge: a blocking volume at x 3312 to 3776 (z 13072 to 13152), and a
piece of solid BSP at x 4097.3 (z 13088 to 13152). In the prologue it is `BlockingVolume_18`, z 5760 to 5800.
The search for a ledge sweeps a box to the wall, then casts a ray down 4 units behind the face. When the hands
are low, that ray starts inside the beam.
Our rays see faces. The ray left the beam through its lower side, and the search took that for the top of a ledge.
The PC game sees solids:
- volume: `FKConvexElem::LineCheck` (0x00dd2000, from `UBrushComponent::LineCheck`) gives time 0 for a start
  inside;
- BSP: the walk of the tree (0x00f0af50, from `UModel::LineCheck` 0x00f0c3b0) stops at the first solid leaf. For
  a start in solid that is the start.

`FindLedgeEx` (0x011f47a0) reads time 0 as "no top here", tries again from halfway down, finds nothing, and the
wall run goes on.

## Change
For rays only, and only for Mirror's Edge packages:
- volume: a start behind all the faces of a volume is a contact at time 0, facing the ray;
- BSP: when the nearest BSP face is met from behind, the ray came from inside, so the contact is at the start.

Box sweeps, meshes and terrain are as before.

## Why it is safe
- The volume test runs only when the start is inside the box of a volume that the query accepts. The BSP
  test reads the hit that was found. No other ray does more work.
- A volume that is not convex keeps its faces: the test of planes means nothing there.
- The rule depends on no map and no place.

## Proof
- PC, the functions above, read in the retail executable.
- The BSP tree of every level of Flight, walked as the PC does, against our nearest face: 212,160 rays, half of
  them from inside a solid. Another answer for 106,153 before the change, for 1,391 with it (see the limits).
- PC recordings at 60 Hz, the same places and inputs:

  | From | PC | Before | Now |
  | --- | --- | --- | --- |
  | floor, jump at x 3505.8 | hangs at 13091.7 | 12980.2 | 13091.7 |
  | crate, jump at x 4097.3 | hangs at 13059.7 | 12995.7 | 13059.7 |
  | fall at x 3505.8 from z 13000.2 | floor, 12813.2 | 12980.2 | floor, 12813.2 |
  | the same from z 13040.2 | floor, 12813.2 | not measured alone | floor, 12813.2 |
  | prologue, fall at (-410, -7893) from z 5750 | hangs at 5708.2 | 5708.2 | 5708.2 |
  | the same from z 5700, 5690, 5685, 5680, 5675, 5670 | falls past | hangs at 5668.2 | falls past |

- `me_flight_wall_beams_are_not_ledges` holds these cases: 6 checks fail without the change.
- `level_collision_ray_that_starts_in_a_volume_or_in_solid_bsp_touches_at_once` holds the rule on built
  blocks, for a volume and for BSP, with and without a list of hits.
- `me_parkour_sp00_volume_underside` holds the prologue. `me_parkour_sp00_falling_ledge` and
  `me_parkour_sp00_gap_press` took the underside for a ledge, by our own reckoning and not from a recording.
  They now ask for a fall, which the recording shows.
- Every unit test, one by one, old and new collision, same data: the only results that change are these. 1030
  pass. 6 fail with and without the change: `me_ledgewalk_sp00_pad`, `me_walking_sp00_plank_edge_and_railings`,
  `me_walking_sp00_sloped_roof`, `me_scene_flight_mover_vertices_match_across_zones`,
  `me_sp01_vita_adapter_boots_edge_start_on_host` and `me_sp01_vita_factory_npcs_skin_and_pt2_zone_swap`.
- Could not run: 547 tests without their data on this machine (other games among them), and 46 whose older Edge
  stage has an `Edge_Pt1_Bac.alc` that this build refuses. Among these are the wall run, slide and ledge tests
  of that stage (`me_parkour_after_*`, `me_parkour_story_*`, `me_edge_flags_hang_as_on_pc`, `me_slide_pose_sp01_*`).
- The PC rows above are at 60 Hz, the port at 30 Hz. The host player goes through the whole of Flight with the
  change, from the start to Plaza, without a death.

## Gain
Not a performance change. Not measured.

## Limits and reuse
- A ray that starts and ends in the same BSP solid is a contact at time 0 on the PC, and none for us: no
  face is met. The search for a ledge gives the same answer in both cases.
- When something else is nearer than the way out of the BSP, that contact is kept. The PC says time 0.
- The PC ignores BSP nodes flagged as not solid (mask 0x21): 31 nodes in Flight, most of them in `Escape_Off-R1_Slc`.
  Our collision data keeps their faces. That is most of the 1,391 rays, and not changed here.
- The normal of a contact at time 0 with BSP is the one of the way out, turned to the ray. The PC takes the first
  plane of the tree.
- Geometry without cooked level collision has the BSP part only.
- A fall onto the ledge at (2322.8, 1566.3, 13587.7) is caught by us and not by the PC. No solid is
  involved. The cause is not known.
- Not seen on the console.
- A chapter cooked with its solids (ALC3 version 5 or later) does not use this rule any more: a line asks the hulls and the BSP tree
  themselves ([a line meets the solids](rule-line-meets-solids.md)). That ends the first four limits above. The rule stays
  for collision that is built without a cook.
