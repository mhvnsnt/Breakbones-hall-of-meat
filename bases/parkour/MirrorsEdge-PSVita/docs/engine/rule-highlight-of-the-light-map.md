---
title: Put the highlight of the light map in the baked colour
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [a2d85f5b, 74648b4f]
files: [tools/me_diffuse_material.h, tools/me_material_states.h, tools/me_sp01_cook.cpp]
games: [Mirror's Edge]
---
## Problem
Metal, tiles, bricks and carpets were too dark beside the PC, and the black pipes of the service rooms too light.

## Cause
The base pass of the PC adds two colours under each of the three directions of a light map: DiffuseColor, and SpecularColor times
`max(0, reflection . direction) ^ (SpecularPower + 1)`. The cook never read SpecularColor. Many metals hold nearly all of their colour
there: the DiffuseColor of `M_PopePlatformMetal_01` is .009.
Also, each reflection became grey .18, whatever its cube picture shows, except for [the sky](rule-sky-reflection-colour.md).

## Change
- The baked image is DiffuseColor + SpecularColor x k. k is the mean of the term above over all views of a flat surface, each view with
  the weight of its pixels: .50 for a power of 4, .19 for 15, .15 for 20, .05 for 64. A material that names no power has 15.
- A reflection becomes the mean of its own cube picture over the same views.
- The pattern of SpecularColor stays where it has the coordinates of the colour. Elsewhere it gives its mean, so no image grows.
- Light without a direction (`LightingModel` other than Phong) has no highlight.
- An image stops at one, and colour plus highlight goes over it on half of the materials: the maintenance stair, 1.5 times its picture on
  the PC, was flat white on 78% of its texels. So each image is divided by what its own brightest texel needs, and the gain of the
  material (`SceneMaterial::diffuse_gain`, hundredths, at most 2.55) gives it back. A tint over one stays in its slot. A vertex-lit
  surface multiplies encoded colours: there the gain divides the code of the texel, not its light, or dark tones sink.
- `me_sp01_cook --no-highlights` gives the old images, for a comparison.

When SpecularColor depends only on facing, the cook integrates the product of that expression
and the three lobes. In tangent space the reflected direction has z = N.V. The weight over the
hemisphere is 2z dz dφ/(2π). Simpson integration in z resolves the narrow highlights at grazing
angles. A known view still evaluates the graph in that direction.

## Why it is safe
A baked colour and a field that the shader already multiplies: same meshes, draws and shaders, no work at run time. The gain costs
0.3 to 0.6 MB of images per zone, because two surfaces with different gains no longer share one. Before the gain: Texture memory of a zone: E0 32,518,656 to 32,478,336 bytes,
E2 40,766,752 to 40,666,656, E6 40,596,352 to 40,567,424, E7 37,195,696 to 37,084,864.

## Proof
- The compiled programs of the PC (`RefShaderCache-PC-D3D-SM3.upk`): 7,027 of the 14,350 pixel shaders with a light map have the three powers of
  the highlight and the three directions. The exponent 16 is the most frequent one, the others are the authored power plus one.
- 82 views beside the PC in E0, E2, E6 and E7, with the colour curve and the exposure of the PC. Mean gap, 0 to 1: .0512 to .0463.
  Mean difference with its sign: -.019 to -.008. Eighteen views of the end of Flight: .0380 to .0290.
- With the gain: .0460. Materials with texels over one: E0 362 to 18, E2 369 to 44. What is left is glass, surfaces that glow, and four
  materials over 2.55. The darkest tenth of the texels of the 56 most scaled images moves by .4 of 255 on average.
- `me_image_check` with the field of view of the captures, office and end of Flight: .112 and .125 before the highlights, .101 and .115
  with them, .095 and .113 with the gain.
- Black pipe .496 to .191 (PC .117). Corridor bricks: gap .030 to .013. Red bricks: .049 to .010.
- Unit test `me_material_graph_highlight_of_the_light_map_is_in_the_image`.
- The test `me_scene_stair_diffuse_matches_across_prologue_zones` changed with this rule. Before, it wanted a red tint on the red ceiling
  (`MI_ConcreteCeiling_01_Red`). That material has a grey SpecularColor with the power 5, and a red tint would take away its green and
  blue. Now the image holds both and the slot is white. The stair keeps its 1.5. The proof is the shaders of the PC above.
- Pixels at full white over the 82 views, of 15.9 million: 441,190 to 574,199. The PC has 722,639.
- With `--no-highlights` the scene and every image of E2 are the same bytes as before.

Two other values of k were tried on the same views and were worse: the median (.0494) and the mean of the square root (.0481).

In Convoy_Bac, draws of `S_Tower_01_s` on StaticMeshActor_2 read materials 57 and 58.
The specular terms are (4 × (1 − z)^7.5)^7 and (4 × (1 − z)^8.5)^5. Feeding 0.5 into the
multiply in place of each Fresnel gave highlights of 24.65 and 6.16. The integrated contributions
are 0.199709 and 0.020732. The dark joints use a separate material (59).
See `me_material_graph_fresnel_and_highlight_share_the_view` and `me_material_graph_convoy_tower_window_highlights`.

## Limits and reuse
- Five views of 82 get worse by more than .005. Two of them say nothing about this rule. `j15` (+.054): the glass door is open on the PC
  and shut in the cooked scene. `st1_b3` (+.026): the wall and the door, two materials, were both too light by the same factor of 1.23
  before the change. With the colour curve an exposure of 1.0 brings the door to .064, but not the walls: the exposure is not the
  whole cause. The wall has no blue in its DiffuseColor, yet the PC shows
  .27 of it; the highlight gives .10. `i06`, `i15` and `i18` lose .007 to .011: a baked colour cannot follow the view.
- The floor of the lobby, railings and brushed metal stay too dark: their highlight points at the windows.
- SP00 has its own cook (`me_cook_scene`) and does not change.
- Not seen on a console yet.
- `me_image_check` had no colour curve before 28 December 2026, so older gaps for E6 and E7 are not those of the screen. It has one with `--data`, and the haze.
