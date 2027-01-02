---
title: The PC gives no jump after she has left an edge
kind: rejected
scope: game
status: rejected
commits: []
files: [src/core/movement.cpp, src/core/me_parkour.cpp]
games: [Mirror's Edge]
---
## Problem
A jump key that comes a tick after the edge does nothing, and she falls. Many games still give the jump for a moment.

## Cause
Read in the PC game:

- `ATdPawn::physWalking` (0x012bef70) finds no floor and, in the same tick, calls `Falling`, `setPhysics` and `SetMove` for
  `MOVE_Falling` (0x012c06ce to 0x012c0818). For the player it asks for no speed, height or time.
- `TdMove_Falling.CanDoMove` refuses only out of a young skill roll, or out of a crouch or slide without room to stand.
- While she falls `TdPlayerMoveManager.HandleMoveAction` sends the jump key to `MOVE_WallKick`. `TdMove_WallKick.CanDoMove`
  returns false, always.
- `PlayerWalking.PlayerMove` clears `bPressedJump` at the end of each tick. A key pressed in the air is not kept for the
  landing.

`UTdPhysicsMove::PrePerformPhysics` (0x01206df0) keeps her in `MOVE_Jump` after a jump until she falls at 400. That gives no
second jump, because the key goes to `MOVE_WallKick` there too.

## Change
None. Ours runs the same scripts and makes the same call in the same tick (`me_walk_off_ledge`).

## Why it is safe
A moment of grace would be a rule that the PC game does not have.

## Proof
On line 51 of the chase route, four builds: 47 of 47 keys that came on the roof gave the jump, 21 of 21 that came in the
air gave none.

## Gain
- Host: none, no change.
- Vita: none, no change.

## Limits and reuse
The walk itself is compared with the PC in [the walk of one tick](rule-walk-of-a-tick.md). What can be won is the
[delay of the pad](perf-pad-late.md).
