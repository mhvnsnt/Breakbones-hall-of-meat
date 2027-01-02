---
title: Levels in memory together hold one copy of a collision mesh
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [324b0c52, 6e8cca93, e25f6f95]
files: [src/core/collision_instanced.cpp, src/core/collision_instanced.h, src/core/level_collision.cpp, src/core/level_collision.h, src/core/async_package_loader.cpp, src/core/me_sp01.cpp, src/vita/me_main.cpp, tests/unit/test_level_collision.cpp]
games: [Mirror's Edge]
---
## Problem

At its fullest place chapter 2 holds 21 MB of cooked collision. 6.5 MB of that is the second, third or fourth copy of a mesh: the same crate, pipe or stair stands in several levels of one roof, and each level file carries it.

## Cause

A cooked level (ALC3) stores each mesh once, but only within its own file. A level was one block of memory, so nothing in it could belong to two levels.

## Change

Version 7 of the file keeps the vertices, nodes and triangles of a mesh together. Meshes below 4 kB stay in the front of the file, the others follow behind it, each with its own checksum in the front.

The loader takes the front as the block of the level. For each mesh behind it, it asks the list of its collision world (`CollisionMeshList`) for a resident one with the same hash, checksum and counts. Then it compares every byte while it reads, 64 kB at a time. If all are equal the level becomes one more owner of that mesh. If one differs it keeps its own copy. The list holds weak references only. The last level to leave frees the mesh, in any order of leaving, and each chapter has its own list.

The key of the file, up to 100 kB a level, is compared and no longer kept.

`own_meshes.flag` (`ME_OWN_MESHES=1` on the host) gives every level its own copies. The program prints it on its own line.

## Why it is safe

A hash alone never decides. A level cannot hold an address without owning the mesh behind it. A mesh enters the list only after its checksum and its geometry were checked, and nothing writes to it later. Finding a mesh and becoming its owner is one step, the lock of the weak reference, so the game can drop the last level while the loader asks. Triangle numbers, ranks and places stay in the level, so an answer names the same triangle as before.

## Proof

Host, one route of chapter 2 (30,600 frames, seed 2) and the three Flight routes (24,677 frames). The table of ticks and the hash of the skins are byte-equal to version 6, with the switch off and on.

`me_campaign_shared_meshes_keep_every_corner` loads the levels of all staged zones of chapters 1 and 2, drops them out of order, and compares the hash of all corners of each level with that of its cook.

| Case | Wrong program that turns it red |
| --- | --- |
| `alc3_levels_share_a_mesh_until_the_last_one_leaves` | a mesh that never dies; a user that is no owner |
| `alc3_two_chapters_share_no_mesh` | one list for the whole program |
| `alc3_a_mesh_of_the_same_name_with_other_bytes_stays_apart` | bytes not compared; the equal start of a differing mesh lost |
| `alc3_a_load_that_stops_leaves_the_shared_meshes_whole` | no checksum of a mesh |
| `alc3_the_last_owner_leaves_while_a_loader_asks` | see below |

The last case meets the moment 20,000 times. The same loop under the thread sanitizer reports nothing in 60,000 rounds. It reports a race without the lock of the list, and a crash with a plain pointer in place of the weak reference.

## Gain

**Host**

Equal options, packed clip keys, two passes each:

| | version 6 | shared |
| --- | --- | --- |
| Heap that stays, chapter 2, fullest place (JKfight) | 216.5 MB | 206.6 MB |
| Largest heap of a moment, chapter 2 (ChaseJK) | 219.9 MB | 209.8 MB |
| Heap that stays, chapter 1, fullest place (Avenue) | 204.2 MB | 203.6 MB |
| Collision of zone E8, chapter 2 (roofs) | 21.4 MB | 13.8 MB |
| Collision of zone E1, chapter 1 | 16.2 MB | 12.5 MB |
| Load of all 25 levels of E8 | 6.8 ms | 5.6 ms |
| Slowest single level of E8 | 1.57 ms | 1.38 ms |
| Longest unload of a level | below 1 µs | 4 µs |
| Largest block one level asks for, chapter 2 | 4.9 MB | 1.5 MB |
| Blocks for the collision of E8 | 76 | 799 |

A level whose meshes are all new loads up to 2 % slower. Levels below 40 µs lose 2 to 3 µs. The routes take the same time within the noise (13.5 and 13.6 s for the long Flight route, best of five).

**Vita**

Not measured.

## Limits and reuse

The length of an image that comes from a bundle must be the one in its header (`alc3_an_image_of_another_length_is_refused`). The bytes that a collision world reports hold every mesh as long as one level or a loader has it, whoever brought it (`alc3_the_world_counts_a_shared_mesh_while_it_stays`).

All collision of Mirror's Edge has to be cooked again. A file of version 5 or 6 stops with a line that says so.

The host cannot say what 700 more blocks of 4 to 500 kB do to the console's heap. Compare three things there, on the roofs of chapter 2 or at the Avenue, each with its own collision files:

1. The build before this change.
2. This build with `own_meshes.flag`: the many blocks without the sharing.
3. This build without the flag.

Read the largest free block and the longest unload of a level each time. If 2 is worse than 1, the blocks hurt. A larger `kSharedBytes` then lowers their number: the median shared mesh has 11 kB.
