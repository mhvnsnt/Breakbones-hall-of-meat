---
title: A runner whom she does not see stands at his next node at once
kind: rule
scope: game
status: host-proven
commits: [f4e18953]
files: [src/core/me_path.cpp, src/core/me_ai.h, src/core/me_sp01.cpp, src/core/me_player.cpp, src/core/player.h]
games: [Mirror's Edge]
---
## Problem
The policemen who chase Faith over the roofs fell behind and never came back, where on the PC they keep up with her.

## Cause
The PC cheats, and that part of `moveToward` (0x01238760) was missing. 0x01237090 moves a runner straight to the first node of his route when:
- she has not looked at him for more than a second, and that node is behind her camera;
- his route has three nodes or more, the second one is a move, and the node he comes from is not;
- nobody else uses the first two nodes, and there is room for him.

He is turned to the next node, goes back to the walking move, and keeps his acceleration. His speed is that of a run, or of a walk when the
next jump wants a straight run (0x011ed320).

## Change
`runs_unseen`, asked before anything else in the walk. `me_player_view` is the camera of the player, which the aim help used already.
`me_bot_set_rotation` is the body of `TdSetRotation`.

## Why it is safe
Only a pawn with `bCanDoTakedownMoves` asks: the pursuit policemen. The test of the room is that of the PC, a test placement, which changes
his place without a touch and without a new base. For other guards it costs one flag per tick.

## Proof
PC function run beside ours on 4000 drawn inputs, with the speed question run for real: `runs_unseen`. No pursuit was played.

## Limits and reuse
The cuts of the camera count as its last place, as on the PC. The place that the room test gives is an answer of the case.
