---
title: Skip a body that a shot passes at a distance or reaches after its known hit
kind: perf
scope: engine
status: host-proven
commits: [0ba2a842, cd4f1070]
files: [src/core/actor_collision.h, src/core/actor_collision.cpp, src/core/animtree.cpp, src/core/natives_engine.cpp, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
The dearest query of the slow Office ticks is the script Trace of a shot: about 365,000 instructions, most of them for the
pose of each body near the line.

## Cause
The [bound of an animated body](perf-skeletal-line-reach.md) was a box compared with each axis of the segment. A diagonal
shot has a large box and rejects almost nothing. A body behind the wall that the shot has already hit was posed too. The
player's body had no bound at all, because the bound was written for bots whose pose waits.

## Change
Compare the same reach with the distance from the body to the segment, and skip a body whose nearest possible
point is later than a hit that the caller already has. Give a bound to every unattached body whose pose is already
sampled. A pose that still waits keeps the rules for bots. ME_SKEL_RAY_SLOW and ME_SKEL_BOTS_ONLY on the host, or
skel_ray_slow.flag and skel_bots_only.flag, select the old paths.

## Why it is safe
No point of a body is further from the actor than the reach, which already counts the pivot, the offset and both scales. One
percent more covers the rounding of the distance. Trace keeps a level hit unless an actor is at or before it, and actors
replace each other only when strictly nearer, so a later hit changes nothing. A sampled pose already contains
the controls, locks and masks that make a waiting pose hard to bound.

## Proof
Every actor is the same on all 56,093 ticks from Start to Plaza, seeds 1 to 3, and with both switches on seeds 1 and 2.
ME_CHECK_SKEL ran the full test for 22,322 skipped bodies, 0 hits that mattered. A bound
of a quarter of the size stops the run at the first wrong skip.

## Gain
Host, seed 1, millions of instructions per Office tick. Collision p95 2.441 to 2.354, mean 1.300 to 1.284, median
unchanged. A script Trace in a slow tick costs 281,000 instructions instead of 365,000. No memory.

Vita: not measured yet.

## Limits and reuse
A visible guard close to the line still needs its pose, and drawing asks for the same pose later. A dead body in free fall
keeps the full test.
