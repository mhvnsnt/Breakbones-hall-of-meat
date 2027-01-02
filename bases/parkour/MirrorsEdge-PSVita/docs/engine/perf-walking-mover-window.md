---
title: Check nearby movers once per walking substep
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [a262fef5, d2d81e03]
files: [src/core/movement.cpp, src/core/movement.h, src/core/collision.cpp, src/core/collision.h, src/core/me_trace.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
Office has 221 moving meshes. A walking bot could read all their poses again on each step-up,
forward retry and floor check.

## Cause
TdPhysics bypassed the read-only group added in a262fef5. Its movement sweeps and explicit
floor traces each used the full live mover list.

## Change
Pass one sweep batch from the walking substep to both kinds of query. Start after CheckLedge.
End before wall or bump callbacks, base changes, mesh offsets, MayFall, falling, nested physics
and the end of the substep. Start fresh on returning from a wall contact while still walking.
Moving the pawn's own cylinder writes its coordinates directly and cannot reposition a door.

On the first cast keep the ordered indices of enabled movers intersecting the swept bounds
expanded by 128, 128 and 192 units, with one extra unit for rounding. A cast outside that
window uses the full list. A new batch rebuilds it. Explicit component and nested queries keep
their own traversal. Rebinding and removal invalidate the window.

## Why it is safe
Only a caller guaranteeing stable mover transforms and collision flags may request the list.
The first cast collects independently of hit time. Later casts keep the original candidate order,
rank, live filters and narrow phase. No pose counter or whole-frame reuse is involved.

## Proof
Host, d0f1c149 control and fresh cooks, AMR_STREAM_UNITS=0. The Flight route (16,488 samples)
and the Office route with two deaths (10,362) matched frame by frame on position bits, heading,
movement, checkpoint, death state, input, VM steps and calls. The gameplay report rows matched.
ME_CHECK_MOVERS=1 re-read 3,545,538 poses over 275,508 casts in Flight and 4,229,362 over
205,673 in Office, with zero pose differences or missed intersections.

The native HitWall test moved a door without script and failed with one unchanged batch across
the callback. The live ALC3 mover test missed the door when forced to reuse a distant window.
Both pass, as does the equal-rank and nested-filter test. The independent
review found no differences on 10,361 frames or on 8,496 randomized steps
with native door movement. A smaller window also preserved the results.

## Gain
### Host measurements
In the host review of d2d81e03, instructions in the Office tick fell by
5.2% (283.82 million to 269.04 million across frames 7000?7050). The review
disabled the host touch broad phase audit, as on Vita. With the audit enabled,
the same 51 ticks took 859.58 million and 845.37 million instructions, a 1.65%
reduction. Vita timing is pending.

Private counters on the subsequent skeletal trace replay found 6,028 to 3,886
mover visits and 3,491 to 2,246 pose reads per tick outside the climb in E3
(1,677 ticks). In the climb (37 ticks at x 4100 to 4250, y 2000 to 2520,
z 13000 to 13420) visits fell from 8,093 to 4,710 and pose reads from
4,688 to 2,719. Renewing after wall and bump events accounted for 477
of the remaining pose reads per tick there.

## Limits and reuse
Cook the new core once. Compare the same Office climb with and without mover_slow.flag in
the data root. Check mover_slow in boot.log. ME_MOVER_SLOW=1 is the host control.
New script or native callbacks inside the group must end it before they can change movers.
