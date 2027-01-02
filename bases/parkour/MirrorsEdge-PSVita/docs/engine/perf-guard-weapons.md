---
title: Reuse guard weapon vertices across output slots
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [d79c4220]
files: [src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h]
games: [Mirror's Edge]
---
## Problem

E3 skinned 48,735 NPC and attachment vertices per frame on average.

## Cause

The second output slot could not see the current guard weapon pose in the first slot.

## Change

Cache each guard weapon row in CPU memory, publish its serial after worker completion and copy it to a stale slot. The player weapon still skins directly.

## Why it is safe

Guard serials are unique across the cast. Row reassignment changes the serial. No GPU buffer is a copy source and the destination follows the same renderer fence.

## Proof

Run the host target `me_pad_bench ROOT STAGE CHAPTER PAD FRAMES` with the
FRA banks and the wave5-props tapes. Use SP01a for roof30 (970 frames) and
SP01b for e3 (240), cp_plaza (900) and paper (900). Each time below is the
median of three per-run frame medians in microseconds on a shared WSL host.
Concurrent builds affect these numbers. Compare the final state hashes in
that order against 9f443fd0 with the harness from 051519f1. They matched
`ac85417f274ff370`, `fb37e2f1cb751d89`, `ada9366d14050a79` and `c1983a8e599a7ae6`.

Append a proof prefix and compare the .draws files with `cmp` against the previous
commit. All row mesh IDs and vertex bytes matched. The data-backed
`me_sp01_vita_factory_npcs_skin_and_pt2_zone_swap` test passed, including
a second destination with zero extra skinning. E3 mean skinned fell to 33,636.

## Gain

| Scene | Host skin_us | Vita |
| --- | --- | --- |
| Rooftop | 134.42 → 144.74 | not measured |
| E3 | 721.89 → 690.61 | not measured |
| Plaza | 133.03 → 135.78 | not measured |
| Paper | 257.22 → 277.30 | not measured |

E3 uploaded vertices stayed at 67,709 per frame in both builds. The row-specific stream selection supersedes the guard weapon copy in the default path.

The following Vita measurements apply to the **whole round one branch** (9f443fd0 → 3dbbc851). They cannot isolate this change. Source logs are in `pt4-astra/devices/wave7-props/frames`, read with `tools/frame_probe.py`. Each build ran three passes except the two baseline move30 passes. Paper had three passes per build.

| Route | FPS | Late frames | p95 ms | p99 ms |
| --- | --- | --- | --- | --- |
| E3 | 23.76 → 25.89 | 88 → 78% | 50.9 → 45.4 | 99 → 90 |
| Rooftop | 27.97 → 28.57 | 34.6 → 23.5% | 44.7 → 43.1 | 58.7 → 56.8 |
| Plaza | 28.29 → 28.76 | 24.3 → 22.2% | 43.9 → 42.3 | 65.8 → 46.4 |
| Paper | 29.83 → 29.86 | 2.5 → 0.3% | 33.7 → 33.5 | 38.3 → 33.7 |
| move30 | 29.08 → 29.31 | 17.5 → 12.9% | 43.0 → 41.6 | 50.6 → 49.0 |

## Limits and reuse

Costs up to eight extra CPU vertex arrays. Check memory headroom and skin time on hardware. Host results are mixed.
