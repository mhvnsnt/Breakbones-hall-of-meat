---
title: Give hot property names two ways per set
kind: perf
scope: engine
status: host-proven
commits: [aaf30ed8]
files: [src/core/world.cpp, src/core/world.h, tests/unit/test_player.cpp]
games: [Mirror's Edge]
---
## Problem

Competing spellings evicted names before the next property lookup. The baseline had 256 direct-mapped slots.

## Cause

World::prop_of hashes the address of the name. A collision used to reset all four class bindings.

## Change

Use 512 sets with two ways each. On a hit or insertion, nominate the other way for eviction.

## Why it is safe

Keep the spelling comparison for mutable buffers, the exact class test, cached misses and the generation and binding revision checks. Clear both ways on invalidation.

## Proof

Run amr_unit_tests world_property_cache_rechecks_both_colliding_spellings. It passed. Count non-null prop_of queries after refresh_property_cache and class hits at the early return in separate host builds before and after the cache change. Replay me_pad_bench with the five wave5-props tapes, including startup. All frame hashes matched. Vita cross-build passed.

## Gain

| Scene | Host hit rate and tick (us) | Vita |
| --- | --- | --- |
| Rooftop | 79.72% → 96.42%, 1292.1 → 1342.1 | not measured |
| E3 | 79.61% → 97.04%, 1048.4 → 895.0 | not measured |
| Plaza | 83.40% → 96.43%, 1053.9 → 764.0 | not measured |
| Paper | 88.78% → 96.61%, 437.0 → 431.4 | not measured |
| move30 | 77.78% → 97.55%, 1514.0 → 1396.5 | not measured |

The following Vita measurements apply to the **whole of me/opt-3 plus me/opt-2** (3dbbc851 → 36b2457a, three passes each). They cannot isolate this change.

| Route | FPS | Late frames | p95 ms | tick ms | snapshot ms | skin ms |
| --- | --- | --- | --- | --- | --- | --- |
| E3 | 25.88 → 28.39 | 78.2 → 15.5% | 45.4 → 39.4 | 32.63 → 28.16 | 3.92 → 3.05 | 25.59 → 20.89 |
| Rooftop | 28.57 → 29.04 | 23.6 → 13.7% | 43.1 → 40.0 | 29.22 → 26.46 | 1.67 → 1.04 | 6.85 → 6.62 |
| Plaza | 28.77 → 29.07 | 22.3 → 21.3% | 42.3 → 39.6 | 26.34 → 23.67 | 2.30 → 1.94 | 4.63 → 4.45 |
| move30 | 29.31 → 29.40 | 13.0 → 9.6% | 41.6 → 37.6 | 29.91 → 26.79 | 1.80 → 1.15 | 10.41 → 9.47 |
| Paper | 29.86 → 29.95 | 0.3 → 0.4% | 33.5 → 33.5 | 10.62 → 8.89 | 1.92 → 1.21 | 8.32 → 8.14 |

## Limits and reuse

Rooftop tick time rose by 50 us despite the hit-rate improvement. The apparent 27% Plaza reduction is likely affected by host noise. Neither timing establishes a device gain. Pointer layout affects conflicts. Timings are medians of three per-run frame medians on a shared WSL host with concurrent builds. Additional storage is 768 entries plus 512 victim indices per world. Re-cook data after changing core.
