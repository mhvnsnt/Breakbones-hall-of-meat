---
title: Draw distant characters with the lighter meshes of the PC game
kind: perf
scope: engine
status: host-proven
commits: [c3f81cf2, 8ceb3da9, 95e141c7, 01c87a72]
files: [src/core/skelmesh.h, src/core/skelmesh.cpp, src/host/vsk_write.h, src/host/vsk_write.cpp, src/vita/alice_file.h, src/vita/alice_file.cpp, src/vita/me_mesh_level.h, src/vita/me_mesh_level.cpp, src/vita/me_sp01_vita.h, src/vita/me_sp01_vita.cpp, src/vita/render.h, src/vita/render.cpp, src/vita/scene_app.cpp, src/vita/me_main.cpp, tools/me_cook_characters.cpp, tools/me_level_pictures.cpp, tools/me_route_draws.h, tests/unit/test_me_mesh_level.cpp, tests/unit/test_me_level_file.cpp]
games: [Mirror's Edge]
---
## Problem

Every guard cost its 7,776 vertices and its rifle 6,425, at any distance. With three guards in view, the skin and the scenery list took 32.4 to 32.75 ms on the Vita (E3, six runs of build 46691de9, 22 December).

## Cause

The packages hold up to three levels of each guard and two of each weapon. Our reader stopped at the first one, so a guard 79 pixels tall was drawn as if it filled the screen.

## Change

The PC rule, read in the retail executable (GOG 41238):

1. `0x01091bf0` measures a sphere: `max(width/2 · Proj[0][0], height/2 · Proj[1][1]) · radius / max(depth, 1) · 0.003125`. It walks from the last level down to the first and takes the first whose threshold is above that size. The threshold is `LODInfo.DisplayFactor`, plus `LODHysteresis` for a level heavier than the one drawn.
2. `0x00d1fb60` gives the radius. With a physics asset (`BoundsPreviewAsset` of the mesh, then `PhysicsAsset` of the component) it is half the diagonal of the box around every body in the current pose (`0x00bd7de0`, `0x00dd6960`, `0x00695b70`). Without one, it is the authored sphere of the mesh, moved with the root bone.
3. A head follows the level of its body (`0x00d1db79`). `ForcedLodModel` is never set and `SkeletalMeshLODBias` is 0 (`0x00d1ddd0`).
4. The pose does not depend on the level. A bone controller can stop at `IgnoreAtOrAboveLOD`, but its default is 1000 and none of the 641 packages of the campaign sets it.

| Mesh | Vertices per level | Factors |
| --- | --- | --- |
| SWAT | 7,776 / 2,201 / 771 | 0.30 / 0.15 |
| Patrol with a head | 7,253 / 2,471 / 846 | 0.30 / 0.15 |
| Patrol in riot gear | 6,930 / 2,484 / 797 | 0.30 / 0.15 |
| SCAR-L | 6,425 / 2,094 | 0.07 |
| Colt 1911 | 2,728 / 841 | 0.04 |
| Remington 870 | 3,593 / 1,022 | 0.09 |

The hysteresis is 0.02 everywhere, so it only delays the return from the third level to the first. Guards use `CH_TKY_Cop_SWAT.Male3p_Physics`: 107 units of radius standing, 96 to 118 over the route. A guard therefore changes near 535 and 1,070 units with a field of view of 90 degrees.

The cook writes each level of the package beside the detailed mesh (`cop-swat.l1.vsk`). `Sp01VitaCharacters` loads them after the rigs and the weapons, and moves them when [the weapons of a zone](rule-weapon-of-one-zone.md) come or go. The bounds are measured with each new pose, the level is chosen every frame, and a level that changes between two poses skins the kept bones again. No mesh is ours: a mesh with one level, such as the player, Kate or the helicopter's gunner, stays as it is.

`full_meshes.flag` at the data root never loads the levels.

Two decisions of 22 December:

- **The size is that of a 960 × 544 picture**, the one we draw. The PC takes its own window, so a guard keeps its detail farther away on a larger PC screen. The rule is the same, the distances are those of a PC at 960 × 544.
- **The level changes in the frame that measures it.** The PC measures while it draws and applies the level about two frames later. We do not copy that delay.

## Why it is safe

Only the drawn mesh changes. Every level has the bones and the bind matrices of the detailed mesh, and the load fails otherwise. The pose, the weapon sockets, the hands and the hit tests read the skeleton of the game, never the cooked mesh. A row keeps the room of the detailed mesh. The rows are the ones of `NpcSkinSlot`: a change of level takes a new serial, so both streams of the row are written again before they are drawn, and an index buffer never changes after the load.

A pack without levels says so in its header, which was zero before, and loads as before. A level that is announced and absent is an error, not a silent fall back.

## Proof

- `me_mesh_level_follows_the_pc_table`: 960 choices for five fields of view and four radii, just before and after each threshold with and without hysteresis, against the rule written again in double precision.
- `me_auto_player` on `flight.route`, Start to Plaza, levels against `ME_FULL_MESHES=1`, on x86-64: the same 30 checkpoint rows, the same log of poses and inputs, the same 76,223 drawn rows. The 68,595 rows at the detailed level have the same bytes, among them the rifles that a lighter guard holds. The 7,628 others have fewer vertices. Both vertex layouts give the same bytes.
- The same comparison on the batch of 23 December (0be46da7), where an officer with the Remington appears: 32 equal checkpoint rows, the same log, 77,376 rows, of which 69,396 have the same bytes and 7,980 are lighter. The Remington is at its second level on its 467 rows.
- The same comparison with streamed levels (be098cbb, 1,024 units a slice), where one renderer draws the whole chapter: 32 equal checkpoint rows and 0 deaths, 83,247 rows, of which 74,501 have the same bytes and 8,746 are lighter. That renderer needs [every weapon from the start](rule-weapon-of-one-zone.md).
- `me_flight_shotgun_is_in_memory_only_in_its_zone` goes E6, E7, E8, E7, E4. After each change, every lighter mesh still follows its detailed one.
- `me_pad_bench`, 1,500 frames of the Office fight with a pad that walks and turns: the same state of the game on every frame, 63 changes of level on screen, and never a write to a stream that the picture before still reads. The streams hold the same bytes as with one whole bank a frame (`ME_SKIN_COPY=1`) and with the old layout. ThreadSanitizer reports nothing on 700 frames of it.
- The seven detailed meshes of the release of 6e3babac and ours differ by the 16 header bytes that were spare.
- Unit suite on the Mac with the levels in place: 1,167 pass, 5 fail. The same five, all in the tutorial, fail on two other branches of 6e3babac with the same data.
- `me_level_pictures` draws each character just before and after its change, at the size it has on the console. The outline differs on 5 to 9 % of the pixels of a body, on none for the weapons. The PC shows the same meshes at the same size.
- `tools/me_route_draws.h` writes the level, the radius and the size of every row in `TABLE.levels.tsv`.

## Gain

| Scene | Host: vertices skinned a frame, detailed to levels | Vita |
| --- | --- | --- |
| `flight.route`, three guards (460 frames) | 23,396 to 8,832 | not measured |
| `flight.route`, two guards (658 frames) | 11,368 to 5,059 | not measured |
| The owner's play on the PC, three guards (393 frames) | 16,447 to 3,886 | not measured |

The last line replays the camera and the guards that the PC recorder kept (sessions 202832 and 204207), with our rule and our limit of three poses a frame. In that play 80 % of the guards in view are at the third level and 15 % at the first. Walls are not known there, so it counts guards that a wall hides.

These are vertices, not milliseconds. The console says how much is left to win: with [the 32-byte vertex](perf-skin-lines.md) and three guards, holding their poses saved 0.50 ms of the frame and removing the guards 2.04 ms (Office, build c2bc2f55, 22 December 2026). In that scene the levels cannot save more than those 2 ms. They free time on the skinning lane, and they draw what the PC draws.

The twelve lighter files of that measure hold 19,165 vertices. The Remington adds 1,022, in E7 alone or in every zone when the levels are streamed. Heap peak per zone, measured as in [the 32-byte vertex](perf-skin-lines.md), in MiB:

| Zone | Play, detailed | Play, levels | Exchange, detailed | Exchange, levels |
| --- | --- | --- | --- | --- |
| E0 | 163.5 | 164.7 | 198.5 | 199.8 |
| E2 | 185.8 | 187.0 | 188.4 | 189.7 |
| E3 | 183.0 | 184.2 | 188.1 | 189.4 |
| E4 | 179.4 | 180.7 | 182.4 | 183.7 |
| E5 | 174.8 | 176.1 | 177.6 | 178.9 |
| E6 | 174.6 | 175.9 | 178.5 | 179.8 |
| E7 | 174.6 | 175.9 | 186.0 | 187.3 |
| E8 | 176.5 | 177.8 | none | none |

That is 1.3 MiB more in every zone, no more than the 1.3 to 2.6 MiB that the 32-byte vertex gave back. The index buffers take 137 KiB more of uncached user memory, outside that heap. Video memory does not change: the levels use the textures of the detailed mesh.

## Limits and reuse

- **Not proven: the physics asset of a weapon.** Its component names one (`PA_FNSCARL`, 80 units) that only the level packages export, and we did not prove that the PC finds it at load. We use it when our linker does, else the sphere of the mesh. It only moves the distance of the change: 1,716 units for a SCAR-L.
- The Alice builds do not use the levels.
