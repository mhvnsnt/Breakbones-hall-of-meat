---
title: The turn of a policeman's legs keeps the signs of the PC
kind: rule
scope: game
status: host-proven
commits: [d5f38c1b]
files: [src/core/me_sp01.cpp]
games: [Mirror's Edge]
---
## Problem
The matrix that turns the legs under the body had zeros with another sign than on the PC. No player sees it; a
comparison with the PC does.

## Cause
Ours wrote the matrix by hand from one angle. The PC (0x01233b30) makes it from a whole rotation.

## Change
`tick_bot_legs` takes the matrix of `rot_axes`.

## Why it is safe
Same angle, same matrix; only the signs of zeros move.

## Proof
`bot_legs` of `tools/pc_function_bench` (`me/bot-pawn-bench`): 4,000 inputs, same, bit for bit, 8 of 8 branches, with the
sine table of `me/sine-table`.

## Limits and reuse
Without `me/sine-table` the sines themselves differ by last bits.
