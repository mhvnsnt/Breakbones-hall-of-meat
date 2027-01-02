---
title: Record audio and snapshot phases in MEFP version 2
kind: format
scope: engine-in-game-file
status: host-proven
commits: [79eca5c7]
files: [src/vita/frame_probe.h, src/vita/frame_probe.cpp, src/vita/scene_app.cpp, src/core/me_parkour.cpp, tools/frame_probe.py]
games: [Mirror's Edge]
---
## Problem

The live frame probe always reported zero audio. Periodic diagnostics interrupted the snapshot every 60 frames.

## Cause

Only the scenario driver timed audio. Live pad simulation called audio_tick directly. Repeated summary formatting and file writes ran inside the loop.

## Change

Time the pad and pause audio paths. Append eight unsigned 32-bit values to the 96-byte v1 record for view and bindings, player, guards, props, weapons, HUD, event logging and skinned vertex count. Report aggregate live diagnostics at scene exit.

## Why it is safe

Probe storage is fixed before play. The renderer writes its own fields before the next join. The reader validates the size of each version and leaves new fields absent in old chunks.

## Proof

Run `amr_unit_tests frame_probe`, `amr_unit_tests me_sp01_vita_adapter_boots` with Edge data, and `python3 tests/test_frame_probe.py`. All passed, including one audio scope per pad tick, ring wrap, mixed v1/v2 and rejection of the wrong record size. All four replay hashes matched.

## Gain

| Scene | Host live snapshot | Vita |
| --- | --- | --- |
| Rooftop | not measured | not measured |
| E3 | not measured | not measured |
| Plaza | not measured | not measured |
| Paper | not measured | not measured |

The following Vita measurements apply to the **whole round one branch** (9f443fd0 → 3dbbc851). They cannot isolate this change. Source logs are in `pt4-astra/devices/wave7-props/frames`, read with `tools/frame_probe.py`. Each build ran three passes except the two baseline move30 passes. Paper had three passes per build.

| Route | FPS | Late frames | p95 ms | p99 ms |
| --- | --- | --- | --- | --- |
| E3 | 23.76 → 25.89 | 88 → 78% | 50.9 → 45.4 | 99 → 90 |
| Rooftop | 27.97 → 28.57 | 34.6 → 23.5% | 44.7 → 43.1 | 58.7 → 56.8 |
| Plaza | 28.29 → 28.76 | 24.3 → 22.2% | 43.9 → 42.3 | 65.8 → 46.4 |
| Paper | 29.83 → 29.86 | 2.5 → 0.3% | 33.7 → 33.5 | 38.3 → 33.7 |
| move30 | 29.08 → 29.31 | 17.5 → 12.9% | 43.0 → 41.6 | 50.6 → 49.0 |

## Limits and reuse

The host replay does not run scene_app. The probe now reserves 4 MiB at 32,768 frames. Logging covers snapshot events, excluding tick messages. Camera setup is included in bindings. Paused frames and scene exit can still flush. Requires recook for the audio scope.
