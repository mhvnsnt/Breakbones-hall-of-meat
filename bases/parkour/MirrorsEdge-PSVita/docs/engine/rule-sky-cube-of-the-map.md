---
title: A reflection of the outdoors shows the sky cube of its own map
kind: rule
scope: engine
status: host-proven
commits: [49b680028]
files: [tools/me_diffuse_material.h, tools/me_sp01_cook.cpp, tests/unit/test_me_material_graph.cpp]
games: [Mirror's Edge]
---
## Problem
Glass, metal and far facades add the mean of a cube picture to their colour. All chapters used the same mean, a light blue. The two
night chapters had the reflection of a blue day.

## Cause
The cook read the cube that the material names, `CM_GenericOutdoors`. This picture is only a stand-in of 32 x 32. The PC program
does not draw with it (READ):
- 0x00ecd751 takes `WorldInfo.CubeMapOverride` of the main map for each frame.
- 0x00e9fd24 marks each cube with "CM_GenericOutdoor" in its name.
- 0x00f7ba29 puts the cube of the map in the place of a marked one, if the map has one.

## Change
`shown_cube` in the material compiler, with the cube of the map in its settings. The scene cook reads it from the `WorldInfo` that it
cooks and prints it. A cube of a room (`CM_GenericIndoors`) has no mark and stays.

## Why it is safe
- A material shared by several maps takes the value of each. The compiled materials belong to one zone, and a baked picture has the
  digest of its content as its name, so two maps never share a picture that differs.
- A map without a cube of its own keeps the stand-in.

## Proof
- `me_material_graph_outdoor_cube_is_the_one_of_the_map`, one material for two maps: red without the rule (2 checks), green with it.
- Six far facades of Flight in the cooked scenes have the tint that the cube of Escape_p gives, `CM_SP01B` (0x00ecd751, 0x00e9fd24,
  0x00f7ba29): `me_material_graph_facades_are_grey_paint_under_the_sky` computes it, `me_material_graph_flight_readback_and_budget` reads
  it back within .3 of a code. A picture for the sRGB sampler has other codes
  ([texture transfer](format-texture-transfer.md)), so both cases compare it with the exact codes of the same light.
- MEASURED on the retail packages, the mean that the cook takes (linear red, green, blue). The stand-in is .293 .357 .583.

| Chapter | Mean | Materials | Their instances | Placed meshes that draw one |
|---|---|---|---|---|
| Prologue | .174 .212 .346 | 84 | 52 | 359 of 2396 |
| 1 Flight / The Edge | .319 .301 .365 / .334 .378 .547 | 129 | 99 | 1585 of 12593 |
| 2 | .261 .289 .348 | 97 | 69 | 1123 of 11327 |
| 3 | .255 .302 .483 | 103 | 79 | 861 of 9718 |
| 4 | .489 .468 .389 | 86 | 85 | 723 of 9969 |
| 5 | .328 .336 .437 | 96 | 96 | 718 of 7645 |
| 6 | .465 .469 .489 | 94 | 77 | 481 of 8892 |
| 7 | .023 .049 .104 | 53 | 24 | 320 of 8262 |
| 8 | .255 .302 .483 | 89 | 72 | 1448 of 6644 |
| 9 | .030 .073 .101 | 79 | 51 | 1056 of 10806 |

  A material counts when one of its nodes names the cube, even if a switch turns that node off. So the counts are an upper bound.
- The tower and the panes of the footbridge of Flight, PC / before / after at one camera: the blue veil on the panes and on the tower is
  gone. Blue minus red over the pixels that change, in codes, PC / before / after: -12 / +7 / -4 on the footbridge, -18 / -10 / -23 to
  the east, -13 / +17 / +3 to the west. The picture is of the host. In the west picture of the PC one pane is broken, so its
  brightness is no measure. Night chapters were computed, not seen. Not played, not seen on the console.

## Limits and reuse
No code in the frame and no memory. The scenes must be cooked again. The glass of the helicopter is baked once for all chapters and
still has the stand-in. The mean has no direction: the picture of the city in the glass is a different work.
