---
title: Reverse the triangles of meshes placed with a negative scale
kind: rule
scope: engine
status: host-proven
commits: [d34e8cb5]
files: [src/host/amr_meshes.cpp, tools/me_cook_scene.cpp, tools/me_sp01_cook.cpp, src/vita/render.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Some walls and props were seen from the inside, or disappeared, once hidden faces were removed.

## Cause
Level designers mirror meshes with a negative `DrawScale3D`. This reverses the order of the corners. BSP surfaces also
have the other order than meshes.

## Change
The cook computes the determinant of each placement. If it is negative, it exchanges two indices in every triangle. BSP
polygons are written in the reverse order. The GPU then uses one culling mode for the whole scene.

## Why it is safe
Only indices change; positions, normals and light map coordinates stay. Two-sided materials are not culled.

## Proof
Unit test `me_sp00_bsp_material_winding_and_lightmap_bindings`; render trace; 900 gameplay rows unchanged.

## Limits and reuse
For every UE3 game. A mover whose scale becomes negative at run time is not handled.
