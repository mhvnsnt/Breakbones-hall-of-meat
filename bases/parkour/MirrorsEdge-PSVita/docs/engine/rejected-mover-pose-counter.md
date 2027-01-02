---
title: A pose counter misses direct property writes
kind: rejected
scope: engine
status: rejected
commits: []
files: [src/core/collision.cpp, src/core/matinee.cpp, src/core/vm.cpp, tests/unit/test_collision.cpp]
games: [Mirror's Edge]
---
## Problem

Each independent sweep checks the live pose of candidate movers.

## Cause

World setters, raw Matinee stores, VM assignments, out parameters and native aliases can all change actor or component pose fields.

## Change

Keep CollisionGeometry::live_instance byte checks and the existing sweep batch. A counter on setters cannot cover a caller writing an aliased Vec3.

## Why it is safe

Direct writes to actor Location and Rotation, DrawScale, DrawScale3D, PrePivot, component Translation, Rotation, Scale, Scale3D and absolute flags must remain observable between queries.

## Proof

Run amr_unit_tests collision_nearby_leaves_match_full_walk_with_live_base_and_streaming. It passed. The fixture writes pose and then pose.z directly. The hit changes from the floor to a mover and back without a setter.

## Gain

| Scene | Host | Vita |
| --- | --- | --- |
| Rooftop | not measured | not measured |
| E3 | not measured | not measured |
| Plaza | not measured | not measured |
| Paper | not measured | not measured |
| move30 | not measured | not measured |

## Limits and reuse

An epoch would require exclusive control of writes or a narrower proven read-only interval. No timing change was shipped.

Mirror's Edge has a mark now that follows every reported store inside a tick, with a check that counts the missed
ones: [read the movers again only after a store](perf-mover-mark.md).
