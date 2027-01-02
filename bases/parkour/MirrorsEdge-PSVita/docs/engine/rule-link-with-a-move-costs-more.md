---
title: A link with a move costs a guard more than a walk
kind: rule
scope: game
status: host-proven
commits: [c4399d04]
files: [src/core/me_path.cpp, src/core/me_path_fields.h, tools/pc_function_bench/cases_td.py]
games: [Mirror's Edge]
---
## Problem
A policeman who chases Faith can jump, vault, slide and run on walls between two path nodes. Ours gave such a link
the price of a walk of the same length.

## Cause
`TdMoveReachSpec` and `TdReachSpec_Vault` replace `GetDefaultCostFor` on the PC. Ours had the common one only.

## Change
- 0x012433b0, every link with a move but a grab: `WalkToNodeCost` more when the run before it is too short for the
  turn before that. The five limits are those of 0x011e7c00, from 500 units with a turn past 120 degrees to 300
  units with a turn past 60.
- 0x01244410, a vault: `iHighVaultCost` of its node when `bHighVault` is set, `iVaultOntoCost` otherwise.

## Why it is safe
The class of a link is read once per class. A walk does not enter the new code. The search asks the cost with the
nodes that it has set itself, as on the PC.

## Proof
`bench.py path_cost_move path_cost_grab path_cost_vault`: the same bit for bit. Before, 918 of 4000 inputs differ
for a move and every input for a vault. The cases put `CostForHeightDiff` at 0: the height of a link is repaired in
25f523bc, on another branch.

## Gain
A correction. The cost of a search is not measured.

## Limits and reuse
Changes the game, not played yet. The packages hold these links in Convoy_Conv, Convoy_Roof, Factory_Arena and
Factory_Pursu only, all for the policemen of the chase.
