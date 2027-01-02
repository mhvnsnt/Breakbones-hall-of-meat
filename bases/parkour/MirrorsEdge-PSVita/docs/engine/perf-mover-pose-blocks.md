---
title: Compare a stationary mover by contiguous property blocks
kind: perf
scope: engine
status: host-proven
commits: [83a3bb98, c1f1b0ee, 25eb836e]
files: [src/core/pose_blocks.h, src/core/collision.cpp, tests/unit/test_level_collision.cpp]
games: [Mirror's Edge]
---
## Problem
Most walking probes see the same door placement as the last sweep. Testing
each property individually still cost a field read and a separate comparison.

## Cause
The live transform includes actor location and rotation, scales and pivot,
component transforms and three packed absolute flags. Native code and scripts
can write those fields directly, so a dirty counter cannot establish equality.

## Change
At class binding, verify 24 and 28 consecutive bytes on the actor, 40 on the
component and a common flag word. Copy these bytes and the three masked bits
only once the placement is complete. Clear both the block key and the full
pose validity before rewriting a placement. A matching full pose can publish
the key immediately before returning the existing placement. Compare the
current buffers on each subsequent probe.
Use pose_slow.flag or ME_POSE_SLOW to select the previous field checks.

25eb836e does the same comparison without a call. It gathers the word differences of a block instead of
calling memcmp, reads the collision flag through its bound offset, and puts the fields of a standing mover
at the front of its record. A mover whose box stays a whole unit clear of the swept volume is dropped
before the slab test.

## Why it is safe
Class changes invalidate the layout. Gaps, missing properties, partial
transforms or split flag words use ordinary field comparisons. No pointer to
a property buffer survives the call. A changed bit goes through the original
field reads, including negative zero and changes to a masked flag.
The box test runs after the pose check, on the live box. Its unit of room is larger than any rounding of
the slab test up to 1,048,576 units. Beyond that it is off.

## Proof
The new alc3_pose_blocks test changes every byte of the three blocks and each
flag bit on unaligned data. Omitting the last word failed four checks.
ME_CHECK_POSE compared 8865376 probes on the Office deaths replay and 10578558
from Start to Plaza. Zero differences. All player observations and gameplay
rows matched 6c9bc096 on both Mac host replays. After moving key capture
to the returns, both routes matched 76234c6f and ME_CHECK_POSE found no
differences in 28902658 comparisons.

25eb836e: Flight Start to Plaza, seeds 1 to 3, same place, turn, speed and physics of every actor on all
56,093 ticks. ME_CHECK_POSE sends every mover through the field reads and repeats the slab test of each
dropped box: 45,822,989 probes, 0 differences.

## Gain
25eb836e, host, millions of instructions per tick, mean of seeds 1 to 3. Collision in the Office fight: median
1.521 to 1.392, p95 2.884 to 2.681. Avenue: 1.300 to 1.195 and 2.374 to 2.259. Plaza: no change. No memory.

Host, three paired Mac runs with the same game-thread instruction counter and
pose capture as [the window comparison](perf-trace-window-leaves.md). Whole tick
means in millions, each frame represented by its median across three passes,
fell from 5.121 to 4.812 in the Office fight (6.03% fewer) and 5.932 to 5.550
in the climb (6.43% fewer). The 22 slowest climb frames averaged 10.351 versus
9.746. All three pairs improved both means. On the Vita it was measured
with two other repairs only, see [the leaves of a mover](perf-standing-mover-leaves.md).

## Limits and reuse
The snapshot adds storage per bound moving component. Only use this for layouts
checked at binding. Each transform still has to be read again outside a proven
read-only batch. The host audit compares both positive and negative decisions.
