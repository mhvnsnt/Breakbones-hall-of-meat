---
title: Use the material graph to cook the reflection and highlight for each view
kind: rule
scope: engine
status: host-proven
commits: [bf7cc2eb3, 4494c76b6, 5dd4d6739, 3b950742d, 6e29fd741]
files: [tools/me_diffuse_material.h, tools/me_mirror_cook.h, tools/me_mirror_pack.cpp, tools/me_sp01_cook.cpp, tools/me_mirror_rows.h, tools/me_stream_cook.cpp, src/vita/mirror_file.h, src/vita/level_resident.cpp, src/vita/render_reflections.cpp, src/vita/render.h, src/vita/render.cpp, src/vita/me_main.cpp, shaders/tool/main.c, shaders/tex_reflection_v.cg, shaders/tex_reflection_f.cg, tests/unit/test_me_reflections.cpp]
games: [Mirror's Edge]
---
## Problem
Glass, wet surfaces and metal keep the same highlight as the eye moves. The Office lobby floor, railings
and brushed metal lose the bright reflection of the windows.

## Cause
The base cook stores the [average of the cube](rule-sky-reflection-colour.md) and the
[average highlight](rule-highlight-of-the-light-map.md). The PC evaluates the graph with the
reflected eye direction in the tangent frame. The cube can enter through SpecularColor alone.
A floor can also have a highlight without any cube.

## Change
With `me_sp01_cook --mirrors`, evaluate the graph at 64 positions for each of 64 × 64 directions on
the front hemisphere. Each cube node uses its own six faces. Fresnel uses the cosine of the view angle.
The highlight uses the sum of `max(0, R dot D) ^ (SpecularPower + 1)` for the three light map directions.
A scalar opacity following one Fresnel power has its own facing value, change and exponent.

The additional BC1 image stores the square root of the normalized directional response. A fit per colour
channel replaces the baked contribution with `base + (at + by * base) * (sample² - mean)`.
The catalog keys each response by the final material and image names. Each vertex has a tangent frame
encoded in four signed bytes. The sign of the quaternion's last component records handedness.

After `me_stream_cook` and `me_stream_pack`, run
`me_mirror_pack levels.vlp chunks chapter-directory levels.mirror`. The deployment packer does this
when it finds a reflection table. It repeats the pack's vertex weld and writes the frames in that order.
`cook.sh` and `chapter-cook.sh` cook with `--mirrors`, so each streamed chapter of a release has the file.
The VMR4 file holds the source digests, material tables, swizzled images and a frame stream per participating
level. A level read fills the corresponding span of a second vertex stream.

### Cost of the world pass
The offline compiler specializes three lighting paths (linear atlas, sRGB atlas and vertex light)
for sampled or Fresnel alpha. Only a positive opacity power needs the facing calculation. Runner
Vision is excluded by the packer and the runtime, so the variable emission is zero in every variant.
The vertex program computes the mirrored eye direction. The division that projects it into the
image stays per pixel to preserve the direction across large triangles. Keep the sky and subtraction
of its mean in float. Both paths use half for the final light product. The atlas also uses half
for its display transfer. The vertex program applies the constant exposure before interpolation
of the vertex light, with a factor of one for atlas coordinates.

Within a run of reflections, reuse programs, textures, uniforms and vertex streams until their
inputs change. A different fragment program invalidates its texture units. The opaque and glass
passes have separate state. An intervening ordinary draw or particle ends a run.
Glass keeps its depth order. The extra patcher storage is 16 KiB each for the buffer and fragment
instructions when reflections are enabled.

With `reflections_strong.flag`, filter once when placing materials.
Keep translucent surfaces, angle-dependent opacity and materials where at least one colour channel
varies by 0.2 or more across the normalized sky range at black or 18% grey. This estimates the
strength of the fitted response. It does not measure screen coverage or the specular exponent.
Weak materials retain their baked mean, including the two lobby floor highlights in this mode.
The same rule applies in every chapter.

## Why it is safe
[Streamed reflections](perf-streamed-reflections.md) require `reflections.flag` on Vita.
Without it, surfaces keep the baked mean even if `reflections_strong.flag` is present.
The planar mirror switch remains independent. Missing resources, a different cook identity, invalid ranges
or a failed frame read leave the original shader in use. The optional shader replaces the existing opaque
or alpha draw. It creates no extra scene or draw. Both vertex and atlas lighting keep their original data.

## Proof
The guarded inverse length leaves a zero-filled turn at zero. Both cross products vanish, giving
the identity frame. `me_mirror_zero_turn_has_the_identity_frame` checks the resulting direction.
Against d963ad136 the primary vertex instruction count drops from 35 to 32. The combined 120-word
fragment program became the following variants before the [vector projection](perf-streamed-reflections.md).
Counts are 64-bit instruction words in each GXP.

| Lighting | Sampled alpha | Fresnel alpha | Office E2 draws, sampled / Fresnel |
| --- | ---: | ---: | ---: |
| Linear atlas | 33 | 45 | 2 / 0 |
| sRGB atlas | 42 | 53 | 2,396 / 0 |
| Vertex light | 40 | 51 | 2,143 / 13 |

The host transfer check sweeps 196,608 inputs from −1 through nearly 2. The largest difference from
the float transfer is one 8-bit step. The lighting test checks the final half products and
interpolated exposure within one step. On an Office sweep of 417,144 combinations of material
coefficients, base intensities and sky samples, rounding the whole response to half instead
gave errors up to 11 steps. Using half for the octahedral projection added one or two words.
The shader tool reproduces all 183 GXP files byte for byte.

The Office E2 cook with shared textures reproduced all 528 g21 files byte for byte with and without
`--mirrors`. The one-zone packing fixture reproduced the 76,292,660-byte VLP3. Its 3,905,704-byte sidecar
covers 4,554 source draws, 369 material and texture pairs and 209 images in nine levels.
The 571,816 image bytes include alignment. The runtime frame pool needs four bytes per vertex of capacity.

Replay the one-zone Office pack in opaque sort order without lamps, replacement materials,
visibility, LOD or batching. The 256 glass draws are included in the total reflection count and
excluded from the state counts because camera distance determines their order.

| Cook and switch | Reflections | Opaque | Vertex binds | Fragment binds | Material uploads |
| --- | ---: | ---: | ---: | ---: | ---: |
| Office, d963ad136 | 4,554 | 4,298 | 4,298 | 4,298 | 4,298 |
| Office, all | 4,554 | 4,298 | 83 | 83 | 641 |
| Office, strong | 2,772 | 2,516 | 148 | 148 | 365 |
| Flight patterns, all | 4,538 | 4,282 | 88 | 88 | 629 |
| Flight patterns, strong | 2,769 | 2,513 | 146 | 146 | 362 |

Each pair of cooks with and without `--mirrors` yields identical VLP bytes. Filtering changes
shader selection and leaves the total number of scene draws unchanged. More ordinary draws can
interrupt a run, so the filtered pass can bind the reflection programs more often.

`me_mirror_` tests check the graph, BC1 reconstruction, scalar glass opacity, frame axes, bad files and
the disabled selector. Set `ME_REFLECTION_SCENE` to an Office E2 scene with the optional tables. For the
single-zone streaming check, point `ME_REFLECTION_BASE` and `ME_REFLECTION_PACK` at the matching g21
and new VLP3 files. Keep the optional file beside the latter.

**SP07 backdrop**

In Boat_Bac export 1984, sample 3114 reads the outdoor cube through a signed channel
permutation. Multiply 2619 negates X. Masks 2194?2196 and appends 2135?2136 feed
`(-X, Z, Y)` to the sampler. Keep the permutation in the cache key and apply it both to
the mean and to the directional table. The sky override still selects CM_SP07.
The parser accepts permutations built out of unit signs, channel masks and appends.
Other coordinate expressions retain the original sampling path.

DiffuseColor multiplies this reflection by T_Vista_2_S and a factor of 20.
EmissiveColor has its own UV0 window pattern. On stationary opaque sections with this
pair of inputs, cook the emission as an additive pass, including on vertex-lit meshes.
Fitting a uniform 0.1875 of light into the E4 light map made the unlit wall glow.
The backdrop texture budget for a cube with remapped axes is four times the usual
side length, 512 for the measured 128 setting. This is a storage choice. The three
source pictures have 2048 pixels per side. The PC mip in use was not measured.

The E4 host control at (-7277, 23351, 3889) covers 88,098 pixels of the same section.
Its mean linear RGB changes from (0.11575, 0.15096, 0.18359) to (0.017441, 0.047219,
0.11668). That view measures the base picture only. It excludes the directional pass
and PC post-processing. It cannot certify the GXM result. The optical response still
uses the fit described above. See `decomp/g30-visual-rules.tsv` for the export hashes.

## Limits and reuse
The fit, BC1 quantization and flat mesh normals are approximations. Welded vertices share one frame.
Patterned opacity stays baked. The three lobes share the existing irradiance, so independently coloured
directional light maps and normal-map perturbations remain outside this path. Movers, decals, masked,
additive and lamp-lit draws and material replacements retain their existing handling.
The measurements above describe source data before visibility and LOD selection. A matched PC frame
comparison is still pending. Keep reflections off by default until the Office GPU timings and
Flight and chapter 2 loading times have been measured again on Vita with this build.
