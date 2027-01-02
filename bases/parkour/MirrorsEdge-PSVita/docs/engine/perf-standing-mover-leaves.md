---
title: Remember the leaves and sweeps of a mover until its placement changes
kind: perf
scope: engine
status: vita-measured
commits: [9bf7601b]
files: [src/core/collision.cpp, src/core/collision.h, src/vita/me_main.cpp, tests/unit/test_level_collision.cpp]
games: [Mirror's Edge]
---
## Problem
On the console the median collision time of the Avenue rose from 8.6 ms (a4577916) to 11.1 ms (e1b250d8).
The host counts per tick on the Avenue, a4577916 against b681b997:

| | Queries | Mesh nodes | Triangles |
| --- | --- | --- | --- |
| All callers | 69.4, now 46.3 | 487, now 1078 | 204, now 314 |
| Moves of the walking pawns | 5.1, now 5.7 | 15, now 318 | 22, now 77 |
| Sidestep of a policeman | 0.1, now 1.5 | 2, now 251 | 1, now 46 |

So there are fewer queries, and dearer ones. The old total holds 35 ragdoll queries per tick, on a few ticks only.

## Cause
Policemen now walk like those of the PC, against and past two movers of the street, InterpActor_25 and
InterpActor_26 of Escape_St1_Spt. The first has 2,847 nodes. The clipped windows, the leaf sets and the sweep
memo covered static placements only, so each sweep walked the whole tree of the mover and transformed each box,
even when nothing had moved.

## Change
Number each placement of a mover when it is made. After eight sweeps have reached its box, a mover uses the
leaf sets and the sweep memo of the static level, with that number as the key. A mover on its way gets a new
number each tick and keeps to its tree: a leaf set costs a few sweeps to fill.
Create mover_tree_slow.flag, or set ME_MOVER_TREE_SLOW, for the old way.

## Why it is safe
The live pose is compared before each use, as before. A number is never given twice, so no record can answer for
another place, also not after a move and back. The collision flags and filters are read before the
memo is asked. A nested query that moves the mover changes the number of the next query, not of this one.

## Proof
alc3_live_mover_rechecks_pose_bits_after_direct_writes moves a dense mover between five places, 80 sweeps in
each, against the full tree. With one number for all places 279 checks fail.
ME_CHECK_WINDOWS repeats each short sweep without windows, leaf sets and memo: 617,488 sweeps from Start to
Plaza on seeds 1 to 3, 0 differences. Every actor is the same on all 56,093 ticks. The recorded sweeps
of the PC game still pass.

## Gain
Host, millions of instructions per tick on the Avenue, mean of seeds 1 to 3:

| | Median | p95 | Mean |
| --- | --- | --- | --- |
| Collision | 1.194, now 1.069 | 2.225, now 1.926 | 1.262, now 1.057 |
| Whole tick | 4.954, now 4.403 | 7.197, now 7.072 | 4.909, now 4.724 |

Office, tunnels and Plaza do not change by more than 2%.

Vita, 23 December 2026, e1530d98 with `mover_tree_slow`, `anyray_slow` and `pose_slow` off against on, two runs each. All
three together: this sheet, [any-ray questions](perf-any-ray.md) and [pose blocks](perf-mover-pose-blocks.md).
In ms; "spread" is the gap between two identical runs. A change below twice the spread is not proven.

| Place | Phase | Median | Spread | p90 | Spread |
| --- | --- | --- | --- | --- | --- |
| Office fight, 90 s | Collision | -1.86 | 0.33 | -2.19 | 0.52 |
| Office fight, 90 s | Tick | -1.91 | 0.69 | -2.31 | 1.09 |
| Avenue, 45 s | Collision | -0.94 | 0.16 | -1.78 | 0.38 |
| Avenue, 45 s | Tick | -0.82 | 0.26 | -3.08 | 0.81 |

## Limits and reuse
Eight bytes per mover. The tables are those of the static level and did not grow, so a mover can evict a
static leaf set.
