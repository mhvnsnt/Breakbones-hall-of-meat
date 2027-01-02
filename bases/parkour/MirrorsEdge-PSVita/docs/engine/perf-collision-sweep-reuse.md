---
title: Reuse the static geometry found by nearby sweeps
kind: perf
scope: engine
status: host-proven
commits: [966e03bf, 31e6f4c8, 1690ea3d, 5c7430e8, 928a8bb9, 2d5a7cb5]
files: [src/core/level_collision.cpp, src/core/level_collision.h, src/core/collision.cpp, src/core/collision_instanced.h, src/core/movement.cpp, tests/unit/test_level_collision.cpp]
games: [Mirror's Edge]
---
## Problem
A walking pawn makes many short sweeps at almost the same place in one frame: move, step up, step down,
floor check, camera. On the rooftop tape of Mirror's Edge, collision was 13.913 ms per frame on the Vita at
build Q11 (`q11-b1005ad/hardware-report.md`).

## Cause
Each sweep walked the instance tree of every streamed level, then the mesh trees, to find the same few meshes.

## Change
Four caches, each one narrower than the one before:
1. `LevelCollisionWorld::nearby`: 24 windows of +-128 x 128 x 224 units. A window holds the list of instances
   that overlap it, in traversal order. A sweep that fits inside with a 2-unit margin uses the list.
2. `alc3::ProjectionCache`: the projection of a rotated instance's box and faces on the world axes.
3. `alc3::SweepMemo` stores 512 exact mesh sweep results across a collision world. The key includes the
   level slot, placement, raw query bits, limits, incoming best hit and live eligibility mask.
   The path_slow switch keeps the original 64 rows per geometry and its original hash.
4. `SweepCache::Leaves`: the leaves of a mesh near the pawn.

Slab directions are computed once per sweep. A pawn that did not move keeps its floor contact when its base
is world geometry and no floor check is forced (`src/core/movement.cpp`).

## Why it is safe
The windows store candidates, never a result: actor flags are read again for each sweep. The exact cache is
keyed on bits and includes the incoming best hit, because that changes which triangle wins a tie. Movers and
multi-hit queries bypass it. Windows are cleared when a level is added, dropped or a mesh is replaced. A trace
started from inside a live filter does not use the window in use (`visiting_window_`). Traversal order and
arithmetic are unchanged; reordering is not allowed, see
[the rejected entry](rejected-collision-tree-reordering.md).

## Proof
Golden replay `me_sim_perf` and the exact PC movement tapes keep their hashes. Unit tests compare each cached
sweep with the plain one. The slot-reuse test queries two identical placements at different heights,
drops both and replaces slot zero with a third height. Five tapes matched aeb0ff5f on all frame hashes,
draws, traces and prop bytes with binding and path checks enabled.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Mirror's Edge rooftop tape, collision per frame | not measured in isolation | whole builds: Q11 13.913, Q12 8.903, Q13 7.960 ms |

966e03bf, 31e6f4c8, 1690ea3d and 928a8bb9 were already in Q11. Only 5c7430e8 entered between Q12 and Q13, with
other changes. So the part of this technique is not known.

Host Plaza frames 796–899, walk time in three alternating runs with timers. The median was 178.5 µs
for the original table, 182 µs for 256 shared rows and 152.5 µs for 512. Host load varied.
The larger table has no Vita timing yet.

## Limits and reuse
Only the world’s simulation thread may use its trace scratch. Each world owns its table. Adding,
forgetting, replacing or dropping geometry discards the table with the windows, so address reuse
cannot revive a hit. Normal mode allocates 50 KiB once on demand and removes the old 6 KiB per
active geometry. Stationary probes benefit most. Measure cache pressure on the Vita.

Needs per-level instanced collision ([ALC3](perf-instanced-level-collision.md)). The window sizes fit a
human pawn with short steps; a vehicle or a flying pawn would miss them and simply take the normal path.
