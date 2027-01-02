---
title: A link between two covers has the cost of the engine
kind: rule
scope: engine
status: host-proven
commits: [3966019e, 6d4433d1]
files: [src/core/me_path.cpp, src/core/me_path_fields.h, tools/pc_function_bench/cases_td.py]
games: [Mirror's Edge]
---
## Problem
A guard could follow a cover slip, a mantle or a wall climb of the engine, moves that no pawn of this game can do. He
could not follow a turn from cover to cover when the far cover was not his goal.

## Cause
Our search gave every link the cost of `TdReachSpec`. The children of `ForcedReachSpec` have a cost of their own on the PC.

## Change
`forced_cost`, after the size, the fall and the flags of the link:
- 0x00f9fef0 cover slip, 0x00f9fe60 mantle, 0x00f9ff70 floor to ceiling, 0x00f9ff30 wall: closed unless the pawn has
  `bCanCoverSlip`, `bCanMantle` or `bCanClimbCeilings`.
- 0x00f9fec0 swat turn, 0x00f9fe10 slot to slot, 0x00f9fdc0 the parent: the length and the cost of the node.
- The limits, the turns, the other guards and the rule "a cover only as a goal" do not count there.

## Why it is safe
The class of a link is read once per class. Any other link meets one more test and gives the same number.

## Proof
`bench.py path_cost_slot path_cost_swat path_cost_slip path_cost_mantle path_cost_ceiling path_cost_wall`: 2000 inputs
each, the same bit for bit. `path_cost`, `path_cost_own` and `path_cost_vault` stay the same. The code of g18 differs in all six,
from 437 inputs (ceiling) to 1815 (slot, swat).

## Gain
A correction. MEASURED in the 641 packages of the campaign: 2 cover slips (Boat_PDeck_Spt), 4 swat turns
(Convoy_Mall_Spt), 1 mantle (Cranes_Roof_Spt). A guard meets one only when he stands on a cover.

## Limits and reuse
- Changes the game a little, not played yet.
- `SpecialCost` of the scripts (0x00f9f8b0) counts as 0: the only body in the packages read is empty.
- `BlockedBy` (0x00f9f910) is not read, as for every other link.
- Any game with covers of the engine can use it.
