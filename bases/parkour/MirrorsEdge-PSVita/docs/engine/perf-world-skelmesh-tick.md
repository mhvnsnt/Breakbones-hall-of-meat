---
title: Reduce ARMv7 stack traffic in quaternion returns and scan awake actors once per word
kind: perf
scope: engine
status: host-proven
commits: [9ca47fb812]
files: [src/core/world.cpp, src/core/skelmesh.cpp, tests/unit/test_anim.cpp, tests/unit/test_player.cpp, tests/bench/world_skel/replay.py]
games: [Mirror's Edge]
---
## Problem

The world scans a sparse tick bitmap after every callback. Poses repeatedly
normalize four floats. Across 120 neutral ticks at 30 Hz on each of Edge_p,
Cranes_p and Mall_p, entry counters recorded 25,949 scans and 269,314
normalizations, including internal calls. GetBoneLocation ran 241/241/248
times and CreateAudioComponent 120 times per level. No instrumented Kynapse
or GFx handler ran here. The four native files are unchanged.

## Cause

GCC 15.2 on ARMv7 used stack temporaries for a four-register quaternion return.
The bitmap loop also checked whether it was on the first word on every iteration.

## Change

Disable SLP only on the GCC ARM return wrapper. Keep the helper available for
inlining inside the mesh code. Initialize all matrix columns directly. Shift away
the consumed prefix once and scan subsequent words with an ordinary zero test.

## Why it is safe

The same sums, square root, threshold, division and multiplies run in the same
source order. Clang ARM retains its public normalization body to preserve NaN
payloads and its existing bitmap loop to avoid a tail regression. No bitmap is
cached across callbacks. The actor list length remains the end sentinel.

## Proof

Compared with 34b4f1e2, all 360 WorldStateHash values matched. Final digests in
scene order were ebb29019c71a68d5, 8a843dc5c8d5bec3 and 7d0d4f4e44fa36c5.
All 15 files containing bitmap queries, quaternion and matrix arguments and
returned bytes matched. The [bench](../../tests/bench/world_skel/README.md)
replays 232,641 public normalizations, 2,910 transforms, 2,550 matrix products
as controls and 25,949 scans. It excludes inlined calls from the public count.

Unicorn 2.1.4 Cortex-A9 compared each compiler against its own baseline at
-O2 and -O3, Thumb hard float with contraction off. All outputs matched,
including 9,682 hostile cases per configuration. No counted metric increased
on any input. Clang 18.1.3 bitmap memory hooks perturbed a conditional load,
so only instructions and identical ELFs were checked for that pair.
The 32 distinct build inputs checked across versions and configurations
(24 original objects and 8 rebuilt objects) had no fused multiply-add/subtract
or WaveOut references. Existing cast-alignment, class-memaccess, unused and
mismatched-tag diagnostics were allowed by the standalone compile.

Four GCC -O3 mutants exited 1 on hostile assertions before the green replay.
They shift by slot modulo 32, add the word base instead of the slot, disable
the near-zero guard, or subtract wz in column one. Tests also cover callback
destruction, timers, sparse boundaries, empty and 257-bone poses, signed zero,
infinities and NaNs.

Release and the sanitized build each passed 123 cases across 41 CTest filters
with zero skips when the latter excluded the existing nonnull-attribute report
in stream.h. With no exclusion, UBSan stops in Reader::bytes at stream.h:83
in 17 filters. The baseline reports the same location in those filters.
No change to the reader or the build configuration is part of this patch.

## Gain

VitaSDK GCC 15.2 -O3 -mfloat-abi=hard, dynamic kernel counts weighted by call
frequency. Memory events include stack traffic. No allocator is reachable in
either linked GCC kernel image. There is no CDRAM change in the source.

| Level | Instructions before → after | Reads | Writes |
|---|---:|---:|---:|
| SP01a | 4163081 → 2791425 | 1328419 → 655802 | 743360 → 74563 |
| Heat | 2123680 → 1464694 | 672361 → 352350 | 386798 → 70607 |
| Mall | 3294903 → 2245421 | 1041437 → 536851 | 590282 → 89696 |

Host Release on shared WSL, pinned to CPU 13, three ABBA blocks, 720 ticks
per version and level. Wall time in ms and total wrapped allocation calls.

| Level | p50 | p95 | p99 | Allocations |
|---|---:|---:|---:|---:|
| SP01a | 1.489 → 1.555 | 12.264 → 12.444 | 18.651 → 17.278 | 42931 → 42932 |
| Heat | 0.686 → 0.637 | 10.795 → 10.855 | 12.759 → 18.466 | 27833 → 27832 |
| Mall | 3.237 → 3.467 | 13.343 → 14.688 | 18.544 → 16.616 | 228328 → 228336 |

## Limits and reuse

The kernel totals imply 32.15% fewer instructions, 49.21% fewer reads and
86.35% fewer writes. Whole-tick timings are mixed and even repeated baseline
runs vary in allocation count. No end-to-end speedup or allocation reduction
is established. No live Kynapse navigation, hardware frame time, rendering or
movement verdict follows from these neutral host runs. Recheck the World ABI
offsets and NaN cases on every toolchain change.
