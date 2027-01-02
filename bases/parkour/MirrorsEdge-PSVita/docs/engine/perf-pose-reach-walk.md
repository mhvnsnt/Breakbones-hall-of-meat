---
title: Visit each node of a guard's graph once to bound his waiting pose
kind: perf
scope: engine
status: host-proven
commits: [23584c31]
files: [src/core/animtree.h, src/core/animtree.cpp, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
A footstep ray asks 6.7 guards how far their bodies can reach. In the Office fight each answer cost 19,800 instructions and
made 44 % of the ray, which cost 295,000.

## Cause
The question followed the graph like the pose does, along every path. The masks of a guard share their branches, so a walk
made 129 visits to 19 distinct nodes. It also added the same clip many times, which made the bound looser than needed.

## Change
Walk the graph with a list of open nodes and visit each node once. The bound of the whole body and the bound of the limbs below the hips
both use it. ME_REACH_WALK_SLOW on the host or reach_walk_slow.flag selects the old walk.

## Why it is safe
A bone of a pose is a blend with weights that are divided by their sum, or a choice, of the same bone in the clips below. It is never longer
than in the longest of these clips, however many paths lead to it. An aim adds its own offset, and no path holds a node twice. So
each clip and each aim need to count once. The walk goes down every branch whose own weight is not zero. That is every branch the
pose uses, and some it leaves out as too faint. A graph of more than 1,024 nodes uses the old walk.

## Proof
Every actor is the same on all 56,093 ticks from Start to Plaza, seeds 1 to 3. ME_CHECK_SKEL runs the test over every body
beside each answer: 26,159 rejected and 1,196 tested, 0 differences.

## Gain
Host, Office fight, seeds 1 and 2: one question 19,800 to 4,500 instructions, one footstep ray 295,000 to 152,000 together with the
[flags of the volumes](perf-actor-scan-place.md). Of 6.7 guards the wide bound now rejects 6.1, before 5.8. Mean of seeds 1 to 3 with both
steps: collision median 1.097 to 1.065 M per tick, p95 2.147 to 2.038, mean 1.185 to 1.146. No lasting memory, 2.2 KB of stack.

Vita: not measured.

## Limits and reuse
The hips ball still costs 28,000 instructions. A guard near the foot has his whole pose built, 126,000 instructions, which his drawing needs
anyway.
