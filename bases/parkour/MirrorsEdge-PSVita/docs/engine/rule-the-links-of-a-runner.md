---
title: A guard who chases her starts the move of his link, and takes a run-up
kind: rule
scope: game
status: host-proven
commits: [3932146c]
files: [src/core/me_parkour.cpp, src/core/me_path.cpp, src/core/me_navigation.h, src/core/movement.cpp, tools/pc_function_bench/cases_td.py, tools/pc_function_bench/host_movement.cpp, tools/pc_function_bench/host_path.cpp, tools/pc_function_bench/host_td.cpp, tools/pc_function_bench/host.cpp, tools/pc_function_bench/host.h]
games: [Mirror's Edge]
---
## Problem
The runners who chase Faith (TdBotPawn_PursuitCop) go over the roofs of chapters 6 and 8 on links that hold a move.
Three of the six kinds did nothing: slide under an obstacle, jump from the ground to the edge of a wall, jump over a gap
to the edge of a wall. A short jump up to a higher place played the clip of the short jump with the numbers of the
medium one. At the end of a roof the runner had whatever speed he had, not the one that brings him to the other side.

## Cause
[The first version](rule-pursuit-moves.md) had the jump, the vault and the run along a wall. Its short jump compared the
drop with its sign, where the PC takes the distance. The speed before an edge did not exist.

## Change
- 0x01244460, 0x012459c0 and 0x01244020: the three links that were missing. 0x01243d00: the short jump asks for a
  difference of height of 10 units at most, up or down.
- 0x0123d620: a link without a move ends a slide.
- 0x01233c10: when 0x011ecc20 says that he needs a speed, a runner on foot goes from the speed that he has to it, slow,
  fast, slow (0x01232570), and has it at the place that 0x011ece30 gives. For a link that goes down by a fall this is
  the edge, and the speed covers what is left in the time of the fall (0x0123b7f0). For a node of a jump, a vault or a
  run along a wall it is the node, and its ForcedSpeed.

## Why it is safe
Only a pawn with bCanDoTakedownMoves gets the speed, and only TdBotPawn_PursuitCop writes that flag. The links with a move
are in Convoy_Conv, Convoy_Roof, Factory_Arena and Factory_Pursu alone. For other guards one flag is read per tick, and a
link that starts sets bCheckForLedges. I found no reader of it, in the scripts or among the Td functions of the PC.

## Proof
Function bench, 4000 inputs for each case. `link_jump link_slide link_vault link_walk should_force_speed forced_speed
link_speed link_falls` are the same bit for bit. `link_grabheave link_jumpintograb link_wallrun runner_velocity` are the
same but for the estimate of the inverse square root: 0.0005 units, 0.0002 units per second, one rotation unit of 65536.
The version before is red in six of the seven links: the short jump on 157 inputs, slide, grab and heave and jump into
grab on all of them or on all that meet a wall.

## Gain
None in speed: this changes the game, not played yet.

## Limits and reuse
In a level the jumps and the runs along a wall end where they should (rule-what-a-landing-asks.md). NOT PROVEN there:
moves 67 and 68 and the slide. The jumps need me/guard-moves (1777590d): without his turn in the run a cop who lands
facing the wrong way falls off the roof. UReachSpec 0x00fa1fd0, which looks for something in the way of a link, has no
effect in this game.
