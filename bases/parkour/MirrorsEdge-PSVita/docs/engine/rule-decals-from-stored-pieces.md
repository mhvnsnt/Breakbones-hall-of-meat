---
title: The decals of a level are drawn from the pieces that its package stores
kind: rule
scope: engine
status: host-proven
commits: [a198cb01, 87b8ab71, 893fd933, 8c0e4180, a7b090d1, 82b5c96d, acccc50d, 92bb50ea, 04c9effb, 356cdc47d]
files: [src/core/mesh.cpp, src/vita/decal.h, src/vita/scene_file.h, src/vita/render.cpp, src/vita/me_main.cpp, shaders/tex_decal_f.cg, shaders/tex_decal_bright_f.cg, tools/me_decal_cook.h, tools/me_sp01_cook.cpp, tools/me_cook_scene.cpp, tools/me_diffuse_material.h, tools/scene_lod_cook.h, tools/me_path_view.h, src/core/mesh.h, tools/me_lightmaps.h, tests/unit/test_me_material_graph.cpp]
games: [Mirror's Edge]
---
## Problem
Signs, letters, floor plans, stripes on glass, stains and puddles were missing. In the Office: the RP&A sign, the
name of the firm, "Floor 35 Reception", the logo on the green floor and the dark lines of the walls. The packages of chapters 0 to 9 hold 4,401 of them.

## Cause
The cook read meshes and BSP only. No code looked at a DecalActor.

## Change
- With no cached receivers the PC searches the level at attach time (0x00fc73f0). The scene cook uses the same
  level restriction, receiver flags and projection axes. It tests the six planes and clips the picture against
  the receiver triangles with the routines used for [bullet marks](rule-bullet-marks.md). A lit BSP decal keeps the
  matching lightmap and interpolates its coordinates at the cut corners. Only the finished draws go to the console.
- `read_me_decal()` reads the pieces that a DecalComponent stores for each surface: corners, texture place, triangles. The
  cook uses them as stored. Even a cached receiver with zero indices keeps the cached path (PC 0x00fc79ea).
- A piece on BSP is stored in the space of the level, a piece on a mesh in the space of the mesh. The cook writes one
  draw per decal and lightmap, with `kSceneDecal`. A decal on glass or on a mesh that moves follows the draw of that surface and its binding.
- Depth: the PC adds DecalComponent.DepthBias (-6e-5 by default, read in Engine.upk) to its depth. `pull_decal()` does it in
  the matrix, scaled to our near plane. No state of the GPU changes.
- Order: decals on solid surfaces first, before everything that is blended. A decal on glass right after its glass.
- A decal that multiplies the frame gets one picture from the cook: the root of its factor. White letters need a factor above one: the part
  that all colours share goes to alpha, the rest to colour. The exposure is in the frame already. The split starts from the values
  before BC1: the steps of BC1 left a pale green box around the paint and the shoe prints of the tutorial.
- The PC multiplies the light. Our frame holds it on a curve that is near a root above a quarter and straight below. So the root alone
  is right on a light wall and too weak on a dark one: the letters of a sign in the shadow rose by 1.22 in place of 1.5. `tex_decal_f` reads the
  frame, p = frame x root, and writes p x min(1, max(root, 4p)); `tex_decal_bright_f` does the same upwards. No decoding of the curve.
- Size of the picture: the cook keeps 128 texels on the long side. A line of letters eight times as long as high then had 16 on the short
  side and strokes of one texel: "Centurian Plaza" was blurred and faded away between the ribs of its beam. Such a picture keeps
  64 on the short side and 512 at most on the long one, but only if it loses by the usual size (root of the mean square above 0.1).
  In chapter 1 that is 12 pictures, all with letters or a logo. No stain is larger than before.
- A corner of a decal locks no corner of the wall in the level-of-detail cook. It lies on the wall, it is no border of it.
- On by default. `no_decals.flag` on the card switches them off for a measure.

## Why it is safe
Every other draw of the three scenes is the same, in the same order (12,835 draws compared by their bytes). With the switch
off, 222 of 222 pictures of 40 views are the same byte for byte as those of a scene cooked without decals. Before the rule about the locked
corners 46 of them differed. The cook stops if the stored texture place and the one computed from the frame differ by more than 0.02.

## Proof
- `me_material_graph_decal_without_cached_receivers_waits_for_geometry` checks the 39 uncached Office-to-roof
  projectors and all 14 lit drain placements. `me_material_graph_decal_projects_on_accepting_faces_only`
  checks winding, receiver flags, depth, a specified component, mirroring, UVs and two lightmaps.
- In the three chapter 3 packages, 48 of 55 uncached projectors found triangles. Off-Roof placed 37 of 39,
  Roof-Plaza 7 of 8 and Puzz-Off 4 of 8. Roof-Plaza export 123 has zero height. Off-Roof 114 and 119 and
  Puzz-Off 75 to 78 intersected no same-level static mesh or BSP triangles even before the receiver flags and
  facing test. Two further exports, Off-Roof 117 and Roof-Plaza 133, each store a receiver with no indices.
- Zones E0, E2 and E6 of Flight: 146 decals, 3,318 triangles, worst texture gap 0.0001.
- Before projection, the tutorial had 247 decals, 2,171 triangles and 148 decals without triangles. The 3,419 other draws equal those of the same cook
  without decals. All zones E0 to E8 and both scenes of Edge cook without a stop.
- Pull: from half to twice the bias of the PC, the visible pixels of the decals change by less than 0.1 % near and at a grazing angle,
  1.2 % at a grazing angle from far and 8.6 % from far (125 views). Without the bias 28 to 49 % are lost there. So the far views still
  depend a little on the bias. It is the one of the PC, but no PC picture of a far decal was compared.
- PC pictures of the Office: the logo of the green floor, likeness 0.95 with and 0.86 without. Over 13 views 8 are nearer and
  5 a little further: small signs, and the cameras of the captures are about 30 pixels off.
- Two signs of the last street against the PC, same eye (24 Dec 2026), mean gap on the pixels of the letters: blue 33 without
  decals, 20 with; orange 76 and 34. The rest is the wall: its picture is softer and its colours differ a little.
- Memory of the larger pictures, all in the texture pool of the video memory: 272 KB for the worst two zones held together (E7
  and E8), 0 in E0, E1, E4, E5 and E6. The pool grows by steps of 256 KB.
- `me_transfer_decal_is_pulled_as_on_the_pc`, `me_transfer_decal_on_glass_takes_the_place_of_the_glass`.
- The short form against the exact one (`me_path_view --decals-exact 1`), 16 views of the Office and 2 of street signs: at most 14
  steps of 255 on one channel, on average 0.18 in the worst view, more than 4 steps on 2.4 % of its pixels at most.
- Cost, computed: 11 steps a pixel, 14 where it brightens. Office 0.19 ms of GPU on average and 0.46 at most, counted without the walls in front; at most 34 draws
  in view, 0.07 to 0.17 ms of CPU. Not measured on the console.
- Chapters 2, 3 and 9, not cooked yet, counted from the PC files at eye height on their path nodes. Walls are ignored, so it is an
  upper bound. GPU at the 95th and 99th part of a hundred and at most: chapter 2 1.12, 2.18, 6.38 ms; chapter 3 0.16, 0.42, 1.14;
  chapter 9 0.56, 1.21, 7.19. Draws in view at most 340, 228 and 256.

## Limits and reuse
- `decals.tsv` reports invalid frames, empty cached geometry and projectors without a receiver. The fallback covers
  static unfiltered unlit translucent or modulating decals, plus opaque and masked lit decals that target only
  BSP with an atlas. Other lit cases, dynamic projection and filtered projectors are outside this cook.
  The new projections were checked on the host against package geometry. There is no PC frame or console comparison for them.
- 21 decals of chapters 0 and 1 have a DepthBias of their own; they get the default. The draw distance of a decal
  (20,000 units) is not used; the PC does not read it either, a decal goes with [its surface](rule-scenery-has-a-draw-distance.md).
- A decal on a pane that breaks must go with it. The binding does it, but no level cooked so far has such a pane, so it is not proven.
- Marks made in play are another function: [bullet marks](rule-bullet-marks.md).
- A decal whose picture slides over the surface (a Panner, such as the foam of the storm drain in chapter 2) can use the
  [world clock](rule-sliding-pictures.md) unless `moving_surfaces_off.flag` is there. The cook still stores the time 0 bake, with `diagnostic=still-picture` in `material-graph.tsv`. Before, it stopped the cook of three zones of
  chapter 2. On the PC it moves. A Rotator stands at the angle of time 0, or at the angle of its own clock when that is a
  number: the shadow of the fan in the subway (chapter 4) has the clock -0.0544 and the speed 3.14, so it stands turned by
  9.8 degrees. On the PC it turns: a film in `Subway_FanP_Spt` writes the clock, the parameter `FanSpeed`. The sense of the
  turn is read, not compared with the PC. The case `me_material_graph_a_decal_that_slides_has_a_still_picture` needs
  `ME_MATERIAL_CAMPAIGN_PLAIN`.
- A decal of one colour (the painted lines of the stations, `MID_StraightLine_01`) gets a picture of 4 by 4 texels. The bake
  leaves none for a colour alone, and that stopped the cook of the zones with a station
  (`me_material_graph_decal_of_one_colour_has_a_picture`).
