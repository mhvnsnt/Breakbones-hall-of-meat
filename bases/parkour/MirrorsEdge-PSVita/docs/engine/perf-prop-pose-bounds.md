---
title: Reject unchanged offscreen prop poses with a conservative sphere
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [b0fddcb9]
files: [src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, src/vita/npc_cull.cpp, src/vita/npc_cull.h]
games: [Mirror's Edge]
---
## Problem

Rooftop evaluated 14,584 prop poses in 970 frames, including static objects outside the camera.

## Cause

Sp01VitaCharacters::capture_props builds a skin palette before testing each transformed bone sphere.

## Change

After a complete rejection, store the minimum and maximum bone centres and largest radius. A sphere around the low corner with that radius plus twice the largest span covers the box diagonal and every bone. Confirm a rejecting plane with the corner maximizing its dot product in the original float order.

## Why it is safe

Keep the hidden and placement checks. Reuse only under identical placement bytes and the same mesh binding. Matinee also requires an identical local pose. Rebinding clears the entries. Placed clips, invalid bounds and uncertain or tangent tests take the original path. Publication still owns LastRenderTime.

## Proof

Run the host target `me_pad_bench ROOT STAGE CHAPTER PAD FRAMES` with the
FRA banks and the wave5-props tapes. Use SP01a for roof30 (970 frames) and
SP01b for e3 (240), cp_plaza (900) and paper (900). Each time below is the
median of three per-run frame medians in microseconds on a shared WSL host.
Concurrent builds affect these numbers. Compare the final state hashes in
that order against 9f443fd0 with the harness from 051519f1. They matched
`ac85417f274ff370`, `fb37e2f1cb751d89`, `ada9366d14050a79` and `c1983a8e599a7ae6`.

Run amr_unit_tests npc_pose_bounds and append a proof prefix to each replay.
Use this version of the harness on both sides. All .props files (row IDs and
every actor LastRenderTime), .draws files and .trace files matched with cmp.
The tangent, non-unit plane and invalid bone tests passed. Counting both early
returns and calls to alice_skin_palette in capture_props on the same tapes
gave 10,632, 0, 2,809 and 96 avoided poses respectively. Rooftop still evaluated 3,952.

## Gain

| Scene | Host capture_us | Vita |
| --- | --- | --- |
| Rooftop | 42.69 → 25.88 | not measured |
| E3 | 86.75 → 98.46 | not measured |
| Plaza | 51.06 → 44.24 | not measured |
| Paper | 21.46 → 21.49 | not measured |

The following Vita measurements apply to the **whole round one branch** (9f443fd0 → 3dbbc851). They cannot isolate this change. Source logs are in `pt4-astra/devices/wave7-props/frames`, read with `tools/frame_probe.py`. Each build ran three passes except the two baseline move30 passes. Paper had three passes per build.

| Route | FPS | Late frames | p95 ms | p99 ms |
| --- | --- | --- | --- | --- |
| E3 | 23.76 → 25.89 | 88 → 78% | 50.9 → 45.4 | 99 → 90 |
| Rooftop | 27.97 → 28.57 | 34.6 → 23.5% | 44.7 → 43.1 | 58.7 → 56.8 |
| Plaza | 28.29 → 28.76 | 24.3 → 22.2% | 43.9 → 42.3 | 65.8 → 46.4 |
| Paper | 29.83 → 29.86 | 2.5 → 0.3% | 33.7 → 33.5 | 38.3 → 33.7 |
| move30 | 29.08 → 29.31 | 17.5 → 12.9% | 43.0 → 41.6 | 50.6 → 49.0 |

## Limits and reuse

Measure the props snapshot field on hardware. E3 had no reusable rejected poses. The cache costs one placement and envelope per prop and a pose copy for rejected Matinee actors. Retest memory and cull cost on each rig set.
