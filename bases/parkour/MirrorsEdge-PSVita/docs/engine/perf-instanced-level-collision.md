---
title: Cook the collision of each level offline, as instanced meshes
kind: perf
scope: engine
status: host-proven
commits: [3459acfa, 04de58c0, 78a91243, 61d3a938, b0f438d0, 9f3971dd]
files: [src/core/collision_cook.cpp, src/core/collision_instanced.cpp, src/core/collision_instanced.h, src/core/level_collision.cpp, src/core/lz_block.cpp, tools/cook_level_collision.py]
games: [Alice, Mirror's Edge]
---
## Problem
Building the collision world at boot took 305.6 ms for one level and 3,155.7 ms for another on the host
(3459acfa). Streaming a level rebuilt the tree of all levels. One level alone used 103.76 MB in the first
per-level format (c7d582a7).

## Cause
Every placed mesh was copied in world space, then one tree was built over all triangles.

## Change
Three formats, in the order they were made. The last one is used by Mirror's Edge:
1. ACC1: the final arrays of the whole world, no pointers, LZ4 blocks. `lz_block.cpp` splits bytes by plane
   when that compresses better.
2. ALC1: one file per level with its own tree. Adding or dropping a level touches nothing else.
3. ALC3: one copy of each mesh with a local tree, plus 128-byte instances (matrix, box, owner). A tree over the
   instances. Terrain is a height grid.

A sweep projects local boxes to the world, then tests triangles **in world space, with the corners computed as
the original build computed them**. ALC3 also stores, for each triangle, its rank in the ALC1 traversal: at
equal hit time the lower rank wins, whatever order the instances are visited in.

## Why it is safe
The cook runs the runtime's own builder and compares every byte or every corner before writing. The file key
contains the algorithm version, configuration and package hashes, and all placed inputs. A change in the
collision parser or in its rules needs a new algorithm version by hand. Loading checks a checksum, index ranges,
tree shape and finite boxes. A missing ALC3 file is an error, not a slow rebuild.

## Proof
`tools/cook_level_collision.py` round trip; `--collision-cache-verify` recomputes the hash of the world corners.
9f3971dd: 900 hashes of one level and eight tapes of another match.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Alice L1, collision build at boot (ACC1) | 305.6 -> 42.0 ms | not measured |
| Alice W1, collision build at boot (ACC1) | 3,155.7 -> 178.5 ms | not measured |
| Alice L1, file size, ACC1 v2 -> v3 | 36,599,676 -> 13,588,143 bytes | before: 10.3 s collision phase; after: not found |

## Limits and reuse
Alice defaults to ACC1 (`level_collision 0`), because per-level trees change which of two contacts at the same
time wins: 2,046 of 20,000 random queries on L1 (78a91243). Mirror's Edge uses ALC3 with that order as its
reference. For a new game, start with ALC3 and validate against PC recordings.
Detail: [LEVEL_COLLISION.md](../LEVEL_COLLISION.md), [COLLISION.md](../COLLISION.md).
