# Bounded mip-safe RGB9E5 lightmaps (DN)

`run.cfg lightmap_format rgb9e5` remains the default. The opt-in
`lightmap_format rgb9e5_mip` accepts converted mip-safe atlases and rejects
lightmap payloads above 30,000,000 bytes before CDRAM allocation. This is an
option-(c) memory candidate, not acceptance of a compressed format or console
image quality. No scene selection or resolution reduction happens at runtime.

Convert with `amr_meshes --bake-irradiance --lightmap-format rgb9e5_mip`.
Use `--irradiance-samples 1 --irradiance-divisor 4` on the DD W1 worst set;
retain the default 2x samples and divisor 1 for L1 (22,020,096 bytes).
Without the format switch, the converter's bytes and one-texel padding stay
unchanged. Package each VSC with its own adjacent `textures/` directory.
Never mix old and new atlases: the UV placements differ.

Each rectangle has eight duplicated edge texels on each side and an
8-texel-aligned origin/extent. Three levels (base, half, quarter) are stored.
Box filtering averages decoded linear HDR values, then repacks RGB9E5.
Even at level 2, two gutter texels remain and bilinear taps at chart bounds
cannot cross into a different chart. The chain deliberately stops there;
a full atlas tail would blend unrelated charts. GXM clamps to the stored
levels. The synthetic conflicting-scale chart test samples chart corners
and interiors at all three levels. Character probes still use the base map.

RGB9E5 decoding and interpolation stay in texture hardware. Added fragment
instructions: zero; shader binaries and CX's PC resolve are unchanged.
Atlas mips are mandatory under the new format, independently of diffuse
`scene_mips`. A multi-level RGB9E5 file with the old run.cfg selection fails
explicitly rather than silently loading a base level.

The host preview samples only the base level: paired PNGs measure the new
grid, not trilinear/minification parity. Firmware texture initialization,
filter selection, shadow banding, seams and quality need console acceptance.
RGB9E5 itself retains HDR precision; a smaller grid can still lose spatial
detail. No PC exposure or implicit 2x correction has been fitted.

Host-only compression diagnostics use `--preview-textures DIR` with
`--preview-lightmap-encoding dxt1_range32|dxt5_rgbm32`. They override preview
sampling only: written scenes, bakes and probes retain the selected bake.
The DXT1 prototype has a fixed range of 32; DXT5 uses per-texel RGBM with
M=ceil(max(RGB)/32*255)/255. Decode is after bilinear sampling, including
alpha. These modes are not accepted by run.cfg and have no deployed GXP.
A mip-safe compressed implementation needs separately encoded linear-filtered
mips plus the same chart padding/alignment; base-only diagnostic payloads
must not be used as a console compressed kit.
