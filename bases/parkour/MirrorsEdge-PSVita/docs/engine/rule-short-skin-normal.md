---
title: Normalise a blended normal before the shader can take it for none
kind: rule
scope: engine
status: host-proven
commits: [a3489828]
files: [src/vita/alice_file.h, src/vita/me_skin.h, src/vita/skin_neon.h, src/vita/skin_kernel.cpp, tests/unit/test_me_skin_perf.cpp]
games: [Mirror's Edge, Alice]
---
## Problem
A few vertices of a skinned character were lit from above, whatever the light of the room.

## Cause
`tex_char_v.cg` reads a stored normal shorter than 0.5 as "no normal" and takes +Z in its place. The skinning kernels
normalise a blend that is short, but their limit was 0.5 × 0.988 = 0.494: it counted the headroom of the bind normals,
which the shader does not know. A blend between 0.494 and 0.5 was stored as it was. Rounding to a byte can shorten a
stored normal by 0.007 more, so a blend a little above 0.5 could fall under it too.

The proof of the GPU kernel (`gpu_skin_proof`, branch `me/gpu-skinning`) counted 1,470 such normals in 74,953 poses of
Flight, 1,007 of them on the player.

## Change
One constant, `kShortNormal`, is the limit of every kernel: 0.5 plus the largest loss of the rounding, in the units of
the stream. A blend under it takes the exact normalise.

A bone may shrink a normal to 0.57 of its length, no longer 0.55, before `SkinPalette` gives up its short cut for rigid
vertices.

## Why it is safe
Only the length of the stored normal changes, and the shader normalises it. The direction is the same or closer. All
the kernels share the constant, so they still give the same bytes. The exact path was already there for shorter blends.

## Proof
`me_skin_normals_never_read_as_absent` skins 102,400 blends of two bones with the four kernels. No stored normal is
shorter than 0.5, and each one points where the exact blend does. With the old limit 1,683 of the 409,600 results are too
short.

`me_skin_lines_match_the_split_kernel` still finds the same bytes in both layouts.

## Limits and reuse
Any port that packs a normal and lets a shader guess that it is absent needs the limit of the shader, not of the bind
data. A flag for "no normal" would need no limit at all.

One prop of Plaza, `cast-Escape_Plaza_Art-5773`, is stretched so much that its normal leaves the range of a byte. That
is another fault and it is still there.
