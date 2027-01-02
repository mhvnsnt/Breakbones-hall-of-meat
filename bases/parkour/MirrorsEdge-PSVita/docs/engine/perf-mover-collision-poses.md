---
title: Rebuild the collision of a mover only when its transform bits change
kind: perf
scope: engine
status: host-proven
commits: [9fd8cfab, 9b66cebc, a262fef5, 168bf333, 538bbddc]
files: [src/core/collision.cpp, src/core/collision.h, src/core/movement.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Doors, lifts and other `InterpActor` meshes must collide at their live position, and each sweep computed it.

## Cause
A cooked collision world is static. A mover needs its matrix, inverse and bounds from `Location`, `Rotation`,
`DrawScale`, `PrePivot` and the component transform, which scripts and Matinee write at any time.

## Change
- Mover instances are listed when a level is adopted (`instanced_movers_` in `src/core/collision.cpp`), with
  the address of the collision flag they share. A disabled mover is skipped before its pose is read.
- The packed inputs of the pose are kept. When the bits are equal, the matrix and bounds are reused.
- The read-only scope in a262fef5 skips repeated pose comparisons. TdPhysics walking sweeps
  bypassed that scope. They now use a [nearby mover batch](perf-walking-mover-window.md)
  for each uninterrupted part of a walking substep (d2d81e03).
- Moving brushes are refitted, not rebuilt.

## Why it is safe
The cache compares raw transform bits. The read-only scope excludes encroachment, touches and
other calls that can run script or move an actor. The [walking batch](perf-walking-mover-window.md)
also ends before native wall or bump callbacks and base changes. A callback can move a door
even when it runs no script.

## Proof
Unit tests on moving brushes and on movers disabled, moved and scaled between two sweeps; golden replay hashes
unchanged.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Any | not measured in isolation | not measured in isolation |

## Limits and reuse
Only `InterpActor` placements stored with a local mesh are treated as movers. In a new game, check which other
classes move their collision (`KActor`, vehicles) and that the cook keeps a local mesh for them.
