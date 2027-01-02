---
title: A box meets the hulls and boxes of the package as whole solids
kind: rule
scope: engine
status: host-proven
commits: [2ba09732, d9e9e9a2, fe2d551f, 5cfff503, 200a8eda, bc66a562, b6c14b16, 07c57a7d, eb120bd6]
files: [src/core/hull_check.cpp, src/core/hull_check.h, src/core/pc_placement.cpp, src/core/pc_placement.h, src/core/collision.cpp, src/core/collision_instanced.h, src/core/collision_solids.cpp, src/core/mesh.cpp, tests/unit/test_hull_check.cpp, tests/unit/test_collision.cpp]
games: [Mirror's Edge]
---
## Problem
We swept the box of a body against each triangle of a hull. Where two sides meet, near an edge, and for a start inside, the
triangles cannot give the answer of the whole. More than half of the moves near a mesh ended with another contact than on the PC.

## Cause
`FKAggregateGeom::LineCheck` (0x00dd3a30) asks each convex element once (0x00dd2000), with the points, the directions of the faces
and the directions of the edges that the package stores, and each box element (0x00dcfb80). The box is taken into the space of
the hull with the inverse of the matrix of the component. That inverse is an estimate, and its last bits decide a close start.

## Change
- `box_hull_check` and `box_element_check` are those two functions, `PcHullSpace` is the way in and out of the space of the hull.
- The cook keeps points, faces, edges and bounds of each hull with the bits of the package (ALC3 version 5, now [version 6](format-collision-materials.md)).
- A hull is left out when the box misses its bounds by more than .1 (0x00dd4071).
- Box elements count only when the scale is the same along the three axes (0x00dd450a).
- It had the off switch `ME_HULL_TRIANGLES`, which is gone: [a level needs its solids](rule-level-needs-its-solids.md).

## Why it is safe
A hull the cook does not know stays with its triangles. Alice does not have these lists and is as before.

## Proof
MEASURED with the function bench, which runs the PC program beside ours (`tools/pc_function_bench/sweep`). 700 moves near faces in
each of Escape_Off and Escape_R1. Another answer than the PC:

| Asked alone | With the switch, Off / R1 | Now, Off / R1 |
|---|---|---|
| a mesh by its hulls, 605 / 603 | 331 / 317 | 0 / 0 |
| a mesh with box elements, 86 / 84 | 55 / 53 | 0 / 0 |
| a blocking volume, 9 / 13 | 1 / 2 | 0 / 0 |

- Now all these answers have the same bits: time, place and normal.
- `collision_pawn_move_meets_a_hull_like_the_pc` compares 40,000 moves in a level with the function, bit by bit.

## Limits and reuse
- A NEW COOK IS NEEDED. The program refuses collision of version 3 with the line "cook the chapter again". It does not fall back to
  triangles.
- A brush that is bent, balls, and capsules stay with triangles. Escape_Off and Escape_R1 have no ball and no capsule.
- Moving brushes still answer by triangles.
- [The top of a hull](rule-hull-top-is-not-its-side.md) and [the nearer side](rule-box-leaves-hull-by-nearer-side.md) are now
  parts of the one function. Their older code is only used for hulls without lists.
