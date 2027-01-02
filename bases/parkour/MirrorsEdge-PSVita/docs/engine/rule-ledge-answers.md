---
title: Three ledge searches answer what the PC answers
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [01c8b284, 0859c53a, 84fa4229]
files: [src/core/me_parkour.cpp]
games: [Mirror's Edge]
---
## Problem
- A jump in front of a ledge kept the exclusions of the search before: a vault could be refused, or allowed where the level
  forbids it.
- Crouched at the edge of a roof, Faith could be stopped or let go where the PC does the other.
- A jump from one ledge to another wall of a different angle ended up to 0.41 radius (12 to 14 units) too near or too far.

## Cause
- `find_ledge_in_front` (0x012050F0) did not write `MovementExclusionVolume`, `bFoundLedgeExcludesHandMoves` and
  `bFoundLedgeExcludesFootMoves`. The search with the hands does.
- `me_check_ledge` (0x012B8A30): with one shoulder over the edge its ray was 1.41 times too short; with both, an edge that no
  ray found was left out, and the move along a leaning wall used the flat normal.
- `grab_transfer` (0x01208060) took the angle of the wall she goes to. The PC calls `CalculateRelativeExtent` (0x011F3C40), which
  reads the wall she leaves (`MoveNormal`).

## Change
- The three fields are written with each ledge found.
- The ray goes along the sum of the two unit directions, not made unit. An edge that no ray finds counts as near: the other near
  too, she stops; the other far, the move does not change.
- `extent_excess` serves `CalculateRelativeExtent` and the transfer. Without a wall it takes the one behind her.

## Why it is safe
The number of rays, their order and their flags are the same. What `me_check_ledge` returns moves her only when she is crouched
(state 15). Standing, it only chooses where the vertigo is tried.

## Proof
The functions of the PC run beside ours on the same inputs (function bench, branch me/moves-bench).

| PC function | Inputs | Different before | Now |
|---|---|---|---|
| 0x012050F0 ledge in front | 4000 | 2902, the three fields | none, places within 0.0005 |
| 0x012B8A30 edge under her feet | 5991 | about 790, up to 18.7 units | none, rays within 0.0005 |
| 0x01208060 next ledge | 11535 | 9993, up to 14.1 units | none, places within 0.002 |
| 0x011F3C40 extent | 4000 | 349, up to 24.0 units | none, within 0.00002 |

The roof of the first gap of the tutorial, played with the input of a recording of the PC: crouched, she slides along the edge and
over to both corners with the stick pushed, 750 ticks. She is held as on the PC, at most 0.71 units away. The run before this
change gives the same places: that roof does not show the fault, only the functions do.

Test changed because the game was right: `me_parkour_sp00_falling_ledge` expected her exactly 30 units from the wall. At 30 Hz the
normal of that wall is 0.99999994, and 0x011F3C40 (`1 - m*m` in 32 bits, 0x011F3F05) makes her 0.0086 wider. The test now uses that
formula, with the same tolerances.

The roof with the cranes in Flight, recorded in the real game (30 Hz): she falls in front of a fence with a lower roof edge behind
it. The line that looks for the edge starts inside the fence. While lines met triangles it ran through to the lower edge, and she
hung there without room to climb. With [the hulls](rule-line-meets-solids.md) it is a contact at time 0, as on the PC, and she
falls. `me_flight_she_never_hangs_behind_the_fence_as_on_the_pc` plays three of the recorded falls: the heights of the first six
ticks to .1, the tick in which she hangs and the one in which she climbs. Red with `ME_HULL_TRIANGLES=1`, a switch that is gone (she hangs at 3508.2).

## Limits and reuse
Not reached by these inputs: a ledge inside a `TdMovementExclusionVolume` (the search for the volume is answered "none"). It is the
function that the search with the hands already uses.
