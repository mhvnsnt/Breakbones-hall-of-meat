---
title: A policeman who must go back turns round in his run
kind: rule
scope: game
status: host-proven
commits: [1777590d]
files: [src/core/me_path.cpp, src/core/me_bot_motion.h]
games: [Mirror's Edge]
---
## Problem
A policeman in full run whose next point was behind him curved round to it. On the PC he plays a turn on his own ground,
move 44.

## Cause
Nothing of ours ever asked for move 44. [The start and the stop](rule-bot-start-stop.md) left it aside.

## Change
- `turn_running` (0x01234440), asked by `walk_toward` (0x01238760) before the next node is taken. He must be in full run
  (walking state 4, not `bIsWalking`), in move 1, and `CanDoMove(44)` must agree. The point must be more than 125 degrees
  from his body, 90 on the first leg of an order (`bFirstMoveTowards`).
- When he runs past his node (`bRunPastNode`), the point must be at least 100 away. When the point is the end of the
  order, that end must be more than 100 away. A middle node has no such limit.
- Not asked while he waits for a rotation or lines up with a special move (0x011e7e40).
- `me_tick_bot_gait`, move 44 (0x0120b770): the clip turns him; what it lacks comes from `RotationCompensationRate`, and
  the legs follow the body.
- `pc_yaw_of` (0x0116e670): the yaw of a direction to the last bit of the PC.

This changes the game, and it was not played yet.

## Why it is safe
Only `TdBotPawn` is concerned. The move, its clip and its end are the script of the game. Every constant is the PC's.

## Proof
The function of the PC alone against ours (`tools/pc_function_bench` of `me/guard-moves-bench`), 4,000 inputs each:

| Case | Before | After |
|---|---|---|
| `turn_running_step`, the whole step of ours | `SetMove` missing on 1,737 | same, bit for bit |
| `turn_running_tick` | 1,999 differ | same, bit for bit |
| `turn_running` | no such function | same, bit for bit, 28 of 30 branches |

The two branches never reached belong to the comparison of two places when only z differs by a value that is not a number.

## Limits and reuse
Bench only: no whole level, no console. How often a policeman meets the case in a level was not counted.
Cost: a few comparisons per step of a running policeman; not measured.
