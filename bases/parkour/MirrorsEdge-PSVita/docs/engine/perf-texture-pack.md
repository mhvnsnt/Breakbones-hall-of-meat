---
title: Pack the textures of a scene in the GPU's own layout
kind: perf
scope: engine
status: host-proven
commits: [7082179c, 45108fc5, f3f808b7, 79ced37c]
files: [src/vita/texture_pack.h, src/vita/texture_pack.cpp, src/vita/scene_texture_stream.cpp, tools/me_pack_textures.cpp]
games: [Mirror's Edge]
---
## Problem
A scene opened hundreds of small texture files and rearranged each one in memory order for the GPU while loading.

## Cause
One file per texture is good for the cook, but each open costs time on the card, and the swizzle (the Z-order used by
the GPU) is work that never changes.

## Change
`me_pack_textures` writes one pack per scene (magic `VTP1`): an index, then the bytes ready for GXM in LZ4 blocks of
256 KiB. The data is in two spans: textures shared with the neighbour scene and local ones. When the shared span is
the same as the one in video memory, it is not loaded again. Video memory is only written, never read.

## Why it is safe
The pack knows the names, sizes and generation of the loose textures it was made from. If they differ, or a block
checksum fails, the partial output is dropped and the loose files are used.

## Proof
Unit tests write and read packs, change the catalog generation and damage a block.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Mirror's Edge Flight E0, texture phase, repeated start | not measured | 14,446 -> 5,361 ms (builds W4 to Wave 1, whole builds) |

Source: `wave1-ee63989` report. The packs were bound to the shared catalog between these builds (f3f808b7).

## Limits and reuse
Generic. Card use grows if many scenes share textures and each pack repeats them.
See also [texture layout traps](platform-gxm-texture-layout.md).
