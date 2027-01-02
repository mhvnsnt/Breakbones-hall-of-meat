---
title: A surface whose picture slides or turns is drawn as it stands still
kind: rule
scope: engine
status: proposed
commits: [c958eeccb, 7cd1574ca, cede2fd55, ce2b1bbf8, bb6636f9f]
files: [tools/me_sp01_cook.cpp, tools/me_diffuse_material.h, tools/cook_check/known.tsv, tools/me_surface_effect.h, src/vita/surface_effect.h, src/vita/render_surfaces.cpp, src/vita/render.cpp, src/vita/scene_app.cpp, src/vita/scene_file.cpp, src/vita/level_resident.cpp, tools/me_scene_writer.h, tools/me_stream_pack.cpp, shaders/tex_move_lit_v.cg, shaders/tex_move_vc_v.cg, shaders/distort_add_f.cg, shaders/distort_apply_f.cg]
games: [Mirror's Edge]
---
## Problem
In the round exit shaft of chapter 2 a tall flat grey surface stood in front of the player. It is a waterfall.

## Cause
1. The cook of a scene refuses a material graph that holds a Panner or a Rotator: the value depends on the clock and a
   stored picture has none. The fallback takes the first texture of the graph, or white where it finds none, with an
   opacity of 1. Only a decal was allowed to use the graph at time 0.
2. The waterfall is one mesh of 9 sheets that lie on each other in the texture chart, and its opacity reads two charts. The
   bake gave up on such a mesh and the surface stayed grey.
3. Waves of water cover almost nothing at time 0 (mean opacity .0045), so a picture of that moment shows no water.
4. A soft edge (DepthBiasedAlpha) and a fade by the distance to the eye (ScreenPosition) have no stored value either.

## Change
A graph that is refused is compiled a second time with `Settings.still`. If this form is complete it is used for every kind
of surface, with its opacity, its looks and its highlight. `material-graph.tsv` then says `diagnostic=still-picture`. If it
is not complete, the fallback is the one of before.
- Blended and sliding: colour and opacity are the mean of 32 moments, .618034 s apart (`add_moments`).
- Sheets on each other in the chart: each is baked, and the picture is their mean (`averaged=sheets-of-one-chart`).
- A soft edge has the opacity that the surface has away from the edge.
- A fade by distance is compiled at 10 and at 1000 units, and the form that covers most is kept (`fullest`). Litter that
  disappears far away stays full, and a light shaft that disappears near the eye keeps its strength.
- An additive beam or wave is still recognised from the graph with its clock, since the runtime can move those.

### Moving the baked picture (R11)

By default since g31 HD (`moving_surfaces_off.flag`: still pictures) the level vertex program transforms only
the diffuse UV. The cooker follows the selected expression inputs, preferring coverage over colour,
and accounts for the repeats of both the source coordinate and the baked image. A Panner adds speed
times world seconds, wrapped into one tile even for negative speeds. A Rotator turns about its own centre
in the source coordinate system. The two rows go to the original draw, including its actor transform.
A fixed clock or an animated scalar stays under its own control. The original two-layer additive wave
shader keeps its own inputs.

### Bending the opaque picture (N34)

With `distortion.flag`, a visible translucent mesh with a nonzero field can trigger two extra scenes.
The cooker evaluates the material's `Distortion` pin when its master sets `bUsesDistortion`. It stores
a 32 by 32 signed XY field, with 128 for zero and a scale to recover material units. A single tiled
sample retains its repeats. The pass depth-tests the mesh against the opaque world, writes positive XY
and negative XY to separate channels with additive blending, then samples the opaque scene at the
offset before drawing ordinary translucency. The material can bend the view at zero colour opacity.
Opaque and Distortion have separate entries in the GPU timing file. World includes the resolve.

## Why it is safe
`distortion.flag` is off by default. VSC and streamed level packs carry an optional `@uv1:` suffix in the material
string. Both readers restore the name before look and binding resolution. Older scenes keep their
original programs. With both effects off the Vita skips decoding the field and retains no effect object.
The renderer prepares the refraction targets at material publication and submits only for visible fields. The original scene runs when there
is no eligible draw, no intermediate colour target, or fewer than two scenes free within the 16-scene limit.

## Proof
- In the PC SM3 reference shader cache the distortion mesh program at byte 834395 multiplies the vector
  by four, discards squared length below 0.1, clamps to signed 255 and packs the two signs at 1/255.
  Below the length threshold the Vita writes zero into the additive pass. The screen shader at 111217684 adds (RG minus BA) times (0.25, -0.25) to the screen UV.
- `me_material_graph_moves_the_baked_tile_only_on_the_world_clock` checks speed, a fixed input,
  an off-centre rotation and unequal tiling. `me_material_graph_world_motion_from_the_level` uses real
  chapter 1 and 2 graphs with `ME_MATERIAL_CAMPAIGN_PLAIN`. Its displacement inputs are known test texels.
- `me_material_graph_distortion_is_signed_and_opt_in` checks the field and both switches independently.
  `scene_tables_surface_data_survives_reload_and_off_restores_every_byte` exercises both loading paths.
  `gpu_scenes_only_visible_distortion_with_two_free_scenes_runs` checks the pass decision.
- `gpu_scenes_distortion_reuses_stored_depth_for_uber_bloom` checks all 128 combinations of
  depth readers and light settings. Visible distortion stores depth so bloom can skip the sky mask.
- `gpu_scenes_mirror_and_distortion_fit_with_uber_or_separate_light` counts the longest hit sequence
  with each combination of small view, mirror, smoke and empty pass. Reflections change the shader
  within a draw. With combined lighting the maximum is 15 scenes including distortion. Separate
  lighting can need all 16, so distortion yields when more than two of those four extras are present.
- `me_material_graph_distortion_from_retail_textures` also needs `ME_GAME`. Reading the shipping
  textures gives signed XY ranges of -1.247 to 1.169 for the water sculpture, 0 to 5.397 for
  the storm drain and 0 to 0.803 for the riot shield, in material units before accumulation.
- Compared the same two zones cooked at `127e41f68` and with these changes. Chapter 1 E0 gained
  118 bytes of metadata for 3 moving material slots on 46 draws. Chapter 2 E7 gained 16,832 bytes
  for 10 moving slots on 18 draws, including 4 distortion fields on 6 draws. The old cook carried
  none of these transforms or fields. Removing only the suffixes and rebasing the string offsets
  restored both VSC files byte for byte. Both material manifests and the SHA-256 digests of all
  1,034 textures and light maps matched. This checks inputs to the renderer.
- The four Cg programs compiled with the shader tool in Vita3K. Recompiling the unchanged lit vertex
  shader in the same run reproduced its checked-in GXP byte for byte.
- `me_material_graph_a_surface_that_slides_has_a_still_picture`, `me_material_graph_sheets_on_each_other_keep_their_outline`
  (both need `ME_MATERIAL_CAMPAIGN_PLAIN`), and the soft edge and the two fades in
  `me_material_graph_additive_light_is_emission_times_opacity`.
- Chapters 0 to 9: 109 materials were refused, 73 of them have a complete still form. The other 36 read the clock by
  another node: Time 20, Sine 14, Cosine 1, LensFlareRadialDistance 1.
- Zone E7 of chapters 1 and 2, cooked with the options of the release with and without the change, host pictures:
- Chapter 1: 3 materials change. Four of five views are the same to .02 % of the pixels. The fifth looks over far water and
  changes in 1.04 % of the pixels; that water had its first texture before.
- Chapter 2: the grey walls of the shaft are gone, and so is a white blob that was a light shaft.
- Far water beside PC pictures from the same two places, mean colour of one box: chapter 1 PC 103 90 135, now 99 90 151,
  before 238 239 245; chapter 2 PC 140 221 255, now 117 205 255, before 41 42 41. The PC water also has waves and
  reflects the sky and the sun; ours is flat.
- The water of the shaft is weaker than in the PC game: it adds 55 to 65 % of the PC's green and blue, 80 % of the red. The ribbons are
  wider and softer, without glints.
- `tools/cook_check/known.tsv`: 41 rows said "unsupported Panner" or "unsupported Rotator". They are replaced one
  for one, with the same number of draws, so no new surface is allowed. 35 now say `still-picture`: these are the surfaces this
  rule repairs. The other 6 are `M_ACRooftop_14_Fan` and say `cutout-by-texture-only`: its graph is complete now, but it is a
  cutout material with no mask connected, and the older rule for those keeps the plain texture. It is drawn as before: same
  flags, same texture, and that texture has no transparent texel (0 of 16384), so nothing is cut that the PC draws.

### Host check of the moving waterfall

The chapter 2 waterfall uses a 256 × 256 image baked from 32 moments. Its single transform adds 0.05 to U
per second. For each triangle of the first section, sample the actual UV streams at 136 barycentric points
`((i+1/3)/16, (j+1/3)/16)` with nonnegative integers i+j < 16. Compare the filtered alpha of the tile with
the retail opacity graph compiled at that time, using the same 128-pixel source limit and the same view settings.
The table gives absolute opacity error over 53,856 samples per time.

| Seconds | Still mean | Moving mean | Moving maximum | Moving error above 1/255 |
|---:|---:|---:|---:|---:|
| 0 | .011231 | .011231 | .182765 | 17,360 |
| 1 | .011119 | .014180 | .233979 | 21,379 |
| 4 | .012607 | .015281 | .303136 | 21,915 |

The averaged image already differs at time zero. Moving the whole image increases the mean error at both later
times. This measures material inputs before blending. It leaves screen-space parity unproven, for which reason the switch was off until g31 HD.

## Limits and reuse
- Time on the console: MEASURED only among the [five switches together](perf-cheap-screen-effects.md#gain).
- One baked picture can follow only one transform. The six independently sliding layers of the chapter 2
  waterfall share a speed. The displacement bake uses a front-facing view with depth behind the surface
  and a shared UV for all channels. It omits per-pixel view and depth corrections at refracted edges.
- This pass covers scene meshes. Particle sprites and separately rendered characters have their own
  pipelines. It holds up to 64 fields per frame. The two colour targets use eight bytes per scene pixel
  together, plus 128 KiB for the fields and GXM overhead. They remain allocated for reuse.
- Measure both flags on the device before enabling either by default. A host comparison cannot establish
  frame time, visible edge quality or pixel parity with PC.
- 1000 units is a choice. A surface that is only ever seen from farther and grows with the distance is too weak: the water
  at the bottom of the shaft is.
- Cost: the sheets were blended before, with the same program, so the repair adds nothing there. Computed with rays in the
  shaft: 4 to 5 sheets of water on each pixel, over 55 to 71 % of the picture.
- The scenes must be cooked again.
- Colour of the far water, compared with pictures of the PC at the same places (MEASURED, one box each, red green blue):
  chapter 1 PC 103 90 135, ours 99 90 151, before 238 239 245; chapter 2 PC 140 221 255, ours 117 205 255, before 41 42 41.
- Open: the far water is flat, no waves and no reflection of the sun. In a second box of each view the PC is brighter for that reason.
