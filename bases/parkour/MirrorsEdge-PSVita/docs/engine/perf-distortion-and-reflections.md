---
title: Prefetch distortion fields and reuse surface programs
kind: perf
scope: engine
status: host-proven
commits: [44bad6953986f6bdd1f117ce09d0bedfbe3c2a8d]
files: [src/vita/render.cpp, src/vita/render.h, src/vita/render_surfaces.cpp, src/vita/render_surfaces.h, src/vita/render_mirror.cpp, src/vita/render_second.cpp, src/vita/render_reflections.cpp, src/vita/render_pipeline.cpp, tests/render/surfaces.cpp, tests/render/test_surfaces.py, tests/render/replay_surfaces.cpp, shaders/distort_add_v.cg, shaders/distort_add_f.cg, shaders/distort_apply_f.cg, shaders/tex_water_distort_f.cg, shaders/particle_clear_f.cg, tests/render/distortion.cpp, tests/test_shader_stages.py, decomp/g32-distortion-rules.tsv]
games: [Mirror's Edge]
---
## Problem
Four draws on Avenue bound the same displacement field four times and shared one set of buffers with the preceding frame.
At the checkpoint, moving UVs accounted for one draw of 14 triangles. The plastic dividers added four distortion draws
of 4,692 triangles in total, a full-screen clear and a full-screen resolve.

## Cause
In g31 the generic switch was off. An active field required two additional scenes, a textured full-screen clear
and a dependent scene sample on every resolve pixel. The field and water programs issued one and four explicit
samples respectively. These are static costs on the SGX543 path. There is no isolated device timing for this change.

The two divider materials have identical field bytes and sampling parameters. The renderer keyed uploads by material
identity and bound the field for each draw. With the [GPU pipeline](perf-gpu-pipeline.md), reusing the same scratch
buffers could stall submission until the previous frame finished. The accumulation pass also inherited the forced
depth store from the opaque pass. Elsewhere, the planar mirror rebound both programs for every ordinary material draw.

## Change
- Test the entire streamed group against the current frustum, applying the mover transform. Skip the two extra scenes
  when no field survives. Apply the same visibility test to the surface that displays a planar mirror.
- Share adjacent fields when their bytes, scale, tiling and pan agree. Remember immutable uploads per bank with weak
  references. Reuse unchanged matrices and moving UV uniforms within the same program and projection.
- Prepare the two colours and 64 fields in `USER_RW_UNCACHE` when publishing materials with an enabled field or water.
  With pipelining, prepare the spare at that point too. Track the last fragment submission for each bank.
  On spare allocation failure, wait for the single bank's reader. The draw no longer loads programs or allocates targets.
- Use the existing four-byte smoke clear with the scene quad. It has no texture or tint. Move the unwrapped affine
  field transform to `distort_add_v` and update both the matrix and field on a field change, including the same mover.
  Use the four coordinates already produced by `tex_water_v` for both water passes. Both accumulators emit zero below
  the SM3 length threshold. The resolve keeps its dependent scene lookup before ordinary translucency.
- Disable forced depth storage only on the accumulation pass. Both accumulation and translucency load opaque depth.
- In the mirror view, bind only changed vertex and fragment programs. In the main view, skip repeated opaque
  reflection selection for consecutive static draws of the same material and lightmap, excluding lamps and decals.

## Why it is safe
Accumulation disables depth writes and keeps stencil. The original depth store policy still applies to translucency
and post-processing. Lists longer than 64 draws keep the original admission order and field identity rules so clipping
cannot admit a previously excluded field. Reflection runs retain draw order. People, haze and added light invalidate
the mirror program cache. The switches retain their defaults. The affine transforms commute
with perspective-correct interpolation in exact arithmetic. The sampler still repeats the field and clamps the two
scene targets. Zero leaves all four destination channels intact under ONE + ONE with depth writes disabled.

## Proof
Run `python3 -B tests/render/test_surfaces.py` for bank retirement, field equality and lifetime, program transitions
and compiled shader budgets. It compiles the Cg field and resolve expressions and the water packing step as C++17.
The test covers every U8 XY pair at four scales, threshold neighbours, signed saturation, three seeded UV sets,
zero displacement and all four clamp boundaries. `python3 -B tests/test_shader_stages.py` checks the water varyings.
See the [SM3 byte ranges](../../decomp/g32-distortion-rules.tsv). The private probe in `tests/render/replay_surfaces.cpp` uses streamed scene cooks with
shared textures and mirrors. It checks each rejected field against its published indices and compares the ordered
opaque reflection draws and programs with and without the shortcut, under both reflection settings.

## Gain
Host static counts from `tools/gxp_cost.py` compare the programs with c37ae8e18. Each instruction pair is
primary/secondary. Preloading changes scheduling. It leaves the number of mask and field samples unchanged.

| Program | Instructions before → after | Explicit SMP before → after | Prefetched before → after |
|---|---|---|---|
| Field vertex | 11/0 → 9/0 | 0 → 0 | 0 → 0 |
| Field accumulation | 20/2 → 15/2 | 1 → 0 | 0 → 1 |
| Water accumulation | 78/2 → 65/4 | 4 → 0 | 0 → 4 |
| Clear, alpha test or opaque HSR | 14/0 or 6/0 → 2/0 | 0 → 0 | 1 → 0 |
| Resolve | 5/0 → 5/0 | 1 → 1 | 1 → 1 |

At 960 × 544 the new clear removes 522,240 logical texture samples per active frame. Vita time is unmeasured.

Earlier host replay used 960 by 544 pixels, a 90 degree horizontal field of view and baked transforms. The eight headings
at each checkpoint were 45 degrees apart. The mirror probe faced the plane from 120 units away.

| Work counted | Host, before → after | Vita |
|---|---|---|
| Avenue, checkpoint | Field binds 4 → 1, matrix uploads 4 → 1, resolves 1 → 1 | Unmeasured |
| Boat, CarDeck, eight headings | Field draws 64 → 9, resolves 8 → 4 | Unmeasured |
| Factory, Arena, 150 static opaque mirror draws | Vertex binds 150 → 2, fragment binds 150 → 8 | Unmeasured |
| Factory, Pursuit, 141 static opaque mirror draws | Vertex binds 141 → 2, fragment binds 141 → 8 | Unmeasured |

The opaque selector skipped 256 repeated selections at CarDeck and 70 in the Scraper lobby, or 168 and 65 with
`reflections_strong`. Host selector timings varied by scene. These counts do not establish a frame-time gain.

## Limits and reuse
Moving UVs to the vertex stage can change rounding near texel and mip boundaries. The numerical test excludes
hardware interpolation, filtering, depth and blending. The PC program at 834395 also checks scene depth at a
displaced coordinate. The cooked field path still tests depth at the mesh only. Particle and HUD distortions
do not enter this pass. Deploy the new vertex and both accumulation fragments with the matching renderer.

At 960 by 544 the optional bank needs 4,308,992 bytes of main memory. A visible field still requires two extra
scenes and a resolve. The replay omits gameplay visibility, material replacements, lamps and characters. For a device
comparison, run the same route with moving UVs and distortion separately and together. Compare frame times with
the renderer's field uploads, waits, resolves, program binds and CPU submission times.
