---
title: The end of a guard's landing asks six natives, and his two side rays look from the far end
kind: rule
scope: game
status: host-proven
commits: [925273f6, 83699cfb]
files: [src/core/me_navigation.cpp, src/core/me_navigation.h, src/core/me_path.cpp, src/core/me_ai.cpp, src/core/me_parkour.cpp, tools/pc_function_bench/cases_td.py, tools/pc_function_bench/host_path.cpp, tools/pc_function_bench/host_wall.inc, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
When a guard lands from a jump, the script TdMove_BotLanding.StartMove asks how far his way goes on, and
TdAIController.ShouldStopAfterMove whether he stops there. On this branch the script stopped with an error at the first
native that did not exist, and the guard stood where he had landed.

## Cause
IsForcedToWalkToNextNode, PointsLeftInPath and CalculateLandingStretch were missing. The pursuit cop has his own
version of the second script, which also asks PointReachableFrom, and his Possess asks HasSpawned. The states ShieldWall,
MeleeInterrupted and PursuitMelee start a move with TdMoveTo, which was missing too.

## Change
- IsForcedToWalkToNextNode 0x011ed320: the rule of me/guard-moves (1823a65d), which the bench had proven, under the
  script name that me/chapters (a4cefb9a) registered.
- PointsLeftInPath 0x011e7fb0 and HasSpawned 0x011e8190: from me/chapters (cbc02a82).
- CalculateLandingStretch 0x012406f0: from me/td-moves, as it is in me/gameplay-all.
- TdMoveTo 0x011e7da0: from me/chapters (93e1bb09). It clears the flags and the route, then does what MoveTo does.
- PointReachableFrom 0x011e9c00: the two side rays of 0x011e91f0 from the given start. The PC moves the guard there and
  back again.
- 0x011e91f0 itself: the PC casts both rays from the far end back to the guard, and normalises the way before it
  multiplies by his radius. Ours cast them from him. This one is asked for every guard who takes a route.

## Why it is safe
The natives were errors before. The rays cover the same two segments: only a ray that begins inside a body can answer
otherwise.

## Proof
Unit cases of me/chapters: 113 of the 115 cases of bots, routes and moves pass, one says SKIP, one is red (see Limits).
In a level: two cops of Pursuit_chase_end start five jumps and land five, two cops of combat_2 run along two walls and
pull themselves up, with no script error and no missing native. Before, TdMoveTo stopped a script 32 times there.
Chase, seeds 1 to 12, against 7b6857b6: all ten guards have the same place, speed and state at every sample.
Function bench, 4000 inputs or more: `points_left`, `script_forced_to_walk` and `script_forced_to_walk_from_ledge` are
the same bit for bit; `reachable_from` compares both ends of both rays, 0.0005 units at most (the estimate of the inverse
square root). Red with a wrong rule: without the extra point on 4000 inputs, with .6 for .7 in the corner on 7, and
`reachable_from` on all 4000 with the rays as they were.

## Gain
None in speed. This changes the game, not played yet.

## Limits and reuse
me_campaign_pursuit_jumps is red on this branch: the second cop falls off the roof before his third jump. He lands facing
away from his next node, and without the turn in the run (move 44, 0x01234440, me/guard-moves 1777590d) he takes a wide
circle at 650 units a second. MEASURED with both branches merged: six jumps, six landings, the last at tick 545. Do not
ship the jumps of the pursuit cops (3932146c) without me/guard-moves.
The test counted a landing by the anchor alone and lost two or three of the eight jumps when the end of the landing drops two
nodes in one tick. READ in the PC game: the poll asks twice in one tick (0x00ef8370, 0x00fa7b00), first for the jump
(0x011ef480), then for the landing (0x011efca0), and in between 0x01237090 can put a cop whom she does not see on the node
after it. The test takes his place on the last tick of the landing, same limit, and his anchor on that tick or the next.
MEASURED: 42.9 and 50.8 units from the goal, then 335.6 and 215.6 on the next tick, 0.0 from the later node. Six of six.
When merging, `forced_to_walk` is the same function on both branches: keep one, and `short_run` for `sharp_corner`.
Still without a body on this branch: GetNavpointClosestToPoint 0x011eca20 and FindBestTaserSpot, both asked by the state
Taser of the pursuit cop, and UpdatePlayerNavigationPointForShieldWall 0x01247ed0, which no script names.
UReachSpec 0x00fa1fd0, which looks for something in the way of a link, was read to its end and needs no code here: it
asks for pawns and other actors (flags 0x51), only KActor and its children carry bBlocksNavigation, and
AKActor::ShouldTrace 0x00ea0cb0 answers no unless the flags hold the movers bit. MEASURED in the emulator: seen in 0 of
512 states with 0x51, in 512 of 512 with 0x53.
