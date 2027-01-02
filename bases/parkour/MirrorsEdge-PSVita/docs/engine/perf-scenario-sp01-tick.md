---
title: Apply scheduled axes in order and skip idle story wait checks
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [9ca47fb812]
files: [src/core/scenario.cpp, src/core/me_sp01.cpp, tests/unit/test_scenario.cpp, tests/unit/test_me_sp01.cpp, tests/bench/scenario_story.cpp]
games: [Mirror's Edge]
---
## Problem
An ordinary story tick checked level demand twice. The shared input runner also built a temporary list of axes on every frame with movement.

## Cause
`Session::hold_for_levels` asked `awaits_levels` even with no request or open wait.
`run` consumed every owning `FrameInput::axes` once. The seven input tapes made 4,872 allocations there.

## Change
Return early only when both the request and the running timer are absent.
The input sampler sends each axis to the local player directly. Callers of `frame_input` still receive owned strings.

## Why it is safe
The wait still runs to completion when the display withdraws its last request, including HUD cleanup.
The schedule owns the strings. Axis writes remain synchronous, ordered and inclusive of both endpoints.
UI and gameplay buttons still accumulate before their dispatch. No actor, class or checkpoint pointer survives a tick in a new cache.

## Proof
Windows native against `34b4f1e2`. Link [the witness](../../tests/bench/scenario_story.cpp) with each Release core.
Run `scenario_story DATA ID STAGE OUTPUT 120` in fresh processes. Use a private writable stage with
`plain/` and either Edge's zone0 or a retail `chapter.tsv` and `sp03/E0/collision` or `sp05/E0/collision`.
Compare the files byte for byte. Ten neutral ticks then forward at 30 Hz gave identical full world hashes
and ordered records on SP01a, Heat and Mall (270 actions, 28 contacts, 6 checkpoint notifications, 5 spawn reports).
SP00 used its separate 600-tick replay. Pawn, camera, challenge and VM digests matched.
The SP01a INT intro also matched for 1,920 ticks (7,436 cue and voice records, Merc radio at 1,878).
Spawning and destroying a TdPickup before each of three Edge ticks matched as well.

20 focused CTests passed with `--no-skip` in Release and ASan+UBSan. The six Edge cases passed together too.
Four mutants failed with exit 1 before the clean rerun. They dropped player axes, excluded the last frame,
ignored an outstanding timer or prevented a new wait. GCC 15.2 and Clang ARMv7 at O2/O3 emitted no
VFMA, VFMS, VFNMA or VFNMS. No WaveOut imports. Existing alignment, type and unused diagnostics remained warnings.

## Gain
Unicorn 2.1.4 Cortex-A9, VitaSDK GCC 15.2 Thumb `-O3 -mfloat-abi=hard -mfpu=neon -ffp-contract=off -fno-fast-math`.
Count executed instructions and memory access events. Replay the 120 idle wait decisions from each chapter with
the compiled wait methods and initialized empty room state. Verify unchanged session, streaming and gate bytes.
The input case serializes the ordered axis bytes, float bits and buttons of `w1-shell-wave2-natural.input`
with a counting bump allocator. Its 3,837 frame records matched byte for byte.

| Kernel | Instructions | Reads | Writes | Allocations |
|---|---:|---:|---:|---:|
| Wait, 360 calls | 38,520 → 18,720 | 21,240 → 11,160 | 12,960 → 7,200 | 0 → 0 |
| Shared tape | 6,447,057 → 6,248,058 | 917,029 → 865,719 | 128,241 → 92,962 | 1,033 → 0 |

Host Clang O3, pinned ABBA, 40 warmups then 1,000 batches per leg. Per-call ns at p50/p95/p99
were 19.20/27.94/408.98 → 8.97/15.00/76.33 for 8,192 idle checks and
140.03/472.40/2,236.77 → 120.22/347.22/1,352.46 per tape frame. Allocation counts matched ARM.
The unpinned tape run was noisy and its p95/p99 rose from 248/1,755 to 371/2,151 ns.
Vita timing unmeasured. Calculated CDRAM change is zero.

## Limits and reuse
These are kernel counts. The story path uses pad input independently of the shared tape runner.
Only the host ran whole worlds, reloads and factories. The checks cover the sampled routes and leave
unrelated tick allocations, transition logging and the public owning sampler outside the zero-allocation claim.
