---
title: Read the texts and the clusters of a display level in one block each
kind: perf
scope: engine
status: host-proven
commits: [c166aaeb]
files: [src/vita/level_resident.cpp, src/vita/level_resident.h, src/vita/scene_lod_stream.cpp, src/vita/scene_lod_stream.h, src/vita/me_main.cpp, tests/unit/test_scene_tables.cpp]
games: [Mirror's Edge]
---
## Problem
The thread that reads the display half of a level shares the heap with the game thread. For `Escape_R1` it allocated 3,024
times and freed 1,758 times. The game thread freed 1,426 pieces in the tick that takes the level away.

## Cause
Each name of a material and each path of a mover was a string of its own. Each group of clusters grew a list of its members
one by one, and a list of draws and one of centres for the single draw that nearly all groups have.

## Change
- `LevelTexts` keeps the texts of a level in one block. The bind copies them from there into the scene.
- The groups share one list of members. A group is a part of it, and the split of large groups sorts and cuts in place.
- A group holds its first draw itself. Only further draws need memory.

## Why it is safe
The order of members, groups and draws is the same, and so is every text that the scene gets. A stream can no longer be
copied, only moved, since its groups point into its list.

## Proof
`scene_levels_read_in_blocks_are_the_same` reads each zone of the Flight both ways: the same materials and movers, and for 24
views in each zone the same draws, centres, choices and bytes of indices. Two packs, 85,402 and 83,364 draws.

## Gain
| Host | Reader, new | Reader, free | Taken away, free on the game thread |
| --- | --- | --- | --- |
| `Escape_R1` | 3,024 to 381 | 1,758 to 227 | 1,426 to 314 |
| `Escape_R1_Art` | 684 to 49 | 381 to 23 | 359 to 82 |
| `Escape_R1_Spt` | 463 to 28 | 136 to 10 | 344 to 35 |
| `Escape_R1-R2_Slc` | 580 to 57 | 348 to 28 | 282 to 79 |

Vita: not measured.

## Limits and reuse
`display_apart.flag` (host: `ME_DISPLAY_APART`) brings back the old way. The bind still makes one string per text of the scene.
