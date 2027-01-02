---
title: The time a policeman gets for a move comes from its length and his speed
kind: rule
scope: game
status: host-proven
commits: [0c43273f]
files: [src/core/me_path.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman with no wanted speed, or one that flies or swims, got a wrong time before his move was given up.

## Cause
`move_timeout` had only the case of a man on the ground, in the arithmetic of a float.

## Change
`move_timeout` follows 0x00f2ee30 and 0x01232e50: half a second when `DesiredSpeed` is 0, `AirSpeed` and `WaterSpeed` in
the air and in water, the length in 53 bits. It takes the way that is left, as the PC does, not the goal.

This changes the game a little, and it was not played yet.

## Why it is safe
On the ground, with a wanted speed, the result moves by last bits only.

## Proof
`bot_move_timer` of `tools/pc_function_bench` (`me/bot-pawn-bench`): 4,000 inputs, same, bit for bit, 19 of 20 branches.

## Limits and reuse
Bench only: no whole level, no console. No cost to speak of: it runs once per move.
