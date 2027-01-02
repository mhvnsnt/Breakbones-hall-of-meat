---
title: A box meets a triangle of a mesh like on the PC
kind: rule
scope: engine
status: host-proven
commits: [a2efd55f, 99362a9e, 9e7ecf44]
files: [src/core/hull_check.cpp, src/core/hull_check.h, src/core/collision.cpp, src/core/collision_instanced.cpp, src/core/collision_instanced.h, src/core/collision_solids.cpp, src/core/pc_placement.cpp, tests/unit/test_hull_check.cpp, tests/unit/test_level_collision.cpp]
games: [Mirror's Edge]
---
## Problem
In the storm drain her box met the rings, lips and door frames of the pipes at other times and with other normals than on the PC.
A box that began inside such a mesh often met nothing. On the route of the chapter she is within reach of these meshes for about
1,000 of 32,000 ticks.

## Cause
A mesh without simple collision answers with its triangles. We tested them with a sweep of our own in the world. The PC has one
function for it (0x0102ece0), in the space of the mesh, and we had not taken it over.

## Change
`box_triangle_check` works like the PC:
- 13 axes in its order: the three of the box, the normal of the triangle, then each axis of the box with each side.
- A start less than .0001 away that creeps is a contact at once. The normal leans back by .05 of the move.
- A start inside is a contact at time -1, before all others, with the normal against the move. It is none when the nearer side
  lies in front.

The mesh keeps the earliest answer. When the answer hangs on the order, `FaceTree::walk` goes through the kDOP tree as the PC does
(READ, 0x00dbab60, 0x00dba660, 0x00db0dc0):
- Of two children it asks the one whose box it meets first, and the left one when both are met at the same time.
- It enters a box only when it meets the box before its best time. A contact at the start therefore ends the walk nearly always. The
  exception is a second child whose brother gave nothing: the PC asks it whatever its time is (0x00dba842).
- A triangle under a box that the move does not meet is never asked. A contact less than .0001 away can be nothing for that reason.
- Inside a leaf the earliest triangle wins, a start inside with time -1.

The order counts for a contact less than .0001 away, for two contacts at the start, and for equal times with another normal or
another element. All other answers take the short way, by our own tree.

The collision file holds the shape of the PC tree in five bits of each triangle that were free: the height of the node that divides
its leaf from the leaf before. The boxes of the nodes are made again from the triangles. The files keep their size to the byte. A
level keeps the trees of its last two meshes, about 18 bytes for each triangle. The tree of another mesh goes into the memory of the
older one (`FaceTree::make`), so a sweep takes memory only for a mesh larger than those before.

A box now names the element of the triangle it meets (0x00dba97f), as a line did before.

## Why it is safe
Only meshes that answer with their triangles go this way: 80 of 12,918 placed ones in the levels of chapter 2, 16 in chapters 1
and 3 to 9. The three routes of Flight give the same ticks as before, byte for byte (24,568 lines).
Off switch on the host: `ME_BOX_FACES_OLD=1`.

## Proof
MEASURED with `sweep.py --only "mesh by its triangles"` in Stormdrain_All, 1,500 rows for each line, PC function in an emulator.

| Rows | Different before | Different now |
|---|---|---|
| move, seed 1 | 739 | 0 |
| move, seed 2 | 714 | 0 |
| box trace, seed 1 | 764 | 0 |
| box trace that asks for triangles, seed 5 | not measured | 0 |

The same with 800 moves each in Stormdrain_Std, Std_Art, StdP_Art and StdE_Art: 0 different. 96 of 100 answers have the same bits,
the others are within .001. Of 19,500 further rows (seeds 22 and 31 to 36) 4 differ, each at the last bit of a limit. The element was missing in 249 of the box traces and wrong or missing in none now.

The walk came later. A first rule, "the leaf with the lower number wins", was wrong: the reader of the PC functions ran the tree of
its unit case in the emulator and got the other triangle. MEASURED against 0x00dbab60 in the emulator, on made meshes that put the
box into the window of .0001 (50,280 rows, seeds 11 and 12, with the PC answer for each triangle): 0 rows differ, among them the
14,287 where the PC meets nothing. The short way alone gives another answer in 1,966. In the storm drain, 16,500 rows (moves 1, 2, 22,
34 to 36, traces 1, 22, 31 to 33): 0 different and 1 wrong element. With the first rule 1 contact was missing and 4 elements were
wrong. The route of chapter 2 with new collision files writes the same 3,291 lines as before.
MEASURED on the trees of all 641 packages of the campaign: 15,790 meshes, 4,527,264 nodes, each with its two children side by side
and its leaves in the order of the triangles, 5 triangles in a leaf and 19 levels at the most.
Unit cases: `alc3_a_box_walks_the_leaves_of_a_mesh_like_the_pc` with seven answers of the PC walk, `hull_check_a_box_meets_one_triangle_like_the_pc` with nine answers of the
PC function, `alc3_contact_names_its_material`, `alc3_the_tree_of_the_next_mesh_takes_no_memory`.

## Limits and reuse
- Between two things that are met at the same time the order is still ours. In 1,500 traces against all things 2 normals differ, each
  between two things and not inside one mesh.
- 737 of the 4,527,264 nodes, in 134 meshes, have a box in the package that is not the one around their triangles, by .0056 at the most.
- `box_triangle_check` gives the same bits as the PC in 97 to 98 of 100 rows of the storm drain. In the window of .0001 one step of a float
  moves the time by a tenth, so there the triangle itself can answer otherwise: 2,132 of the made rows, by more than .0001 of the move.
- PRICE, MEASURED on the Mac over the whole route of chapter 2 (29,423 ticks): 1,481 walks in 2.1 ms, the worst .022 ms, and 90 trees
  made in 1.6 ms, the worst .096 ms. The heap at the peak grows by .07 MiB. The Vita is not measured.
- A box that stands still still uses `triangle_box_overlap`.
- It needs a collision cook with solids, and the revision of the core changes, so every collision file is cooked again.

Beyond chapter 2, 16 actors have an element that a body now meets by its triangles. A build with this change plays these places:

| Map | Actor and mesh | Place |
| --- | --- | --- |
| Boat_Deck | StaticMeshActor_19, BoatDeckLips_02 | -4674 22306 2880 |
| Boat_Deck_Art | StaticMeshActor_240, Lips_04 | -3736 20355 2944 |
| Boat_Deck_Art | StaticMeshActor_245, Lips_03 | -3799 22465 2864 |
| Boat_Deck_Art | StaticMeshActor_248, Lips_03 | -7104 19011 2943 |
| Edge_Pt2 | SceneCaptureReflectActor_0, TexPropPlane | blocks nothing |
| Factory_Arena | SceneCaptureReflectActor_3, TexPropPlane | blocks nothing |
| Factory_Arena | StaticMeshActor_680, TrainingFacilityInteriorMetalBeams_01 | -3584 6904 -1408 |
| Factory_Pursu | StaticMeshActor_124, SP06_FakePursuitFacades_01_Bottom | -13660 11328 4192 |
| Factory_Pursu | StaticMeshActor_242, SP06_FakePursuitFacades_01 | -13660 11328 4192 |
| Scraper_Heli | StaticMeshActor_137, S_Tower_01_r | -2808 -1928 0 |
| Scraper_Lobby | StaticMeshActor_5, LobbyGlassWall_02 | -6144 8320 448 |
| Scraper_Lobby | StaticMeshActor_53, LobbyGlassWall_01 | -3712 2304 448 |
| Scraper_Mill | StaticMeshActor_161, SupportPillarDoorFrame_01 | -7556 -1792 72588 |
| Scraper_Mill | StaticMeshActor_418, SupportPillarDoorFrame_01 | -7556 -208 72588 |
| Scraper_Mill | StaticMeshActor_459, SupportPillarDoorFrame_01 | -10944 6744 72584 |
| Scraper_Mill | StaticMeshActor_470, SupportPillarDoorFrame_01 | -3186 6182 72584 |

Escape, Convoy, Cranes, Mall and Subway have none.
