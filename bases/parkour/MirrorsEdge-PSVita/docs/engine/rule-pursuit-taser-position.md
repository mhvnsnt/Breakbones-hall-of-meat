---
title: Select a pursuit taser position and its fallback destination
kind: rule
scope: engine-in-game-file
status: proposed
commits: [296c1bb3]
files: [src/core/me_ai.cpp, tests/unit/test_me_sp01_kismet_ai.cpp, tools/pc_function_bench/cases_pursuit.py, tools/pc_function_bench/host_sight.cpp]
games: [Mirror's Edge]
---
## Problem
A pursuit cop asks where to stand to fire a taser (`TdAIManager.FindBestTaserSpot`) and, when there is no such place, for
the nearest node (`TdAIController.GetNavpointClosestToPoint`). Both natives were missing, so the script of the pursuit
stopped. Chapters 6, 7 and 8 have these cops.

## Cause
The script expects an answer and a point. Yes without a point means "ask again later". Only no lets it take the nearest node.

## Change
- `find_taser_spot` (0x01247500): the nearest node of the network, nearer than the range and the height, that the cop may
  use and that was not refused in the last 3 s. The manager makes one search per tick. The best node alone gets a ray
  (0x011eb1d0), from 93.15 above it to the place where the player was seen. A wall in between refuses the node for 3 s.
- `td_closest_navpoint` (0x011eca20): the same list, with lower bounds and a class. It leaves out the goal of another
  controller, and a node within 50 of the body of another one (0x012476f0), whatever the difference in height.
- `node_allows`: a node with a move (a jump, a vault) is usable only when it may be skipped (`bIsSkippable`, 0x01239f60).
  The older rule took each of them. The search of a firing position asks the same question and has the repair too.

## Why it is safe
Nothing is kept between two ticks. The script decides when to ask again, to move or to fire.

## Proof
MEASURED on the function bench, each on 4000 inputs: `taser_fallback_node` (0x011eca20), `taser_spot` (0x01247500 with the
sight of 0x011eb1d0) and `firing_position` (0x011ec190) give the bits of the PC. The three turn red when every node with a
move is usable, `taser_spot` also with a wait of 2 s for a refused node, `taser_fallback_node` with a distance of 49.

The unit case `me_campaign_taser_selection` calls both from the script side in a level of the game: the strict limits, the
second search of one tick, the wait of 3 s, the goal of another controller and the distance of 50.

## Gain
Changes the game, not played yet: the pursuit cops of chapters 6, 7 and 8 take a place and fire the taser, or come nearer.

## Limits and reuse
- The bench cases have no path limits, no class filter and no marker of a cover among the nodes. The limits have a case of
  their own.
- The replays of four saved fights (`me_campaign_taser_training`, `_approach`, `_interior`, `_celeste`) stay in
  me/chapters with their saves. They have not run on this code.
