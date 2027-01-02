---
title: The steps of a run along a wall
kind: rule
scope: game
status: host-proven
commits: [0f706fe4, 96455758]
files: [src/core/movement.cpp, tools/pc_function_bench/host_movement.cpp, tools/pc_function_bench/cases_td.py]
games: [Mirror's Edge]
---
## Problem
In a long frame Faith ran along a wall for one step more than on the PC. A run that met a sloped floor at the foot
of the wall could take hold of the wall with a part of the step that the PC no longer has.

## Cause
0x012bba30 (the run) is not the twin of 0x012bcc00 (the climb):
- The run adds 1 to its count before the loop (0x012bbcef) and again in each turn. The climb does it in the loop only.
- The first contact is a floor when its normal is above `WalkableFloorZ`. The PC then goes up by
  `MaxWallStepHeight`, forward and down again with one and the same contact. The next line reads the time of that
  contact, which is now the one of the way down (0x012bc10e). Ours kept the time of the first contact.

## Change
Both rules in `TdPhysics::wall`. A trace that hits a wall that turns away ends the run without a look at the
physics, as at 0x012bcba6. It also falls when the run has met a floor on the way and is walking already: ours
went on walking there (96455758).

## Why it is safe
A frame up to 0.3 s has fewer than seven steps of 0.05 s, so the first rule is seen in a hitch only. The second one
needs a contact with a floor before the wall is held.

## Proof
`bench.py wall_run wall_climb`: the world answers both sides with the same contacts, and the place, the speed, the
floor, the turn, the events and the number of moves and traces are compared. MEASURED before: 745 of 16686 inputs of
the run differ, the largest by 107 units. After: none, but for last bits (0.00025 units, 0.0011 units per second)
that come from the guessed `rsqrtss` of the PC. A longer list of inputs then found 3 of 18360 with a run that
lands and leaves the wall in one frame; none after 96455758. The climb needed no repair: only last bits differ in 12960 inputs.

## Gain
None in time. The code does the same work.

## Limits and reuse
`CalcVelocity` is answered by a short stand-in on the PC side. The search for a new base in `SetPhysics` is left out.
Not played yet. `host_wall.inc` has a world that answers from the case: other physics of a pawn can use it.
