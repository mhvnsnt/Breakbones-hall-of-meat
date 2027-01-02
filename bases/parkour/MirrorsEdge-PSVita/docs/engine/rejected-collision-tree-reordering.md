---
title: Reorder collision triangles or trees for the cache
kind: rejected
scope: engine
status: rejected
commits: []
files: [src/core/collision.cpp, src/core/collision_instanced.h]
games: [Alice, Mirror's Edge]
---
## Problem
Most of the collision time is the visit of level triangles: 52 of 54 queries per tick (`docs/ME_SIM_PERF.md`).

## Cause
Triangles and nodes are in build order, not in the best order for the cache.

## Change
Not implemented. Changing the order of triangles, or the order of the visit, was studied and refused.

## Why it is safe
It is not. When two triangles are hit at the same time, the first one visited wins. This decides the normal, so the slide
direction, the material and the actor that is touched.

## Proof
Splitting the tree per level was enough to change the winner in 2,046 of 20,000 random queries on Alice L1 and 1,117 on
W1, with identical hit times (78a91243).

## Gain
Not measured.

## Limits and reuse
Possible if each triangle keeps its original rank and equal times are decided by rank, as
[ALC3](perf-instanced-level-collision.md) does. The nodes are then free to move, but not the arithmetic.
