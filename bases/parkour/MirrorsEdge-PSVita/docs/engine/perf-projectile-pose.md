---
title: Compose physics bones on demand for projectile traces
kind: perf
scope: engine
status: host-proven
commits: [2349d8bd]
files: [src/core/actor_collision.cpp, src/core/animtree.cpp, src/core/animtree.h, tools/me_pad_bench.cpp]
games: [Mirror's Edge]
---
## Problem

On move30, 64 of 920 frames spent over 8 ms more in script on both wave 7
runs. For this subset median script time went from 7.209 to 19.548 and
19.512 ms. Median collision time went from 5.256 to 12.844 and 12.979 ms.
These phases overlap. Compare ME costs_us rows by frame number in wave5-props/move30.log
and wave7-props/move30.log and move30~2.log under pt4-astra/devices.
The wave 5 log predates 074b2bcd. Its executable readback matches the wave 5
stage and the last pre-deployment source b301045a has identical src to 074b2bcd.

## Cause

The first-parent bisect went through 7cedd9fd, 3146ea94, 415127e3 and
9826db59. The change between the last two is 36e30af2, which turns aiming
bots toward their focus. It enables real shots. In the 64 frames, TdBotPawn.CheckFire
calls went from 64 to 240. TdBotPawn.StartFiringWeapon entered the weapon firing
state 63 times. TdWeapon.InstantFire and Engine.Weapon.CalcWeaponFire led to
82 Engine.Actor.Trace calls. Engine.SkeletalMeshComponent.GetBoneLocation,
Engine.Actor.PlaySound and Engine.Actor.MakeNoise also ran. The same 63 shots
span 61 of the 64 frames. Frames 149, 158 and 323 had no InstantFire.
In a separate host run, skeletal_line_check accounted for 15.36 of 17.58 ms
in 140 projectile actor traces over the tape.

## Change

After the normal runtime initialization and pose evaluation, compose only the
queried bones and their ancestors. Use a fresh bitset per ray and component.
For unattached meshes read scale, rotation, pivot and position once for the
four matrix columns. Keep the existing transform order and rounding.

## Why it is safe

No code changes bot focus, shot order, flags, physics bodies, tie handling
or damage. Each parent must have a smaller index, as in the full traversal.
Use full composition above 256 bones. Attachments and parent poses use the
original path. Never retain the borrowed local pose beyond this query.

## Proof

Run me_pad_bench ROOT STAGE SP01a move30.pad 920 with the matching ALC3
files on either side of 934a60d5. The old hash is 99b8e2b3a1166d5d.
The new hash is 1117320e1cfd7398 at the focus merge, 9f443fd0 and after
this change. Set ME_SCRIPT_PROFILE to a TSV filename for a separate run.
Match code_tick rows to replay frames by subtracting 64 on this checkpoint.
The baseline and optimized profiles matched in all 203,649 rows after removing
time columns from code, native and root. Compare the proof prefix .draws and
.trace files with cmp and check every frame hash. Check .props against the
previous commit. Run amr_unit_tests me_sp01_patrol_disarm_fire_and_drop
with Edge data to compare every bone matrix byte in reverse query order
and verify hit bone, item, material and damage. All comparisons and the patrol test passed.

Run the host target `me_pad_bench ROOT STAGE CHAPTER PAD FRAMES` with the
FRA banks and the wave5-props tapes. Use SP01a for roof30 (970 frames) and
SP01b for e3 (240), cp_plaza (900) and paper (900). Each time below is the
median of three per-run frame medians in microseconds on a shared WSL host.
Concurrent builds affect these numbers. Compare the final state hashes in
that order against 9f443fd0 with the harness from 051519f1. They matched
`ac85417f274ff370`, `fb37e2f1cb751d89`, `ada9366d14050a79` and `c1983a8e599a7ae6`.

## Gain

| Scene | Host tick_us | Vita |
| --- | --- | --- |
| Rooftop | 1075.26 → 880.49 | not measured |
| E3 | 1375.76 → 921.83 | not measured |
| Plaza | 896.23 → 871.78 | not measured |
| Paper | 380.37 → 371.86 | not measured |
| move30 | 1001.91 → 927.44 | not measured |
| move30 spike frames | 1549.41 → 1397.14 | not measured |

The following Vita measurements apply to the **whole round one branch** (9f443fd0 → 3dbbc851). They cannot isolate this change. Source logs are in `pt4-astra/devices/wave7-props/frames`, read with `tools/frame_probe.py`. Each build ran three passes except the two baseline move30 passes. Paper had three passes per build.

| Route | FPS | Late frames | p95 ms | p99 ms |
| --- | --- | --- | --- | --- |
| E3 | 23.76 → 25.89 | 88 → 78% | 50.9 → 45.4 | 99 → 90 |
| Rooftop | 27.97 → 28.57 | 34.6 → 23.5% | 44.7 → 43.1 | 58.7 → 56.8 |
| Plaza | 28.29 → 28.76 | 24.3 → 22.2% | 43.9 → 42.3 | 65.8 → 46.4 |
| Paper | 29.83 → 29.86 | 2.5 → 0.3% | 33.7 → 33.5 | 38.3 → 33.7 |
| move30 | 29.08 → 29.31 | 17.5 → 12.9% | 43.0 → 41.6 | 50.6 → 49.0 |

## Limits and reuse

The move30 rows use five interleaved runs per build. Select the same
64 frames from the device logs each time. Host load varies significantly.
For a narrower measurement, bracket actor_trace when targets is Projectile
and only_blocking is false using steady_clock in both builds. Summed host
time for the 140 traces fell from 29.32 to 23.95 ms per replay (median of
three instrumented runs). Recheck the spike subset and frame p95/p99 on
Vita. The additional shooting work remains. Requires a core recook.
