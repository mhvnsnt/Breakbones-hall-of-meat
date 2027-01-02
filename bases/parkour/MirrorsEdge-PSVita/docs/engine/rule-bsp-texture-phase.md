---
title: A BSP triangle may only move by whole repeats of its own texture
kind: rule
scope: engine
status: host-proven
commits: [3a3f2750]
files: [src/core/mesh.cpp, src/core/mesh.h, src/host/amr_meshes.cpp, tools/me_sp01_cook.cpp, tools/me_cook_scene.cpp]
games: [Mirror's Edge, Alice]
---
## Problem
In the last corridor of Flight the red band at the foot of the walls was on top, and moved from wall to wall.

## Cause
BSP texture coordinates are world projections and can reach the hundreds, too large for the half floats of a vertex. The
loader made them small by removing whole UV units from each triangle. That is invisible only when the texture repeats once
per unit. The paint mask of this wall tiles by 0.19: it repeats every 5.26 units, so each triangle got its own phase.

## Change
| | Before | Now |
|---|---|---|
| Loader | removes whole units from each triangle | keeps the authored coordinate |
| Cook | multiplies by the tiling of the material | multiplies, then removes whole repeats (`bsp_uv_shift`) |

A caller with one repeat per unit calls `shift_bsp_uv`, which gives the old values (`amr_meshes.cpp`, Alice).

## Why it is safe
BSP triangles share no vertex, so each one can move alone. After the tiling, one repeat is exactly 1, and the stored
values stay as small as before.

## Proof
Unit test `mesh_bsp_uv_keeps_the_phase_of_a_slow_texture`. With only the mask baked, the cooked corridor was the PC one
upside down; with this change the band has the height of the PC capture in five views of the corridor.

## Limits and reuse
Alice keeps the old behaviour, and its cook never looked at BSP materials with a tiling that is not whole. Light map
coordinates never move: they address a private rectangle.
