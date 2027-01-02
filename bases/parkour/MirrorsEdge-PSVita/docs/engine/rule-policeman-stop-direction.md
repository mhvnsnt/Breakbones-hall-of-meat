---
title: A policeman who is about to stop goes on along his speed
kind: rule
scope: game
status: host-proven
commits: [e2424b56]
files: [src/core/me_path.cpp]
games: [Mirror's Edge]
---
## Problem
Between the order to stop and the first step of the clip, a policeman was pushed along the way he wanted to go. On the PC
he is pushed along the way he goes, so in a curve he stopped a little to the side of his place there.

## Cause
`me_tick_bot_gait` read `DirectionOfMovement`. The stop (0x011fdfd0) gives `VelocityDir` to the stride (0x01235300).

## Change
The stop reads `VelocityDir`. This changes the game, and it was not played yet.

## Why it is safe
Only move 41 of a `TdBotPawn`, before `bStopAnimationStarted`. On a straight way the two directions are the same.

## Proof
The function of the PC alone against ours (`tools/pc_function_bench` of `me/guard-moves-bench`, case `bot_stop_tick`):
4,000 inputs, 37 of 38 branches. Before, the acceleration was wrong on 1,433. After, all the same; the acceleration is
within 0.0079, which is the last bits of a number of thousands.

## Limits and reuse
Bench only: no whole level, no console. Cost: none.
