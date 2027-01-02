---
title: A diffuse texture declares which sampler transfer it needs
kind: format
scope: engine
status: proposed
commits: []
files: [src/core/texture.h, src/core/texture.cpp, src/host/bc1_encode.h, src/vita/texture_pack.cpp, src/vita/render.cpp, tools/me_path_view.h, tools/me_sp01_cook.cpp, tools/me_stream_pack.cpp, tools/diffuse_budget.h]
games: [Mirror's Edge]
---
## Problem
A scene may mix diffuse pictures that expect a software transfer with pictures encoded for an sRGB sampler.
Applying both transfers darkens the scene. The choice must survive packing and level changes.

## Cause
The old VTX1 colour bit alone selects the Xbox piecewise decoder. That decoder sees an already filtered sample.
The GXM sRGB sampler instead converts each RGB tap before interpolation.

## Change
Byte 7 retains bit 0 for colour and bit 1 for V clamping. Bit 2 together with bit 0 requests GXM BGR gamma.
Flags 0 and 2 are linear, 1 and 3 use the shader, 5 and 7 use the sampler. VTP1 and VLP carry the same byte.
The texture digest includes it. Alpha is always linear.

Use `me_sp01_cook --srgb-textures` for static opaque and masked diffuse materials on the lightmap path.
Native PC colour blocks keep their codes. The graph encoder applies the sRGB transfer after filtering each mip
in linear light. The renderer uses the same software decode decision for the sort key, half shaders, lamps and
the full precision material uniform.

For a measured chapter, run `me_stream_pack --diffuse-budget spans.tsv scores.tsv > plan.tsv`, then
`me_sp01_cook DATA OUTPUT --srgb-textures --diffuse-budget plan.tsv` with the normal scene arguments.
Use 128 as the fallback. The layout TSV has one P row per pool in enum order, B rows with bank index and free bytes,
and I rows with image key, resident mask, bytes and light flag. L rows are ignored. The score TSV has no header.
Each row gives material, three image keys (128, 256, 512 or a dash for the missing last key), visible pixels,
three triples of width, height and packed bytes, then the 128 and 256 mean absolute errors against the best image.
Each accepted step emits a cap and material separated by a tab. Later 512 steps supersede 256.

## Why it is safe
Legacy cooks remain the default. Vertex light, films, independent emission samplers and dedicated effects keep
their existing contracts. The planner merges resident masks and reruns the packer's placement and bank allocation
after each candidate. Packing and checking a chapter with hardware gamma also enforce two MiB free in video memory
after the objectives page. A misprediction fails before publication.

## Proof
Run `amr_unit_tests --no-skip me_phase2a` and `python3 tests/test_shader_stages.py`. The cases cover VTX1
readback, packed descriptor flags, dark colours, interpolation, alpha and promotion dependencies.
The six far facades of Flight, cooked from the PC packages with the option, read back in the scenes of E0 and E2: mean red within
1.2 codes and tint within .7 of the light in the exact sRGB curve. Codes of the old transfer in their place are up to 4.8 off in red.
The image check against the PC captures was green on the same cook (148 surfaces).

The ordinary core revision rules in [cooked file identity](format-cooked-file-identity.md) still apply.

## Limits and reuse
A plan is specific to its measured material names, visibility, level masks and free banks. A name can represent
several images. Recheck the actual pack after every cook. A material that the route never sees gets no promotion.
A pre-filter decoder and a post-filter decoder can differ substantially at high-contrast edges. The transfer-only
bound on a uniform patch does not apply to those edges or to independently compressed BC blocks.
