---
title: The sky domes are baked from their own graph, clouds and vertex gradient together
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [e5490578]
files: [tools/me_sky.h, tests/unit/test_me_scene.cpp]
games: [Mirror's Edge]
---
## Problem
MEASURED in host pictures of the first cook of chapter 5 (27 December 2026): the sky is made of vertical bands. The cook report said
`first texture sample diagnostic=unrepresentable-UV-or-value` for `L_Skydome.Skydomes.M_Skydome_Sunrise2`, in every zone.

## Cause
READ: `me_sky.h` bakes a dome into one HDR picture, for the three sky materials that it names. This one was not named, so it went to the baker
for walls and floors. That one gives up, and the cook then draws the cloud texture alone with the UV of the mesh.

READ in `Mall_p`: the graph has the form of the skies of Flight and of chapter 2,
`lerp(1.5 * clouds.rgb, (1, 0.9, 1.3) * VertexColor.rgb, clouds.a)`, with `T_morningClouds` at U and at V = (0.95 V - 0.25) * 3 - 1, clamped.
The time of its panner is a constant, so nothing moves. A second layer of clouds is in the file and is not connected.

Two things are new:
- The gradient is multiplied by a colour, not by one number.
- The seam of the mesh has no triangle from U 0.00684 to 0.00716. This hides the centre of one of the 2048 columns.

## Change
- The material is in the list of `is_baked_dome`.
- `Sunrise::vertex_gain` has three channels. One constant fills all three.
- A single column without a triangle gets the mean of the two beside it. Two such columns still stop the cook.

## Why it is safe
Nothing changes in `src`. The other domes have no empty column and give one constant, so their pictures do not change. A graph of another
form still stops the cook with its name.

## Proof
`me_scene_campaign_retail_billboards_and_domes` computes the graph at the centre of each triangle of the retail mesh, with numbers written by hand,
and compares it with the baked picture:

| Sky | Triangles | Largest difference |
|---|---|---|
| Flight, `M_Skydome_Sunrise_pre` | 2310 | 0.039 |
| Chapter 2, `M_Skydome_Sunrise_Steel` | 4768 and 160 of the cap | 0.047 |
| Chapter 5, `M_Skydome_Sunrise2` | 2310 | 0.030 |

The difference is the filter of the console on the blended picture. `me_scene_sunrise_interpolates_uv_triangles_and_linear_clouds` holds the three
gains and `me_scene_sunrise_fills_one_column_at_the_seam_and_no_more` the seam.

The older domes, baked with the code of before and of now: Oscar, Flight and Steel have the same bytes.

The 13 sets of chapter 5 cooked again (11 have a scene, L0 and L1 have none and do not change) and compared file by file with the first cook: one picture in the place of another, its row in
`materials.tsv` and `material-graph.tsv`, and the scene that names it. Host pictures from three places on the roofs show the clouds and the violet
of the gradient where the bands were.

## Gain
The sky of chapter 5 has its clouds and its colours.

## Limits and reuse
The picture is 2048 x 256 in RGB9E5, 2 MB, as for the other skies. No picture of the PC game was compared yet.
