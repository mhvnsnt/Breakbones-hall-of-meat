---
title: Build Alice's collision from the simple shapes only
kind: rejected
scope: engine
status: rejected
commits: [c7d582a7]
files: [src/core/collision.cpp, src/core/scenario.h]
games: [Alice]
---
## Problem
The collision of Alice W1 takes 103,758,124 bytes with one tree per level.

## Cause
It holds both shapes of each mesh, triangles and simple ones, while the original tests only one of them per query.

## Change
Option `collision_source cooked_flags`: put in the file only the shape that the flags of the mesh select. It is still in
the code, off by default.

## Why it is safe
It is not yet. Our simple shapes are tested as surfaces, the original tests solids, so a pawn inside a shape is not seen.
Queries that ask for the triangles find nothing.

## Proof
435 unit tests and two routes of L1 pass, but the replay att19 and two test windows named "CU" regress (c7d582a7).

## Gain
Size of 14 files of W1: 103,758,124 -> 3,981,756 bytes (host). Vita not measured.

## Limits and reuse
The [rule of the flags](rule-static-mesh-simple-collision.md) is right, and Mirror's Edge uses it. To accept it for Alice,
add tests against solid shapes and keep the triangles for complex queries.
Detail: [COOKED_COLLISION_FLAGS.md](../COOKED_COLLISION_FLAGS.md).
