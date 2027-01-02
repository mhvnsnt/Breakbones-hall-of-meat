---
title: Bake a material graph over the period of its slowest layer
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [3a3f2750, 6ce97013, 75efa42f, eb14b9f5d]
files: [tools/me_diffuse_material.h, tools/me_sp01_cook.cpp, tests/unit/test_me_material_graph.cpp, tools/cook_check/known.tsv]
games: [Mirror's Edge]
---
## Problem
Walls lost their paint, floors showed stretched blocks, black pipes were white and blue statues were grey.

## Cause
The console draws one colour texture with one UV, so the cook evaluates the material graph into one image. Three kinds of
graph were not handled:

| Graph | What the cook did |
|---|---|
| A layer that repeats less than once per UV unit | baked one unit: a fifth of the paint mask, stretched over the wall |
| A second UV on a surface without a mesh (BSP) | dropped the graph and took one of its textures |
| Runner Vision parameters | did not translate the graph, took its first texture, and said nothing |

## Change
The unresolved engine import `EngineMaterials.RemoveSurfaceMaterial` has no master graph to follow.
Bake its constant black emission and omit the lightmap. Match the full import path so other missing masters
keep their diagnostic.

- The image covers the period of the slowest layer. The other layers make a whole number of turns in it, at most 6% off
  their true rate. An axis along which nothing changes stays one unit long.
- A layer on another UV of a mesh becomes its mean colour: its tint stays, its pattern is lost. A BSP surface has
  [one coordinate](rule-bsp-one-coordinate.md), so nothing is lost there for that reason.
- A stain that is slow both ways would need up to 64 times the texels. It becomes its mean colour too, so the detail
  under it stays sharp and the memory stays low.
- Runner Vision graphs are translated with the vision off. The game still adds it at run time.
- The report says `averaged-second-UV`, `averaged-slow-layer` and `not-a-colour` (a normal map, a mask or an occlusion
  map drawn as a colour), so the [cook check](../../tools/cook_check/README.md) stops on a new case.

## Why it is safe
A graph whose layers all repeat a whole number of times takes the old path. A cutout that needs two UVs is still refused.

## Proof
The two `me_material_graph_remove_surface` tests check the bake, an unrelated import and the three level
packages. The 33 matching BSP surfaces in Escape_Off produce 230 draws in each of E2 and E3. Boat_Bac
adds four draws in E0, E3, E4, E5 and E6 and Boat_Deck adds 228 in E0, E3 and E4. In all seven scene files
the draws have black tint, texture index -1 and lightmap index -1.

Unit tests `me_material_graph_slow_mask_is_baked_over_its_own_period`, `..._second_uv_is_averaged_without_a_chart`,
`..._runner_vision_keeps_the_authored_paint`, `..._names_a_texture_that_is_not_a_colour`. Captures of the PC game, see the
numbers in [tools/image_check](../../tools/image_check/README.md).

### A separate texture mask for emissive light

In `Boat_Cont-PDeck_Spt` the diffuse graph of material 1479 mixes UV1 and UV2. Its emissive pin
multiplies the blue of sample 1956 on UV1 by constant 1690. Applying the fitted scalar 1.1875 to every
lightmap texel raised even the black parts of the mask. For this graph shape on opaque atlas-lit meshes,
cook the diffuse and the independent emissive draw separately. The second draw reuses the geometry
and the existing added-light path. No lightmap illuminates that draw. The colour comes from the graph.
The cook rejects a failed split.

`me_material_graph_trailer_emission_is_independent_of_lightmap` evaluates the real graph with the mask
off and on. A local SP07 E1 host cook added 13 draws, 3,707 triangles, 11,048 texture bytes and no
additional static CDRAM allocation. The checkpoint wall on draw 88 still uses lightmap 8.
Final exposure, mip detail and the cost of the extra draws on hardware remain unverified.

## Limits and reuse
An image is at most 1024 texels long, so a wall with a slow mask has fewer texels per brick. Any UE3 game with layered
materials has these cases.
