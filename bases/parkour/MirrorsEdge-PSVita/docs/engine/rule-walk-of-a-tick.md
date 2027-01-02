---
title: The walk of one tick, piece by piece
kind: rule
scope: game
status: host-proven
commits: [cc301b7b]
files: [src/core/movement.cpp, tools/pc_function_bench/cases_walk.py, tools/pc_function_bench/host_movement.cpp]
games: [Mirror's Edge]
---
## Problem
The walk splits a tick into pieces of 0.05 s and looks for the floor after each. In rare places ours went on from another
contact than the PC, or stopped where the PC goes on.

## Cause
Read in `ATdPawn::physWalking` (0x012bef70):

- On a slippery ramp the pawn drifts down after each piece. The contact of that drift is what the next step up starts from.
  Ours kept the contact of the floor.
- When a script gives the pawn another movement at a wall, only the fall and the water stop the walk. Ours stopped for all.
- A floor that is too steep moves her down whatever the time of the contact is.
- A return to the place before the tick leaves `bJustTeleported` set. Ours cleared it.
- The time that a fall gives back is rounded in one way at a wall and in another at an edge. The drift uses gravity before
  its rounding. The wanted direction at an obstacle comes from a division, not from the fast root.

## Change
`walk_steps` follows the PC in these points and tells whether another movement must take the rest of the tick. `walk` hands
it over. `step_up` has the way of a pawn who no longer walks: up the slope, and no way down after it.

This changes the game on slippery ramps between 8 and 45 degrees, and where a script reacts to a wall.

## Why it is safe
On a level floor without obstacles no number changes, except the last bits.

## Proof
The bench case `walk` runs the whole PC function with its step, its speed and its walls on 15,924 inputs. The moves, the
questions to the world, the events, the speed, the floor, the base and the time left are the same bit for bit. With 3.2 in
the place of 3.3 for the friction of a slippery floor the case is red, and so it is with 1.8 for the 1.9 of the height.
`start_physics` and `perform_physics` hold the two functions above the walk, 4,000 inputs each. Both are red with a wrong
program.

## Limits and reuse
The bench answers the look for a ledge, the material of an uncontrolled slide, `SetBase` and `setPhysics`. The one test
that only guards take, before they fall from an edge, is not in the case. Nobody swims in this game.
