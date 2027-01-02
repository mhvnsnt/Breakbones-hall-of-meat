---
title: Split the static scene in clusters with simpler versions for far away
kind: perf
scope: engine
status: host-proven
commits: [e7bbdfc4, 902f44a5, 3691278c, e1cb7621, ba629927, cfb4135e, 196421e7, c0365802]
files: [src/vita/scene_lod.h, src/vita/scene_lod.cpp, src/vita/scene_lod_stream.h, src/vita/scene_lod_stream.cpp, tools/scene_lod_build.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
PC and Xbox levels draw too many triangles and too many separate objects for the Vita: 802,283 triangles in 788 draws
for one view of Alice W1.

## Cause
UE3 culls and simplifies per mesh actor. Large meshes are never partly culled, many have no LOD in the game data, and
each actor costs at least one draw.

## Change
Offline, `tools/scene_lod_build.cpp` cuts the static scene in cells of 2,048 units and makes two simpler index lists
(targets 50 % and 20 %) with meshoptimizer. **Vertices are never changed**: only indices are stored (`.vsl` file).
At run time:
- a cluster outside of the view is skipped; the others choose a level from the projected error in pixels, with a 20 %
  dead band;
- clusters with the same material and light map are drawn together;
- indices are 16 bits, relative to a window of 65,536 vertices;
- the new index list is written in slices of 128 KiB per frame. A cluster that enters the view is always written
  first; refinements wait;
- small clusters far away are dropped (`cull_pixels`), and tiny camera moves do not start a new selection.

## Why it is safe
Points shared between draws and cell borders are locked, so no crack appears. Moving and blended objects keep the
exact mesh. The file holds the SHA-256 of its scene. The index buffer is written only after the GPU is done with it.

## Proof
Unit tests compare the triangles of each grouping with the source, turn the camera fast, and check that a visible
cluster is never missing (196421e7 fixed black squares caused by that). Host images: 59.2 to 65.7 dB PSNR.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Alice W1 view 0 | 802,283 -> 370,792 triangles, 788 -> 131 draws | not measured in isolation |
| Same, index memory with 16 bits | 20,434,152 -> 10,217,076 bytes | [LOD_GROUPING.md](../LOD_GROUPING.md) quotes 3 ms less vertex and 12.5 ms less fragment completion time; log not found |

## Limits and reuse
Off by default for Alice, always on for Mirror's Edge (`src/vita/me_main.cpp`), so the "defaults to 0" of
[SCENE_LOD.md](../SCENE_LOD.md) is true only for the first. The limits in pixels and units were chosen by eye.
Simplified geometry is a visible difference with the original; keep `enabled = false` for reference images.
