---
title: Warm Flight checkpoint cues and cache music bank fields
kind: perf
scope: game
status: host-proven
commits: [66d34119]
files: [src/core/kismet.cpp, src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/vita/me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem

Direct Flight saves still read 10 waves at E3 and 30 at Plaza after startup prefetch. A music crossfade can also search the entire linker.

## Cause

The Flight warm list spends the 16 MiB budget on the skipped approach. Kismet::crossfade_music_activated resolves VarName for every candidate.

## Change

On a direct Continue into Flight zones 3 and 8, replace the unused startup plans with cue labels from the resident maps. Reserve essential movement, death and Plaza music first. Cache MusicTrackBank and VarName by class in a 64-slot table local to the fallback search.

## Why it is safe

Only the startup worker is discarded at Continue. The mixer retains playing assets and captions. The same planner counts resident bytes. The field table expires after the search, checks its class on every collision and keeps linker order and first match.

## Proof

Run the host target `me_pad_bench ROOT STAGE CHAPTER PAD FRAMES` with the
FRA banks and the wave5-props tapes. Use SP01a for roof30 (970 frames) and
SP01b for e3 (240), cp_plaza (900) and paper (900). Each time below is the
median of three per-run frame medians in microseconds on a shared WSL host.
Concurrent builds affect these numbers. Compare the final state hashes in
that order against 9f443fd0 with the harness from 051519f1. They matched
`ac85417f274ff370`, `fb37e2f1cb751d89`, `ada9366d14050a79` and `c1983a8e599a7ae6`.

Append a proof prefix and set ME_CHECK_AUDIO=1 for the correctness runs.
The host waits for the warm worker, checks the byte limit and fails on a
new bank fallback. Compare .trace and .draws with cmp against the baseline.
All traces and vertices matched. Rooftop, E3 and Plaza had zero cold reads.
Paper still fails this check with 18, the same as the original.
The test me_audio_flight_start_elevator_office_share_one_packed_bank
passed for INT and FRA with replacement, release and reservation checks.

## Gain

| Scene | Host tick_us | Vita |
| --- | --- | --- |
| Rooftop | 2279.60 → 1412.53 | not measured |
| E3 | 2472.31 → 1123.89 | not measured |
| Plaza | 1846.68 → 1085.44 | not measured |
| Paper | 612.24 → 388.10 | not measured |

The following Vita measurements apply to the **whole round one branch** (9f443fd0 → 3dbbc851). They cannot isolate this change. Source logs are in `pt4-astra/devices/wave7-props/frames`, read with `tools/frame_probe.py`. Each build ran three passes except the two baseline move30 passes. Paper had three passes per build.

| Route | FPS | Late frames | p95 ms | p99 ms |
| --- | --- | --- | --- | --- |
| E3 | 23.76 → 25.89 | 88 → 78% | 50.9 → 45.4 | 99 → 90 |
| Rooftop | 27.97 → 28.57 | 34.6 → 23.5% | 44.7 → 43.1 | 58.7 → 56.8 |
| Plaza | 28.29 → 28.76 | 24.3 → 22.2% | 43.9 → 42.3 | 65.8 → 46.4 |
| Paper | 29.83 → 29.86 | 2.5 → 0.3% | 33.7 → 33.5 | 38.3 → 33.7 |
| move30 | 29.08 → 29.31 | 17.5 → 12.9% | 43.0 → 41.6 | 50.6 → 49.0 |

## Limits and reuse

The timing changes include substantial host load variation. Use cold reads for attribution. Starting play before prefetch finishes can still miss. Recheck labels for each map and language, monitor Continue latency when discarding a worker and measure available memory. Requires a core recook.
