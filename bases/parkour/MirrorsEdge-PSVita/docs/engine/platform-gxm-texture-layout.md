---
title: Respect the texture layouts that GXM really accepts
kind: platform
scope: engine
status: host-proven
commits: [0be58fb7, 6a77dc7b, 76e5c8e2]
files: [src/core/gxm_swizzle.h, src/core/gxm_swizzle.cpp, src/vita/me_hud_gxm.cpp, src/core/texture.cpp, tools/me_diffuse_material.h, tools/me_sp01_cook.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Textures that are right in the cooked file appear black, with red and blue swapped, or opaque on the console.

## Cause
Four different reasons, all found in this project:
1. compressed textures cannot be linear; they need the swizzled layout, with sides that are powers of two;
2. UE3's `A8R8G8B8` is B, G, R, A in memory, which GXM calls `U8U8U8U8_ARGB`, not `BGRA`;
3. the Xbox cook stores its smallest mips packed in one tile. Read as a normal mip level, it is black;
4. the format `UBC3_1BGR` replaces alpha with 1, so transparent glass becomes solid.

## Change
`gxm_swizzle_mip` reorders pixels or 4 x 4 blocks in Z-order at cook time, also for rectangles. The format table was
corrected. The texture writer stops before `MipTailBaseIdx`, and readers drop a last level that is all zero. Glass with
one constant alpha is stored as DXT1 with the opacity in the material.

## Why it is safe
The swizzle is a permutation, tested in both directions.

## Proof
Unit tests `gxm_swizzle_*` (known 4 x 4 table, rectangles, 512 x 128 blocks, round trip), and a material test on the
office glass.

## Gain
Correct picture, not speed.

## Limits and reuse
Points 1, 2 and 4 are for every game; point 3 for Xbox 360 cooks. Textures whose sides are not powers of two must be
resized offline. Speed side: [texture packs](perf-texture-pack.md).
