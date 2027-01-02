---
title: The speed of a step rounds its limit and its rate once
kind: rule
scope: game
status: host-proven
commits: [8cb102c0]
files: [src/core/movement.cpp, tools/pc_function_bench/cases_walk.py, tools/pc_function_bench/host_movement.cpp]
games: [Mirror's Edge]
---
## Problem
With the same acceleration, speed and friction, the speed that ours gave to a pawn was not the number of the PC. The
bench found 362 of 1,791 inputs inside the range of the game with another speed.

## Cause
`ATdPawn::CalcVelocity` (0x012b3050) multiplies two factors, the one of the taser and the `SpeedModifier` of the move, and
keeps the product in a register. It rounds once, when it stores the limit and the rate. Ours rounded the product first.

`APawn::CalcVelocity` (0x00efc460) follows the animation. With root motion of the kind "velocity" its rate is at least the
one that reaches the speed of the clip within the step. Ours compared the rate with the speed itself, 30 to 60 times less.

## Change
- The product stays unrounded until it is used.
- The rate of the animation is its speed over the step.
- Braking is one function for both. The sums follow the order of the PC.
- A forced acceleration of a pawn who stands uses the direction of the rotation as it is, not normalized again.

What changes in the game: the last bits of the speed whenever a move has a `SpeedModifier` other than 1. The rate of the
animation changes nothing today. No script of the game sets that kind of root motion, they only compare with it.

## Why it is safe
The same factors give the same speed up to its last bits. Only root motion of the kind "velocity" gets another number, and
nothing in the game asks for it.

## Proof
The bench case `calc_velocity` runs both functions of the PC on 5,763 inputs. The nine numbers of velocity, acceleration
and root motion velocity are the same bit for bit. The code before this change is red in it.

## Limits and reuse
The branch for `bPreciseDestination` is not compared. Only a game over the network sets it.
