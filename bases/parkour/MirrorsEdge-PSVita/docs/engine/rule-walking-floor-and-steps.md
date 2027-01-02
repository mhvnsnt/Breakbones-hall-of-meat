---
title: Height above the floor, steps, ramps and base of a walking pawn
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [87967d9f, 0d2314e3, 2ec3e329, 8b0826c6]
files: [src/core/movement.cpp, src/core/movement.h, src/core/me_trace.h, src/core/natives_engine.cpp]
games: [Mirror's Edge]
---
## Problem
Tests expected the pawn to stand exactly on the floor. The game does not do that, and running up a ramp was too slow.

## Cause
The walking code keeps a small gap under the pawn, and passes one contact from one part of the tick to the next. Script
shows none of this.

## Change
In `TdPhysics` (`src/core/movement.cpp`):
- the floor is searched down to `MaxStepHeight` + 2. If the gap is under 1.9 or above 2.4, the pawn is moved to a gap of
  2.15. A pawn 48 units inside a box goes up once by 2.15 and then stays there;
- contacts are pulled back a little by the trace itself, so a resting pawn is 3.15 above the height of the roof;
- measured limit of a step: 36 to 40 units pass, 42 to 48 block;
- when a walk starts against its own ramp, the step code gets the normal already in the contact, not the normal of the
  floor. The first tick then has the full speed of flat ground;
- the floor check is skipped for a pawn that did not move, on world geometry, if its offset from `Base` is unchanged and
  `bForceFloorCheck` is off;
- `RelativeLocation` is refreshed by every move that is not zero, not by `SetBase`;
- a teleport (`SetLocation`) removes the `Base` of a pawn and sets a flat `Floor`.

## Why it is safe
Alice uses another solver in the same file; the profile selects the path.

## Proof
Recordings of the running PC game at a time step of 1/30 s, repeated with identical bytes. Our replay: at most 0.25
units and 0.385 units/s of difference on the stairs, 0.033 units on the natural route
(`reports/pc-oracle-sp00-walking.md`, 2026-12-21). Addresses: 0x012bfa16, 0x012c0110, 0x00c12bf8.

## Limits and reuse
Three differences remain: a start inside a wall, standing up after a crouch (1.15 units), and the speed when leaving a
vault. The floor normal on the last corner of a plank is right since a box meets
[the hulls of the package](rule-box-meets-hulls-of-the-package.md). The code found is Mirror's Edge's own pawn. The gap values were not
checked in another game. Do not write tests from the geometry; record the original.
