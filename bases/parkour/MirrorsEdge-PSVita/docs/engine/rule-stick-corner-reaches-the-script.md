---
title: A pushed corner of the stick reaches the script before anything shortens it
kind: rule
scope: game
status: host-proven
commits: [a2f2979a]
files: [src/core/me_world.cpp, src/core/player.cpp, src/automation/me_route.h, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_me_controls_30fps.cpp]
games: [Mirror's Edge]
---
## Problem
Stick to the side and a little forward, then jump: the PC does a dodge jump (move 33), ours did the plain jump (move 11). Found in Chase,
seed 15, tick 2785, stick at .99 to the right and .41 forward.

## Cause
The choice is in the script of the game, which we run. `TdPlayerMoveManager.HandleMoveAction` asks the dodge jump first, then the spring
board, then the jump. `TdMove_DodgeJump.CanDoMove` wants `bMoveActionMax`, a hint to the left or the right, no uncontrolled slide and no
heavy weapon. It asks neither for a speed nor for where she looks.

`TdPlayerController.SetInputHint` sets both from the raw axes: sideways above .3, and `bMoveActionMax` above .96 on that axis alone.
`TdPlayerInput.PlayerInput` calls it first and shortens the two axes to a length of 1 only afterwards. The bindings of the PC cut each axis
alone, so a corner arrives longer than 1. Our `me_stick` shortened the pair before the script: .99 and .41 became .93 and .38, below .96.

## Change
`me_walk_stick`: a pair longer than 1 goes to the script as it is, and the script shortens it. Inside the unit circle nothing changes, and
the two rules meet at its edge. The stick that looks keeps `me_stick`.

## Why it is safe
- The walk is the same: the script shortens the pair itself, with the same direction.
- **Changes the game, not played yet**: a dodge jump, a dodge from a wall and a fast way down a ladder ask for .96 on one axis. A corner of the
  stick now gives them, as on the PC.
- The round dead zone of 15 % that the owner chose is untouched.

## Proof
`me_flight_stick_chooses_the_dodge_jump_as_on_the_pc` runs the script of the game twice, with the values that the PC bindings give and with the
stick bytes through ours: every place of the stick standing, one in 25 at 26, 200 and 720 units a second and with her look 49 and 77 degrees away
from her body. 79,056 places, 2,312 of them dodge on the PC, 0 chosen otherwise. Then the press itself, both sides, at three speeds. Red with
the old rule, where each of the six presses gave move 11.

`me_controls_30fps_route_stick_as_on_pc` now covers the corners of the stick that walks. It left them out before.

Chase, seed 15, first tick of the move, against the recording `chase-c` of the PC:

| | PC | Before | Now |
|---|---|---|---|
| Move | 33 | 11 | 33 |
| Place | 7366.871, 34785.883, 3398.093 | 7361.715, 34804.523, 3407.298 | 7366.871, 34785.895, 3398.094 |
| Speed | 6.67, -294.73, 246.66 | -147.95, 264.26, 549.46 | 6.71, -294.61, 246.68 |

18 seeds of Chase on g15: 9 passed before and 10 now, seed 15 is the new one. The other 8 stop at the same checkpoint and line as before.

## Limits and reuse
The angle still comes in through our dead zone. With the thumb at the round edge of the stick (COMPUTED from the limits of the script):

| The script wants | Thumb on the PC | Thumb on the Vita |
|---|---|---|
| Dodge, more than .96 to the side | within 13.6 degrees of the side | within 16.3 degrees |
| "Forward" and not "sideways", less than .3 to the side | within 30.7 degrees of forward | within 17.5 degrees |

The second row is open. A wall climb, a speed vault and a step up need "forward", so a thumb 18 to 30 degrees off gets them on the PC and not
here. It follows from the dead zone that the owner chose, so it is the owner's decision. `forward_hint.flag` gives them:
[register](rule-forward-hint-of-the-stick.md).
