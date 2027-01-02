---
title: Keep the mask of a cutout straight, so that thin wires stay at a distance
kind: rule
scope: engine
status: host-proven
commits: [ab312711]
files: [tools/me_diffuse_material.h, tools/me_sp01_cook.cpp, tests/unit/test_me_wire_mesh.cpp]
games: [Mirror's Edge]
---
## Problem
Grilles, wire meshes, leaves and catwalks lost their thin parts with distance: they broke into dots, then disappeared.
On the PC they keep the same share of opaque pixels.

## Cause
The console program drops a pixel when its alpha is under one half. The PC tests against `OpacityMaskClipValue`, mostly
one third. The cook moved that threshold to one half with a curve of two pieces that bends at the threshold. The smaller
mips, the texture filter and the blend of two mips are all means, and the mean of a bent mask is not the bent mean. A wire
that covers a third of a texel passes on the PC and fell under one half here.

## Change
`cutout_alpha()` is one straight line: `0.5 + (mask - clip) * 0.5 / max(clip, 1 - clip)`. A line and a mean can change
places, so each mip, filtered or not, passes the test exactly where the mask of the PC passes its own. The baked material
graphs and the copied masks both use it. No shader, format or size changes.

## Why it is safe
The first mip gives the same edge as before at the texels, and between two texels the edge of the PC. No edge gets
thicker than on the PC. Alpha keeps its full range, so BC2 and BC3 lose no step that matters at one half.

## Proof
- `me_cutout_keeps_the_share_of_a_wire_in_every_mip`: a made-up net, red on the old curve (the last mips keep nothing
  instead of everything).
- The share of the surface that stays visible, mip by mip, for the 39 masked materials of Flight with a single mask on
  the PC, compared with the mips of the PC: the mean distance goes from 0.070 to 0.011.

| Material | PC | Before | After |
|---|---|---|---|
| `MI_InteriorFence_01_Tile_D` | .39 .45 .57 .50 1 1 | .36 .40 .24 0 0 0 | .41 .45 .57 .75 1 1 |
| bushes | .35 .38 .40 .41 .38 | .33 .33 .32 .24 .14 | .35 .38 .40 .41 .38 |

- `image_check` for the end and the office of Flight, `cook_check` for Flight and Edge: no red.

## Gain
Picture only. Same sizes, same draws, same programs.

## Limits and reuse
`tools/me_cook_scene.cpp` has its own copy of the old curve for Alice. It was left alone, because no picture of that game
was compared. The same line is right there.
