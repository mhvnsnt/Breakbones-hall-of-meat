---
title: The pursuit cop runs on after a jump, climbs with his clip and ends his slide
kind: rule
scope: game
status: host-proven
commits: [9953089b, b93a5a63]
files: [src/core/me_parkour.cpp, tools/pc_function_bench/cases_pursuit.py, tools/pc_function_bench/host_td_moves.inc]
games: [Mirror's Edge]
---
## Problem
The pursuit cop has moves that no other guard has. Our runtime gave them only the tick that all bots share. After each
jump the script asked how far his route goes on, and got zero. It then chose the landing that stops him. His slide did
not end by distance or by speed. In a run up a wall his body did not follow the clip.

## Cause
Eleven native functions of the PC were absent.

## Change
| Move | Rule | PC |
| --- | --- | --- |
| Jump | The place of the landing is the floor under the node of his route | 0x011f7a50, 0x011f7bc0 |
| Jump | The clip of the landing starts when the fall that is left takes less than `AnticipationTime` | 0x01207970, 0x012079f0 |
| Landing | The stretch is the distance to the last node that lies ahead of him, less 50 at a node with another move | 0x012406f0 |
| Jump to an edge | He stops the clip of the jump 0.15 seconds before the place | 0x0120c060 |
| Run up a wall | He is as far along the way as the clip is in its time | 0x0120bc00 |
| Heave over an edge | The same, with a sweep | 0x0120bd80 |
| Slide | It ends after `DistanceToTravel`, or under 50 units per second | 0x01208d20, 0x011f8930 |
| Step back | Body and legs turn in 0.3 seconds, and not while the game is paused | 0x011f8ac0 |

## Why it is safe
Each rule asks for the class of the move. In the packages of the game only `TdBotPawn_PursuitCop` has them, and only
packages of Factory, Boat and Convoy name him. No package of chapters 0 and 1 does.

The other guards pay for up to eight more tests of the class of their move in each tick. The time on the console was not
measured.

## Proof
`cases_pursuit.py` holds eleven cases: bit for bit the same as the PC program, on 4,000 inputs each. Ten changes of one
number in our code turned the cases red.

## Limits and reuse
- Nobody has played this, and no level with a pursuit cop was run.
- `UWorld::MoveActor`, `AActor::SetLocation`, the traces and the tick of the class above are answered by the case.
- A flight of this cop that his clip drives, without a precise place, is not proven.
- `TdMove_BotJump` is in no list of moves that we found. Its rule is the one of `TdMove_JumpBot_Base` with one more flag.
- The speed at the start of his jumps (0x0123b7f0) and the end of the heave (0x01244460) belong to another repair.
