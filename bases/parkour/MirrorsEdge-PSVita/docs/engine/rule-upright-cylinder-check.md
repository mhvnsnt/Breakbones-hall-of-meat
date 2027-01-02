---
title: A cylinder that nobody carries is round for a sweep
kind: rule
scope: engine
status: host-proven
commits: [43442bd9, 30e8041b]
files: [src/core/cylinder_check.cpp, src/core/cylinder_check.h, src/core/actor_collision.cpp, tests/unit/test_cylinder_check.cpp]
games: [Mirror's Edge]
---
## Problem
A box or a line that passed the corner of a cylinder was stopped by the square around it.

## Cause
`UCylinderComponent::LineCheck` (0x00d33630) and `PointCheck` (0x00d33260) test a circle with the radius of both bodies. We did that
for pawns, with another rounding, and took the enclosing box for every other cylinder.

## Change
One function for all: `cylinder_line_check` and `cylinder_point_check`, in the order of the PC.

## Why it is safe
A pawn against a pawn was round before and gives the same hit or miss.

## Proof
MEASURED, function bench, made-up cylinders: 1,190 of 3,544 sweeps had other bits before, none of them another hit or miss.
Now 0 of 40,000. A cylinder without a pawn was a square: hit or miss differed for 1,028 of 3,544.

## Limits and reuse
No switch. To see the old answer, build the commit before these.
