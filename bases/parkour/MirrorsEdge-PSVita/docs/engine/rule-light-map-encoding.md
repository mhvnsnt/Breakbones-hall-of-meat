---
title: How the two games store directional light maps
kind: rule
scope: engine
status: host-proven
commits: [aa7660c1, 1b0d4e95, 96620cff, dac2f28e]
files: [tools/me_lightmaps.h, src/host/irradiance_bake.cpp, src/vita/lightmap_math.h, tests/unit/test_me_spread_layer.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Walls in shade received three to six times too much light, while bright walls looked right.

## Cause
A UE3 light map is not one colour picture. It is several planes with a scale each, and the encoding changes with the
game. The shader code alone is not enough: the texture sampler may decode sRGB by itself.

## Change
| | Alice (Xbox 360) | Mirror's Edge (PC) |
|---|---|---|
| Planes | average colour, and three intensities, one per direction | three colours, one per direction |
| Encoding | linear (`SRGB` false) | sRGB, decoded by the sampler |
| Light on vertices | not covered here | packed colours, power 2.2 in the vertex shader |

For a flat normal, each of the three directions has a weight of 1/3. For Alice the light is colour x (sum of the three
intensities x scale / 3); for Mirror's Edge it is the sum of the three planes / 3. The cook computes this and stores one
light map in `RGB9E5` (high range, 4 bytes per texel), so the console reads one texture instead of three.

For a mesh in Mirror's Edge the usual source is the second mip. A face narrower than a single original
texel can still contain the centre of one column or row. The cook checks whether halving loses that centre.
The connected UV island must be narrower than one reduced texel and the face must span at least
two sample centres in the other direction. The test averages the largest channel of decoded linear
irradiance along each original column. The face must be below white on average and its neighbour
in the same 2 by 2 block above white. The end caps can be shaded on both sides.
The cook copies just that island from all three original planes, including both bilinear taps and a
gutter. It places this rectangle alongside the reduced chart and moves the island's light UV through
the inverse of the existing page transform. Other islands share the same binding and keep their UVs.
Crops that need further decimation, explicit plane limits and stains retain their existing behaviour.
The runtime still reads a single packed texture.

## Why it is safe
Scales are kept as exact floats for each chart. Sums are done after decoding, in linear light.

## Proof
Alice: shaders captured from the recompiled game. Mirror's Edge: state of the samplers in the running PC game, sRGB on
in all 2,844 light map bindings of five frames (96620cff).

In Flight E7 the central strip of `S_C_02_01_F` on `StaticMeshActor_1291` is opaque and 10.578 units wide.
At 640 by 360 from (13500, 53100, 2700) it covers about 0.44 pixel. Draw 1093 owns both (162,165) and
(163,165). Their red irradiances were 0.186 and 0.667. The strip spans texel centres 626.94 through 627.75
in the source atlas. At half size it falls between columns, from 313.22 through 313.63. Nine readings down
the centre of the strip average 0.165 in linear red at mip 0 and 0.585 at mip 1. After recooking, the
two pixels read 0.186 and 0.204 at the same depths. Texture and index storage in E7 remains 40,632,320
bytes. Keeping mip 0 for every narrow triangle was rejected because it expanded unrelated charts.
`me_light_pages_keep_the_only_column_of_a_thin_surface` checks both axes and a neighbouring strip
that keeps its column at half size. It covers shared shadow at the ends and a pair wholly below white.

## Limits and reuse
Normal maps are lost: the picture is exact only for a flat normal. For a new game, read the sampler state in the running
game first. Detail: [LIGHTING.md](../LIGHTING.md).
A mesh can tile its light channel and read far outside its own chart: `S_SP09_ElevatorTower_02`
covers 8 by 35 charts. The cook keeps all of it with fewer texels (`ChartAxis`, unit test
`me_transfer_light_chart_axis_keeps_every_sampled_texel`). It wraps there, the default texture
address; the result was not compared with the PC game.
