---
title: Keep water samplers local to each scene and apply Matinee opacity to both passes
kind: rule
scope: game
status: host-proven
commits: [fd2c21c5, 6d0dbb5b, 4b0efc459, 0a822ed458]
files: [tests/tool/test_water_transfer.py, src/vita/level_resident.cpp, src/vita/me_scene_material.h, src/vita/render.cpp, src/vita/render.h, src/vita/render_surfaces.cpp, src/vita/scene_app.cpp, src/vita/scene_batch.cpp, src/vita/scene_batch.h, src/vita/scene_file.cpp, src/vita/scene_file.h, src/vita/scene_materials.h, src/vita/surface_effect.h, src/vita/water_sheet.h, tools/me_image_check.h, tools/me_material_states.h, tools/me_path_view.h, tools/me_sp01_cook.cpp, tools/me_water_sheet.h, tools/scene_chunk_cook.h, shaders/tex_water_v.cg, shaders/tex_water_f.cg, shaders/tex_water_distort_f.cg, tests/unit/test_me_opacity_track.cpp, tests/unit/test_shader_stage.cpp, tests/tool/test_release_complete.py, tools/deploy/recipes/chapter-cook.sh, tests/unit/test_scene_chunk_cook.cpp]
games: [Mirror's Edge]
---
## Problem

The drain curtain needs all five textures after a level split and the valve must stop both colour and distortion.

## Cause

The material samples five images with six sets of panning coordinates. A single baked image loses the relative motion.
Matinee updates a scalar on the material instance. The split also gives each level a new texture table.
Copying the zone indices inside `@water1` can select an unrelated file even when an index is in range.

## Change

With `--water-layers`, the cooker checks the material resource and three SM3 hashes, then stores five image indices,
the colour and the six panners. Batching preserves both UV sets and the normal. `Extract::append` remaps the base
texture and every water image through one table for the material and its alternate looks. Loading resolves the
local indices to resident slots. The opacity look names the new material slot, and each snapshot applies its final
scalar to coverage in the colour and distortion passes. Both bind the four mask transforms to the vertex stage. The distortion
fragment reads E, C, B and A from TEXCOORD4 through TEXCOORD7 and emits additive zero below the SM3 threshold.
See [distortion costs and limits](perf-distortion-and-reflections.md).

The recipe of a chapter package (`tools/deploy/recipes/chapter-cook.sh`) gives `--water-layers`. The first level with water makes
the water programs and the two targets of the distortion. `moving_surfaces.flag` and `distortion.flag` are for the other
materials: the card needs neither for water. The colour is always drawn. Only `water_bend.flag` requests the two extra scenes. A legacy `water_bend_off.flag` takes precedence. Without memory for the targets the water has its colour and bends nothing. Before,
a level with water was refused on a card without both files.

The two water passes set BGR gamma on local GXM descriptors. They share the original BC1 blocks.
The colour fragment has 49 primary and 3 secondary instructions, distortion has 33 and 4.
Both programs require the new binding loop. The other materials retain their own transfer.

## Why it is safe

`map_water` copies the sheet before changing indices. Other levels retain the source indices, repeated images
share a slot and ordinary materials keep their previous texture path. Scene loading rejects out-of-range samplers.

## Proof

The [retail audit](../../decomp/g30-water-effects-rules.tsv) identifies the material update at RVA `0xa42b70`
and the three shader byte ranges. `me_opacity_track_retail_delay_and_matinee` checks the delay, intermediate curve
values and final zero. Cook SP02 E5 with `--only scene --shared-textures --streamed --water-layers` and set
`ME_SP02_E5_SCENE` to its `scene` directory. `scene_chunk_water_sp02_e5` follows every draw owner and compares
the five ordered filenames in each of four materials. All 20 match. Removing the remap loses all 20.
`scene_chunk_water_remaps_shared_images_and_looks` also exercises repeated draws, aliases and alternate looks.

`shader_water_asks_for_no_switch_of_the_card` reads the renderer, `test_a_chapter_is_cooked_with_its_water` the recipe. Both were red
before.

The colour pass computes the six affine coordinates before perspective interpolation.
The two foam reads share a sampler. Count all six varying descriptors and check for zero
explicit SMPs. Distortion still reads the original UV pair and its own four panners.
The colour pass blends in units of 1/1023 and uses half precision only for encoding.
The host test compares quantized framebuffer values on synthetic repeating ramps.
It cannot measure hardware filtering, derivative precision or mip selection.

CTest runs `vita_water_transfer` against the paired Cg and GXP hashes, instruction counts and sampler tables.
Sheet slots 1 through 4 use GXP units 0 through 3 in both passes. Only colour uses slot 0 (foam) on unit 4.
The host runs the binding loop with aliased images, checks all 256 storage flag values for ordinary textures
and checks that the linear distortion field receives no gamma override.

## Limits and reuse

Recook split levels that used zone indices. The remapping rule applies to any nested image reference.
The graph, shader checks and panners are specific to this material. Host tests and ARM compilation leave
visual parity and performance on hardware unmeasured. While water is in view the frame has two scenes more.
After the first level with water its two targets stay until the game ends.
