---
title: Find a bullet mark by its component and check each receiver once
kind: perf
scope: engine
status: host-proven
commits: [c0c9364c0]
files: [src/core/me_decal_marks.h, src/core/me_decal_marks.cpp, src/vita/me_mark_draw.cpp, tests/unit/test_me_decal_marks.cpp]
games: [Mirror's Edge]
---
## Problem
At the usual limit of 100 marks the manager searched the same list 100 times per tick.

## Cause
On the PC, [the decal manager](rule-bullet-marks.md) takes time from each active decal and calls
`DecalFinished` on expiry or loss of the receiver. Checking whether each component still has a mark
was a linear search here. Several marks on one receiver also repeated its visibility test.

## Change
Index the dense vector by component with open addressing. Repair the probe cluster and the index of
the swapped mark on removal. Cache the active row offsets for the current property and class generation.
Keep visibility per receiver and the inverse birth matrix and original corners only for moving marks.

## Why it is safe
The script array still determines callback order and is read again after a callback. Links between
marks preserve newest-first order within each draw group even after a swap, including when more than
4,096 corners compete for the buffer. The index grows with the number of marks.

## Proof
`me_decal_marks_probe_clusters_swaps_and_overflow` inserted 400 marks, removed components and a receiver,
and verified the order of the 160 survivors. The first 124 marks of 33 corners each fit in 4,092 corners.
The timing probe checked the component count and the remaining lifetime after each batch.

## Gain
Host median for 100 synthetic BSP marks on a real manager fell from 2.521 to 1.472 microseconds per tick
(1.71 times as fast). One warm-up batch preceded 16 batches of 10,000 calls each. Flight had zero live
marks. Vita timing is pending.

## Limits and reuse
Lookup takes constant time on average. A visibility change can still require a scan. The benchmark
did not measure moving surfaces or expired decals.
