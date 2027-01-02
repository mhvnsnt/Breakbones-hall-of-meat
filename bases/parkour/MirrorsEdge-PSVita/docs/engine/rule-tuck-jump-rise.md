---
title: The rise of a tuck jump is a step like the others
kind: rule
scope: engine
status: host-proven
commits: [8d40b8a3]
files: [src/core/movement.cpp]
games: [Mirror's Edge]
---
## Problem
- Under a ceiling, a tuck jump rose a little further than on the PC.

## Cause
- `TdMove_Coil.PrePerformPhysics` (0x0120BF70) raises her with the same `MoveActor` (0x00C12050) as each other step. We used a sweep of our
  own: without the simple body of a mesh, without the distance kept from the contact, and without the place relative to her base.

## Change
- `me_advance_coil` calls `me_move_pawn`.

## Why it is safe
- In free air the rise is the same, the test compares it tick by tick at 30 and 60 ticks a second.
- **It moves the game, as on the PC**: under a ceiling she stops at most a tenth of a step (0.8 units) lower.

## Proof
- `me_parkour_sp00_coil_boost`, a ceiling 2 units over her head: the rise ends at 1.2 units (30 ticks a second) and 1.6 (60), the
  contact less a tenth of the step, the rule of the simple body of a mesh (0x00DBB00E). Red with the old function (2.0 and 2.0).

## Limits and reuse
- No recording of the PC shows a tuck jump under a ceiling.
