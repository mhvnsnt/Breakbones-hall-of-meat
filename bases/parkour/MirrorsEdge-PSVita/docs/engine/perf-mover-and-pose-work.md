---
title: Defer mover rotations and reuse completed character pose plans
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [183e78420, fa5c685a2]
files: [src/core/hull_check.h, src/core/me_rigid_body.cpp, src/core/drawn_poses.cpp, src/core/me_player.cpp, tests/unit/test_hull_check.cpp, tests/unit/test_level_collision.cpp, tests/unit/test_pose_plan.cpp]
games: [Mirror's Edge]
---
## Problem
On the Office_AfterCS stretch of Flight, 1,683 ticks made 30,574 box against triangle
calls, 120,163 box against hull calls and 1,435 ray against hull calls (90.42 per tick).
The same ticks also query moving components and keep poses for later changes of detail.

## Cause
Each query tested every coordinate for NaN. Each component lookup searched the movers
of successive levels. Movement recorded quaternions even when no contact needed them.
The picture copied a pose plan twice for a limited character. The arms looked up the
same class, names and fields every tick.

## Change
Test the sum first and check individual inputs when it is unordered. Keep the linear
component search after measuring both paths. Cache the relative quaternion on first use.
Swap the completed job's plan into the retained pose. Cache the two forearm names, the
material class and rows of fields.

## Why it is safe
Opposite infinities can produce an unordered sum with no NaN input. The slow check
preserves that distinction and compilation rejects finite-only math. Bounds come from
the live pose. Moving bodies still
populate the fixed set for proximity queries. A retained pose waits for completion
before exchanging storage, including on unload. Class generation guards field caches.

## Proof
The five sound-enabled state files match bad13cbf16 at ME_ROUTE_STATE_HASH=1000.
All 153,637,229 field checks agreed.
With ME_CHECK_FIELD_ROWS and ME_CHECK_DRAWN_POSES enabled, a
Flight snapshot run matched the baseline and all 1,359,882 checked bones in 19,988
poses agreed. Tests cover adoption, a direct pose write, removal and readoption,
either reader settling first, and NaNs mixed with infinities.

## Gain
Host Release on Apple silicon, Flight seed 1 with sound. For each of three rounds
run the five-change candidate and five variants with one change undone. Reverse the order
in round two. All 18 state files match. The table gives the median of the three
per-round median savings in instructions at matched frames (old minus new).
The pose row measures the snapshot. The other rows measure the whole tick.

| Change | Flight | Office_AfterCS |
| --- | ---: | ---: |
| Sum before testing NaNs | +1,552 | +2,848 |
| Index by component (removed) | −312 | −5,221 |
| Deferred rotation | +5,196 | +19,040 |
| Retained pose transfer | −513 | +405 |
| Cached arms fields and names | +3,081 | +9,847 |

Office had 1,721 component lookups and two index rebuilds. In a separate replay
sampling every eighth lookup from the start of each tick, alternating batches of
64 warm queries took a median 41 ns per indexed query and 31 ns by scan on Office.
The scan stays. This difference alone cannot explain the whole-tick difference.

To separate the plan transfer from the other picture work, replay 3,313 actual
limited plans, alternating the order of batches of 64 copies and 64 swaps. The
median per transfer fell from 113.28 to 89.19 ns (978 to 448 instructions including
measurement overhead). This gain applies to the transfer alone.

With the index removed, three alternating Release pairs against bad13cbf16 used
ME_ROUTE_COST and ME_ROUTE_COST_SNAPSHOT. The median of per-run median tick CPU
times (CLOCK_THREAD_CPUTIME_ID) moved from 546.48 to 541.29 microseconds on
Flight and from 1,128.13 to 1,102.54 on Office. Median instructions per tick
moved from 1,627,904 to 1,626,545 and from 2,777,905 to 2,765,009 respectively.
The CPU time difference changes sign between pairs.
Vita gains remain unmeasured.

## Limits and reuse
The Mac ran other builds during the comparisons. Small differences can change sign.
The instruction counters cover a tick or a snapshot and cannot isolate a single call.
Keep the slow comparison switches for new content.
