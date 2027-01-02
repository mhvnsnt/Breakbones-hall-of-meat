---
title: A box asks the BSP tree of the level, not its faces
kind: rule
scope: engine
status: host-proven
commits: [c39c4940, bc66a562, 38222db1]
files: [src/core/bsp_check.cpp, src/core/bsp_check.h, src/core/collision_solids.cpp, src/core/collision_solids.h, src/core/collision_instanced.h, src/core/mesh.cpp, tests/unit/test_bsp_check.cpp, tests/unit/test_level_collision.cpp]
games: [Mirror's Edge]
---
## Problem
Near walls and floors made of BSP a box passed or stopped where the PC does the opposite.

## Cause
`UModel::LineCheck` (0x00f0c3b0) walks the tree of the level. Each solid leaf has a hull: a list of planes and its bounds
(`LeafHulls`). A box is clipped against that hull (0x00f0b460), and a start inside is not a contact of its own. We kept only the
faces of the BSP, so a box in a wall was held by a face, and the inner planes of a hull were missing.

## Change
- The cook keeps the nodes and the leaf hulls of each level (ALC3 version 5, now [version 6](format-collision-materials.md)).
- `alc3::bsp_box` walks them, `box_bsp_check` is the clip, `box_bsp_time` the pull-back at the end (0x00f0c8e4).
- Nodes with the flags 0x21 do not divide solid from open, as on the PC.
- It had the off switch `ME_BSP_TRIANGLES`, which is gone: [a level needs its solids](rule-level-needs-its-solids.md).

## Why it is safe
The section is checked when it is loaded: children, leaves and planes out of range, or two ways from the root to one node,
refuse the file. Nodes that no way from the root reaches may point where they like. MEASURED over the 633 levels of the campaign:
two have such spare nodes, `Cranes_Off_Art` (6 of 12) and `Cranes_Off_Outside` (3 of 34), and the first check refused both. The
largest tree has 1,941 nodes, the format holds 32,767.

## Proof
MEASURED, function bench, Escape_Off, 700 boxes near faces, the BSP alone (Escape_R1 has almost none near its faces):

| Question | With the switch | Now |
|---|---|---|
| a move | 83 differ, 45 of them walls that we did not meet | 0, all the same bits |
| any contact (0x200) | 187 differ, 114 of them contacts of ours alone | 0, all the same bits |

`alc3_spare_nodes_of_a_tree_do_not_refuse_the_level` is red with the first check. `alc3_box_asks_the_tree_of_a_level_not_its_faces` and `bsp_box_check_answers_as_the_pc` need no game data.

## Limits and reuse
- A new cook is needed, see [the hulls](rule-box-meets-hulls-of-the-package.md).
- A line has its own walk, see [lines](rule-line-meets-solids.md).
