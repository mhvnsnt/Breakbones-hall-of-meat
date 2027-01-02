---
title: Compute cones, shafts and masked planes of light per pixel
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [85b834f5, 7c4a4a93, bccd8e2c, c1eaef49, 7845c880, 6c2c9825, d5880fcb]
files: [src/core/me_beam.h, tools/me_beam_material.h, tools/me_diffuse_material.h, tools/me_sp01_cook.cpp, src/vita/render.cpp, src/vita/beam_sides.h, src/vita/level_resident.cpp, shaders/tex_beam_f.cg, shaders/tex_beam_noise_v.cg, shaders/tex_beam_noise_f.cg, shaders/tex_beam_plane_f.cg, shaders/tex_add_f.cg, src/vita/scene_app.cpp, tools/me_path_view.h, tools/me_image_check.h, tests/unit/test_me_beam.cpp, tests/unit/test_me_material_graph.cpp, tools/me_beam_half.h, tools/me_beam_cost.cpp]
games: [Mirror's Edge]
---
## Problem
In the corridors and the office of Flight, pale wedges with hard diagonal edges hung in the air beside the lamps and
over the doors. They did not match the light on the walls. Every zone of Flight had them.
In chapter 4, overlapping planes washed out the renovation site and the station, especially the left side in E7.

## Cause
A lamp has a cone of light in the air: a plain mesh with an additive material. The cook had no translation for additive
materials (`blend-not-compiled`). It drew the first texture of the graph with the UVs of the mesh, at 12% and without
exposure. The PC does not use those UVs. It computes the cone per pixel:

| Term, PC shader `0x3efd3b1` | |
|---|---|
| shape | two soft textures, read where the reflection of the eye points, so the rim is always soft |
| near a surface | fades over the last 250 to 500 units, from the depth of the scene |
| near the eye | fades below 200 units |
| sum | linear light, added before the colour curve |

Shafts through windows (`Godray_Generic_Animated`) use two moving layers of noise with the same two fades.

## Change
- **Recognition.** The cook evaluates the material graph and compares numbers with the cone, shaft, card and two
  masked plane formulas. No material name is involved. A value without an exact code is refused with a diagnostic, never rounded.
- **Depth.** A tile renderer cannot read the depth of the scene inside its own pass. The cook measures the free room
  along the three axes at each vertex, and the pixel program walks the eye ray to the nearest wall of that room.
- **Through a wall.** Half of a cone or more can be behind the wall that it lights. Rooms are measured from the side of
  the lamp, and a corner behind the wall gets a negative distance, so the light ends on the wall.
- **The room behind.** The PC draws the whole cone, so its light goes on behind the wall. That rest is a draw of its own,
  cut off at the wall, with distances measured in the room behind (`behind` on the line `beam rooms`). The wall hides
  it from the room of the lamp, so it costs pixels only in the room where the PC shows it.
  `--no-beams-behind` leaves it out.
- **Sum.** The frame holds 8-bit encoded colour. The programs read the frame, decode, add, encode and write.
  The decode is the exact inverse of the encode: where no light falls no value changes.
- Other additive surfaces without view terms, such as lamp glass, are baked as emission times opacity and added the
  same way.

A program can read the frame only if it is compiled with `shark_init` (compiler extensions), an entry point marked
`__nativecolor` with a `__regformat` output and a `FRAGCOLOR` input, and is created with
`SCE_GXM_OUTPUT_REGISTER_FORMAT_DECLARED` and no blend info.

### Masked planes

The chapter 4 graphs have no DepthBiasedAlpha. Requiring it for every beam left both on the first texture at 12%.
These planes still depth-test against the scene. The cook skips the room measurement and uses wall code zero only
for kinds 4 and 5. Both use the same 24-byte vertex and a single linear texture with the side mask in green and
noise in alpha. Both source samples read green. The PC graph multiplies

- the mask at (u,v) by `u (1-u) v (1-v)²`,
- `1 - 2 (1 - saturate(N·V))^0.8` and `saturate((depth - 10) / 200)`,
- the noise and gain below, then clamps opacity and multiplies by the emission colour.

| Material | Noise | Gain | Linear emission |
|---|---|---:|---|
| `M_FX_RenCo_Godray_01` | fixed at (0.3u, 0.01v) | 1 | (2, 1.7, 1) |
| `Godray_GenericPlane_02_Animated_SoftYellow` | product of the two scrolling reads used by shafts | 10 | (1, .85, .5) |

The two gains come from 0.5 × 1 × 2 and 1 × 2 × 5. The inner clamp on the mask cannot engage on the unit square
because `u (1-u) v (1-v)` is at most 1/16. The animated plane reads the world clock independently of the switches
for moving surfaces and particles. The mask stays fixed. Both host readers and `tex_beam_plane_f` use the same channels.

The planes share `tex_beam_noise_v` with cards. Both set `uFade.z = 1` to preserve the mesh U coordinate.
`uGain` carries the plane strength, while `uLight.w` selects the second sample. The fixed plane gets zero scroll.
The vertex computes the UV complements, the two affine noise coordinates and the **unclamped** eye fade.
Perspective interpolation preserves affine expressions because the normalized weights sum to one.
The fragment retains normalization, power, clamps and products. A zero view gives a zero cosine by bounding
the squared length below by the smallest normal float before the reciprocal square root.

On the packed unit square the mask, shape, gain, noise and eye fade are nonnegative. A plane thus needs
`cosine > 1 - 2^(-1/0.8)` (about 0.57955). A back proved dark at the shaft cutoff of 0.5 is also dark for
either plane. The same all-triangles, all-LODs test applies, including the refusal for moving draws.
These two kinds are left out at draw time by default since g31 HD, for the time of the GPU. `beam_planes.flag` brings them back.
Cones, shafts and cards stay.

### Cost of the pixels
In the corridor of the Office (ticks 434 to 474) two shafts cover 1.3 screens, in up to four layers. On the console 40
pictures in a row were late there, with a fragment time of 33 to 44 ms against 24 without beams. The programs read the
frame because the PC adds linear light and the frame holds encoded colour. The best fixed blend is 2.5 to 6.7 steps
away on average, so the read stays and the work around it shrinks:

- **Backs.** A shaft gives light only where its normal is less than 60 degrees from the eye. Its material shows both
  sides, so half of its pixels ran for nothing. One side cannot be the rule: the mesh of zone E0 is stretched and has
  light on its back. `me::beam::dark_behind` is a bound over all pixels of a triangle and all eyes behind it; it takes the
  packed corners with their rounding. `vita/beam_sides.h` asks it for every triangle of every level of detail when a
  level is read. One doubt, or an actor that can move the mesh, and the draw keeps both sides. Cones have light on both.
- **Early return.** A shaft leaves beyond 60 degrees, a cone where its texture is dark. In the final programs a `discard`
  costs two instructions more than a `return` of the frame colour.
- **Fewer instructions.** Shafts have a vertex program of their own for all that is linear over a triangle. The noise
  is read at interpolated coordinates, so no read depends on the program. The light, the decode and the curve use
  16 bits. The value goes to a byte without a range check, so the program clamps it to 255 first.

COMPUTED from the compiled programs (`tools/gxp_cost.py`, and the place of the branch), not a time:

| Program | Before | Now, lit pixel | Now, pixel without light |
|---|---:|---:|---:|
| shaft, card | 74, two dependent reads | 50, two prefetched reads | 13 |
| cone | 56, two dependent reads | 62, the same reads | 21 |

COMPUTED screens x instructions of all beams (`me_beam_cost`, half resolution):

| Place | Before | Backs | + return | + short program | + cones |
|---|---:|---:|---:|---:|---:|
| Office, ticks 434 to 474, mean | 96.7 | 45.4 | 39.0 | 24.6 | 24.6 (-75 %) |
| Office, ticks 780 to 920, mean | 47.2 | 44.2 | 24.5 | 16.1 | 16.1 (-66 %) |
| 416 cameras along Flight, mean | 4.75 | | | | 2.40 (-49 %) |

Three of the four shafts of the Office pass the test of the backs. The fourth misses it by the rounding of its normals.

Console switches, both in the log: `beam_slow.flag` loads the first programs and draws both sides; `beam_backs.flag` only
draws both sides, with the present programs. The `stream_chunk` line gives `beams`, `dark_behind` and `sides_us`, the time of
the test on the reader thread. It takes 0.1 to 0.25 ms for a whole zone on a Mac.

## Why it is safe
Only additive materials change. The vertex keeps its 24 bytes and its position; the last twelve bytes, light map UVs in
other draws, hold the frame and the room. Batching and levels of detail copy them as they are. **Any other level format
must copy bytes 12 to 23 of these vertices and the material flags without a change.**

## Proof
### Masked planes in chapter 4

The plane fragment from `b7e9e3059` had 1,120 bytes, 69 primary instructions and three dependent reads.
SceShaccCg r13225 produces 944 bytes, 55 primary instructions and three prefetched reads with the shared vertex.
The branch at instruction 21 returns the incoming frame for a dark side or angle. The vertex goes from 52 to
63 instructions. The three prefetch descriptors share one sampler slot, so the slot count in `gxp_cost.py`
is one. `tests/test_shader_stages.py` checks the descriptor count, bytecode stages, required names and alpha.

`me_beam_plane_interpolates_the_fixed_and_scrolling_coordinates` compares the two orders on a triangle across
five times. `me_beam_plane_grid_keeps_the_frame_within_one_step` compares the opacity and frame math at equal
texture samples. For each of the two rounding modes 3,694,389 RGB channel values differ by at most one step.
4,793 change at nearest, 4,429 towards zero. The test models a single layer. It does not bound the combined
error of overlapping layers, filtering at displaced subtexel positions or console timing.

`me_beam_masked_planes_match_retail_opacity_and_colour` failed to match both instances on the old cook.
With `ME_MATERIAL_CAMPAIGN_PLAIN`, it compares packed parameters against the retail graph on seeded test textures
at four times, five depths and five angles. Across 3,200 samples per material the largest absolute linear RGB
errors were 5.59e-9 for RenCo and 5.96e-8 for SoftYellow, before texture compression.
`me_beam_masked_planes_keep_the_side_mask_and_the_authored_clock` checks edges, facing, depth, time and channel selection.

The scene cook produced four plane draws in each of E2 through E6 and E13, and five animated planes in each
of E7 and E8. The same graph test over chapters 2, 6, 7 and 9 found no matches among 61, 58, 37 and 62 distinct
additive material paths respectively. Other godray graphs keep their own diagnostics.

At 640 × 360, `me_path_view` with horizontal FOV 85.424°, exposure 1, gamma 2 and time zero gave the following
means over RGB bytes. The two views aim at the planes from points along the route. With the two materials omitted
the before and after images were byte-identical across five views.

| Zone | Eye | Yaw, pitch in radians | Before | After | Changed pixels |
|---|---|---|---:|---:|---:|
| E2 | -3263 -12100 6457 | -0.9213788, 0.0471822 | 144.894 | 88.546 | 221,526 |
| E7 | 2500 -13420 -1192 | -1.2277724, 0.2556616 | 228.738 | 130.825 | 223,402 |

These are host deltas. There was no matching PC capture or console run. The host level-of-detail comparison flagged
57 pixels on a concrete block before and 43 on a blue generator after. The same 43 generator pixels differ with
the planes omitted in both builds. The new GXP compiled in Vita3K alongside byte-identical controls
`tex_beam_v` and `tex_add_f`. Recook the scenes and use the matching renderer for kinds 4 and 5.

### Cones, shafts and cards

Unit tests `me_beam_` (`me_beam_goes_on_behind_a_wall` for the rest of a cone), `me_material_graph_additive_light_is_emission_times_opacity` and
`me_path_view_beam_fades_before_a_wall_that_its_room_knows`, all with made-up data.

Pictures of `me_path_view` on the pixels that additive light covers, through the grade, against the PC game at the same
cameras (E0). Mean distance, 0 to 1:

| Camera | Before | After |
|---|---:|---:|
| `i06` corridor | 0.082 | 0.059 |
| `i07` corridor | 0.132 | 0.081 |
| `i09` second corridor | 0.107 | 0.088 |
| `i10` door at the end | 0.049 | 0.025 |
| `i11` | 0.089 | 0.055 |
| `i14` back into the corridor | 0.127 | 0.064 |
| `i17` hall | 0.102 | 0.088 |

`i02` and `i13` are .008 and .015 further away: there the old haze hid a surface that is too dark. The measured room
against the exact depth of the same picture: a mean of .0005 to .005 in the corridors, .032 at the worst camera (`i14`).

The cheaper programs, against the first ones, on the 8-bit frame:

| Comparison | Values | Differ | Mean, steps | Most |
|---|---:|---:|---:|---:|
| text of the shaders, run on a processor with 16-bit floats, early return only | 3.6 M | 0 | 0 | 0 |
| the same, cones | 1.2 M | 0 | 0 | 0 |
| the same, short shaft program | 3.6 M | 3.9 % | .039 | 1 |
| Office, 143 cameras, all layers and dark backs left out, rounded to nearest | 8.6 M | 3.8 % | .038 | 2 |
| the same, rounded to zero | 8.6 M | 7.8 % | .079 | 2 |
| Flight, 416 cameras, worst zone (E4), rounded to zero | 64 k | 19 % | .20 | 2 |
| darkest quarter of the frame, Office | 1.1 M | | .006 to .044 | 2 |

One pass over the frame moves a value by one step at most; two steps need several layers and are .03 to .1 % of the values
of the Office. The rounding of the GPU is not documented, so the host model has both. Two more noise times give the same.
`me_beam_is_called_dark_behind_only_when_no_eye_there_sees_light` tries 1,500 eyes behind each of 800 triangles that pass
the test: no light. Half of the 2,200 refused triangles do have light there.

The light behind a wall, with the maps (MEASURED on the host, the same cook with and without `--no-beams-behind`):
- Flight E0 has 3 such rests, 435 triangles; Flight E3 has none, chapter 6 E3 has 3.
- 20 cameras with a PC picture in Flight E0: `i16` changes in 2,668 of 230,400 pixels, by 10 of 255 at most. The distance of these pixels to
  the PC goes from .242 to .237. `i14` changes in 13 pixels, by 2. The other 18 stay the same.
- Cost, COMPUTED by `me_beam_cost`: 153 cameras of the path in E0 cover .04946 screens of beams on average instead of .04944, the
  most stays 1.204. The 117 cameras in E3 stay the same.
- Wrong program: a cut at the middle of each edge instead of at the wall turns `me_beam_goes_on_behind_a_wall` red.

## Limits and reuse
- Doors and lifts do not shorten a beam, and a room is a box: an open door in it gives an error of up to .2 on a few
  pixels.
- A cone that goes through a wall ends on it with no soft end: accepted (N22 of the list of missing things). The cook
  prints how many beams meet a wall before their far end (`cut_by_wall`) and the smallest part of a beam that is left
  (`least_kept`), on the line `beam rooms` of each level.
- The rest of a cone goes on in the first room behind the wall, not in a second one. A cone that also passes beside the
  wall (`beside` on the same line) has no rest, because its light would count twice. Shafts have none.
- The light that a lit additive glass reflects is left out (`additive-reflected-light-dropped`).
  Glass whose only colour is a reflection has no picture at all (`no-colour-input`: `M_SubWayWallGlass_01` in chapter 4,
  `M_AtriumCenterGlassBright` in chapter 5). It is drawn as an even veil and does not follow the eye as on the PC.
- The long shafts of the office are not visible from the path of the player, so their pictures are not compared.
- The gain is not measured on a console yet. `sides_us` neither.
- A zone that is loaded without the level pack draws both sides of its shafts.
