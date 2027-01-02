---
title: Blend the wire fence, and put its fade over distance into the mips
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [ab312711]
files: [tools/me_diffuse_material.h, tools/me_wire_mesh.h, tools/me_sp01_cook.cpp, tests/unit/test_me_wire_mesh.cpp, tests/unit/test_me_material_graph.cpp, tools/cook_check/known.tsv, tools/image_check/flight_end_exceptions.tsv]
games: [Mirror's Edge]
---
## Problem
The high wire fences (`M_TestFence_01`, `MI_TestFence_01`), like the one by the lift at the end of Flight, turned into
dots from 450 units on and were gone at 700. On the PC they stay a mesh.

## Cause
The PC does not cut this material out, it blends it. Its opacity goes from one pattern to the same pattern twice as large,
between 467 and 1133 units from the eye (`PixelDepth`). The port could not compile `PixelDepth`, so it cut out the fine
pattern. The wire covers a fifth of the surface, so no smaller mip reaches the threshold: with a cutout there is no right
answer here.

## Change
All in the scene cook. No shader, and nothing in `src`.

- **Rule.** A material that `resolve_material` turns into a cutout although its base material is translucent, and whose
  graph reads the distance to the eye. It is compiled as translucent and keeps its light map and its real sides.
- **Fade in the mips.** The image is one turn of the coarse pattern, which is two of the fine one. The console picks a mip
  by the distance too, so each mip gets the look of the PC at the distance where its texels are as large as the pixels
  (960 pixels for 90 degrees). The length of a turn comes from the mesh, rounded to a power of two, so that all fences
  share one image.
- **Stain.** The graph also has a dirt layer thirty times slower. It keeps its mean, as in other tiled materials.
- **One draw for a straight fence.** Blended draws are sorted one by one and never batched. Panels of one level that
  touch and lie in one plane share a draw, so nothing can stand between them. See `me_wire_mesh.h`. Panels with a light
  map in an atlas stay alone: 8 at most in a zone.

## Why it is safe
- Barbed wire is already a lit translucent surface: the program and the state exist.
- The panels have both faces in the mesh, so one-sided drawing shows them from both sides, checked at 26 cameras in E0,
  E4, E6 and E8.
- Scenery only: collision comes from other files. Triangles per zone are equal before and after.

## Proof
Share of the fence by the lift that hides what is behind it, at 640 by 360. On the PC it is 0.204 at every distance.

| Distance | 80 | 150 | 300 | 450 | 600 | 700 | 850 |
|---|---:|---:|---:|---:|---:|---:|---:|
| Before | .205 | .203 | .194 | .106 | .023 | 0 | 0 |
| After | .200 | .202 | .199 | .197 | .197 | .193 | .192 |

- Two recorded views of the PC game show the same mesh, with the same size of the pattern near and far.
- `me_material_graph_fade_over_distance_goes_into_the_mips`, `me_wire_mesh_*`.
- `image_check`: no red, one new row. In the white room the wire of the PC is paler over a floor that is brighter than
  white, because the PC blends before its colour curve. The light and the pattern are the same.

## Gain
Picture only. The cost for a whole zone, visible or not:

| Zone | Fence draws | Batches of the zone | Texture memory |
|---|---:|---:|---:|
| E0 | 5 to 18 | 955 to 968 | 0 |
| E2, E3 | 1 to 4 | +3 | 0 |
| E4, E5 | 6 to 32 | +26 | 0 |
| E6 | 6 to 30 | 1031 to 1055 | 0 |
| E7 | none | 0 | 0 |
| E8 | 5 to 15 | 1474 to 1484 | +22 KB |
| Edge | | +19 | -256 KB |

The pixels are the same as before. They were tested one by one, now they are blended.

## Limits and reuse
Not timed on the console. A fence seen at a low angle takes a smaller mip, so it shows the coarse pattern earlier than the
PC. Any pattern that a material changes with `PixelDepth` can use `fade_mips()`.
