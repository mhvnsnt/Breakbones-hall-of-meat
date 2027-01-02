---
title: A body that stands in a level is cooked to fit the row that draws it
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [de1492d3, b368acb0, 141b4cdb, b8ec5bb23]
files: [tools/me_cook_characters.cpp, tools/deploy/recipes/complete.py, tools/me_auto_player.cpp, tests/tool/test_release_complete.py, src/vita/me_sp01_vita.cpp, tests/unit/test_me_cast_clip.cpp, tests/tool/test_cast_campaign.py]
games: [Mirror's Edge]
---
## Problem
The three hidden bags of chapter 2 were not drawn, and neither were the two torn cloths of a crane. The files were cooked and the package held
them. Only the log said "too large for a prop row".
Three cars in the convoy were absent from the list altogether. A placed actor can start hidden and become visible later.

## Cause
A shared prop row holds kPropVertices, 1,200 vertices. The old cook dropped a hidden actor when the reduction could not reach that limit. The bag of the game has 3,235 and the cloth
1,681. No placed body of chapter 1 is larger than its row. Its hidden bags are static meshes and come with the scene.

## Change
- `me_cook_characters --cast` simplifies a placed body until it fits. Vertices with one place, one texture coordinate and normals within 60
  degrees become one first. Then meshopt_simplify takes triangles, each section in proportion.
- If the reduction fails, cook the original mesh of a placed actor. Allocate a row for each such actor at the end of the prop table,
  and size the row for that mesh. The ordinary rows stay at the front. Two actors can share a file and still move independently.
- `complete.py` checks the files and the number of dedicated rows. A factory must still fit a shared row because the number of
  instances is unknown at load time.
- `me_auto_player` says `not drawn` with the frame, the actor and the reason when it draws the characters.

## Why it is safe
The existing reductions and skeleton checks still apply. The level and export identify each placed actor. Loading the chapter
reserves the palettes and the vertex budget before the actor becomes visible. Ship the new list with the matching runtime.

## Proof
| Body | Vertices | Triangles |
|---|---|---|
| Bag.SK_Bag | 3,235 to 1,169 | 3,473 to 865 |
| P_Cloth.Meshes.Crane_Square_Tearing_high | 1,681 to 1,193 | 3,200 to 2,284 |

Play of chapter 2 on the host from Canals_checkpoint_2, seed 1, 5,182 ticks. With the cook of 22 December the player names 8 things: the three
bags, the two cloths, the SWAT helicopter, its gunner and the marksman. With the cook of today it names none.
A play from Container_cp1 to Boss_checkpoint1, 21,240 ticks, names none either. The machine gun of the gunner, which the cook leaves out on
purpose, is the only line in the other parts of the chapter.

The check of complete.py names both bodies in the old folder and nothing in the new one or in chapter 1.
Flight cooked with the reduction and without it: every file is equal.

A recook of 79 zone tables from Flight through chapter 9 restored five actors. Chapter 3 gained a helicopter, chapter 7
a pistol, and chapter 8 a sedan and two police cars. The 398 existing mesh and animation files stayed byte-identical.
On the host from Atrium_soft_cp, seed 1, the three cars first occupied distinct rows at ticks 21, 42 and 61.
`me_cast_hidden_convoy_cars_have_separate_rows` also puts all three in view in one capture.

## Limits and reuse
There are 40 prop rows in all. Chapter 8 now reserves three, leaving 37 shared. Check the peak simultaneous use and graphics
memory on the console when adding more.
How the lighter bag looks close up is not compared with the PC. The number 1,200 stands in the cook, in complete.py and in
vita/me_sp01_vita.h: change the three together.
