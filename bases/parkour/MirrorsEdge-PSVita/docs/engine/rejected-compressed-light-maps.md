---
title: Store the baked light maps in DXT formats
kind: rejected
scope: engine
status: rejected
commits: [89ba618e]
files: [src/vita/scene_file.cpp, src/vita/render.cpp, src/host/irradiance_bake.cpp]
games: [Alice]
---
## Problem
Light maps in `RGB9E5` use 4 bytes per texel, 22,020,096 bytes for Alice L1 with its mips.

## Cause
Light has a range larger than 1, which DXT formats cannot hold directly.

## Change
Two encodings were tried on the host only: DXT1 with a fixed range of 32, and DXT5 with a multiplier in alpha. A third
option, `rgb9e5_mip`, keeps the format, adds two mip levels and a border of 8 texels to each chart; it is in the code, off
by default.

## Why it is safe
The DXT versions decode after the texture filter, which is wrong at the border of two multipliers. A full mip chain mixes
charts that are not neighbours in the scene, so it stops at the third level.

## Proof
Host pictures only ([LIGHTMAP_MIPS.md](../LIGHTMAP_MIPS.md)).

## Gain
Not measured on the Vita. DXT1 would use 8 times less memory than `RGB9E5`, by definition of the formats.

## Limits and reuse
Accept only after a comparison of pictures on the console, in dark scenes.
