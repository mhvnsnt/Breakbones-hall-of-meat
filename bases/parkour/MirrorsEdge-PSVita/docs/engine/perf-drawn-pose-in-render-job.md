---
title: Evaluate the poses of the drawn characters in the render job
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [33cd4d70, 342af09e]
files: [src/core/drawn_poses.cpp, src/core/drawn_poses.h, src/core/pose_plan.cpp, src/core/animtree.cpp, src/vita/me_sp01_vita.cpp, tools/me_auto_player.cpp]
games: [Mirror's Edge]
---
## Problem

With the pose plans ([Keep each pose as a plan](perf-pose-bone-chain.md)) a tick no longer builds a whole pose. The snapshot builds what is drawn, on the game thread. In Office with policemen that is 250 k instructions at the median and 765 k at p95.

## Cause

Nobody on the game thread needs these poses whole. The skin needs them, and the skin already runs in the render job on core 1, which starts right after the snapshot.

## Change

The snapshot copies the plan of each character it selected into `DrawnPoses`. `skin_multi` evaluates the plans just before it builds the bone matrices. There is no new thread and no new join. It acts only where a plan exists, so never with `pose_chain_slow.flag`. `drawn_poses_slow.flag` (`ME_DRAWN_POSES_SLOW` on the host) keeps the poses on the game thread.

What stays on the game thread:

- the copy of the plan, a few vectors that keep their memory
- the bones of the physics bodies of a guard, which choose his level of detail (`MePhysicsBounds::bones`)
- the hand of a guard and the bones of his weapon
- a pose that the tree has already built whole, such as the player on a Matinee track, and a helicopter with a glass bone

## Why it is safe

A plan points at decoded clips, skeletons, masks and aim profiles. Before the game thread frees one of them (a level leaves, a character goes, a tree changes its nodes, the cache is dropped), it calls `PlanReader::settle_all`. It then takes the poses the render job has not started and evaluates them itself. It waits only for a pose that the other thread is in the middle of, a fraction of a millisecond. It never waits for the render job to start.

## Proof

Off switch in line, against the new code with the skin on a second thread during the next tick, started 0 to 9 ms late: every skinned vertex of every frame is the same (`ME_SKIN_HASH=1`, `ME_SKIN_THREAD=1`). `ME_CHECK_DRAWN_POSES=1` also compares each pose with the one the game thread makes.

| Route | Seed | Frames | Poses compared | Different bones | Finished by the game thread |
| --- | --- | --- | --- | --- | --- |
| Flight | 1 | 18,074 | 15,424 | 0 | 603 |
| Flight | 2 | 18,011 | 15,268 | 0 | 612 |
| Flight | 3 | 17,962 | 15,214 | 0 | 608 |
| Deaths | 1 | 10,289 | 6,905 | 0 | 195 |

The skinned vertices of Flight seed 1 are also those of the build before this change (`ME_ROUTE_DRAWS=1`).

The thread sanitizer reports nothing on the whole of Flight seed 1 (18,074 frames) and of the death route (10,289 frames), with the skin on the second thread. There the game thread finished 474 and 150 poses.

Two unit cases, `drawn_poses_*`, cover both threads at once and a plan that changes while its copy waits.

## Gain

Host: MEASURED, Flight seed 1, 1,194 Office ticks with policemen, two runs each. The hashes of the actors are the same in the four runs.

| Thousand instructions | Off | On | Two identical runs differ by |
| --- | --- | --- | --- |
| Snapshot, median | 248, 253 | 128, 131 | 5 |
| Snapshot, p95 | 762, 767 | 420, 423 | 5 |
| Snapshot, mean | 363, 367 | 199, 201 | 4 |

Vita: not measured. COMPUTED with 4.77 ms for a million instructions, the game thread gains 0.6 ms at the median, 1.6 ms at p95 and 0.8 ms on average.

The render job gets that work. MEASURED on the same ticks: 108 k instructions at the median, 176 k on average, 448 k at p95, 612 k at most. COMPUTED: 0.5, 0.8, 2.1 and 2.9 ms.

The room of the render thread comes from the console recordings of 23 December, Office, before the pose plans: the length of the next tick minus the work of the render job.

| Frames | Median | p5 | Below 1 ms |
| --- | --- | --- | --- |
| Two bodies or more | 20.6 ms | 4 ms | 3.5 % |
| Longer than 34 ms | 25.5 ms | 7 to 9 ms | 2.2 to 2.8 % |

So a late frame has the room. A frame with a short tick does not: there the game thread already waits for the render thread, and the work only changes threads. The pose plans made the ticks 5 ms shorter since, which takes the same 5 ms from this room.

## Limits and reuse

If the render thread becomes the limit, the skin workers can take the poses: each is a job of its own.

A later stage of the pose, such as a skeletal control, belongs at the end of `evaluate_pose` with its inputs held by value in `PosePlan`. The render job then uses the values of its own tick.
