---
title: Prefetch actors without changing callback order
kind: perf
scope: engine
status: host-proven
commits: [a95ec10d]
files: [src/core/world.cpp, src/core/actor_collision.cpp]
games: [Mirror's Edge]
---
## Problem

The Rooftop tape ended with 4,414 actors. Its host tick median before this change was 1,907 us.

## Cause

Each actor visit chases the actor and property block before reading live flags. Teleports also scan the snapshot.

## Change

The original loop prefetched actor headers twelve slots ahead and property blocks six ahead. The filtered tick list removes both prefetches. On Vita the first 32-byte line misses the props pointer at offset 52, and fetching it separately adds another dependent read. Test bCollideActors before the destination liveness test.

## Why it is safe

Use the same snapshot with the same order. Only addresses are prefetched. Re-read all values at the original callback boundaries. Actor storage must outlive a snapshot.

## Proof

Run the host target `me_pad_bench ROOT STAGE CHAPTER PAD FRAMES` with the
FRA banks and the wave5-props tapes. Use SP01a for roof30 (970 frames) and
SP01b for e3 (240), cp_plaza (900) and paper (900). Each time below is the
median of three per-run frame medians in microseconds on a shared WSL host.
Concurrent builds affect these numbers. Compare the final state hashes in
that order against 9f443fd0 with the harness from 051519f1. They matched
`ac85417f274ff370`, `fb37e2f1cb751d89`, `ada9366d14050a79` and `c1983a8e599a7ae6`.

Both `amr_unit_tests actor_touch` cases passed, including a teleport with the
collision flag changed twice.

## Gain

| Scene | Host tick_us | Vita |
| --- | --- | --- |
| Rooftop | 1907.43 → 1620.31 | not measured |
| E3 | 2134.38 → 1568.65 | not measured |
| Plaza | 1392.22 → 1207.42 | not measured |
| Paper | 564.31 → 550.70 | not measured |

The following Vita measurements apply to the **whole round one branch** (9f443fd0 → 3dbbc851). They cannot isolate this change. Source logs are in `pt4-astra/devices/wave7-props/frames`, read with `tools/frame_probe.py`. Each build ran three passes except the two baseline move30 passes. Paper had three passes per build.

| Route | FPS | Late frames | p95 ms | p99 ms |
| --- | --- | --- | --- | --- |
| E3 | 23.76 → 25.89 | 88 → 78% | 50.9 → 45.4 | 99 → 90 |
| Rooftop | 27.97 → 28.57 | 34.6 → 23.5% | 44.7 → 43.1 | 58.7 → 56.8 |
| Plaza | 28.29 → 28.76 | 24.3 → 22.2% | 43.9 → 42.3 | 65.8 → 46.4 |
| Paper | 29.83 → 29.86 | 2.5 → 0.3% | 33.7 → 33.5 | 38.3 → 33.7 |
| move30 | 29.08 → 29.31 | 17.5 → 12.9% | 43.0 → 41.6 | 50.6 → 49.0 |

## Limits and reuse

Prefetch distances are hardware dependent. Measure tick on actual Vita hardware before attributing changes to prefetch. Requires recook.
