---
title: Skin characters on the CPU with NEON and several threads
kind: perf
scope: engine
status: host-proven
commits: [98846ebf, 5c7ec44d, 2aec9bc9, f7154d6c, a12c26ca]
files: [src/vita/skin_neon.h, src/vita/skin_workers.h, src/vita/skin_workers.cpp, src/vita/npc_cull.cpp, src/vita/me_skin.h]
games: [Alice, Mirror's Edge]
---
## Problem
The skinning of eight characters took 10.88 ms of a 28.39 ms frame on the Vita (Alice L1, 2aec9bc9).

## Cause
UE3 skeletons have about 100 bones with four influences per vertex. This does not fit in the uniforms of the Vita GPU,
so vertices are computed by the CPU, and the first version used one thread and scalar code.

## Change
- Vertices are packed at load in 48 bytes, with position factors ready.
- `skin_neon.h` blends the matrices and writes blocks of 64 vertices in cached memory, then copies them to the GPU
  buffer. The GPU buffer is never read.
- One list of work per frame: the player in chunks of 256 vertices and one item per character. Items go to the least
  loaded of two or three threads, with one wait at the end.
- A character out of the view (bind-pose sphere, 25 % larger) is not posed, skinned or drawn.
- For Mirror's Edge, positions and normals are made in one pass.

## Why it is safe
Threads get a copy of the pose and write in separate ranges. No estimate instructions (reciprocal, square root) are
used. Weights that are zero, or bones that are not valid, follow the scalar rules.

## Proof
900 poses give the same bytes with one, two and three threads. The NEON code is compared with the scalar code with a
tolerance, not bit for bit.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Alice and outfits, one to three threads | 0.221 -> 0.095 ms | not measured |
| Alice L1, characters kept after culling | 18,537 -> 5,541 vertices per frame (median) | before: 10.88 ms; after: not found |
| Mirror's Edge rooftop tape, skin per frame | not measured | whole builds: Q11 8.153, Q14 7.002 ms |

## Limits and reuse
The scalar code is still the default for Alice (`skin_neon = false`), as [SKIN_NEON.md](../SKIN_NEON.md) says; Mirror's
Edge always uses NEON. The document asks for a console comparison of both: not found.
