---
title: The acceleration that the stick asks for in a walk
kind: rule
scope: game
status: host-proven
commits: [4cd43d26]
files: [src/core/me_player.cpp, src/core/ue_math.h, src/core/detmath.h, tools/pc_function_bench/cases_walk.py]
games: [Mirror's Edge]
---
## Problem
On one input in eleven the acceleration or the rest of the sprint energy was not the one of the PC. Most differences were
in the last bits. Some came from the "no stick" test.

## Cause
Read in `ATdPawn::GetWalkAcceleration` (0x012b57f0):

- The sums go z, y, x and the products of the two factors stay apart until the end.
- The energy that is lost comes from one division in extended precision. Ours rounded twice.
- The stick counts as "at rest" when each part of the wanted direction is under 0.0001, after it has been made a unit vector.
- The matrix of a rotation (0x004a0d70) multiplies the sines in another order than ours when the pawn has a roll.

## Change
`player_acceleration` follows that order. `matrix_axes` is the matrix of the PC, for callers whose PC function builds it.
`rot_axes` stays as it is for all others. `detmath::pow_double` gives the power before it is rounded.

The player sees no difference. The speed of a run moves by some millionths of a unit.

## Why it is safe
The sprint takes the new matrix, unit vector and "at rest" test too. `GetSprintAcceleration` (0x012bd920) starts with the
same three on the PC.

## Proof
The bench case `walk_acceleration` runs the whole PC function on 4,000 inputs, with 19 of 20 branches. Acceleration and
energy are the same bit for bit. The code before this change was red on 361 of them.

## Limits and reuse
The game never gives the player a roll while she walks, so `matrix_axes` and `rot_axes` agree there. A case that turns red
on a roll alone should try `matrix_axes` first.
