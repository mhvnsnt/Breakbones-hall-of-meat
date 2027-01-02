---
title: The size of a flare follows the angle of the view
kind: rule
scope: game
status: host-proven
commits: [76e2e169]
files: [src/core/me_player.cpp, src/core/me_fade.h, src/core/me_parkour.cpp, src/core/me_parkour.h, src/core/world.cpp, src/core/world.h, src/core/me_native_gaps.cpp]
games: [Mirror's Edge]
---
## Problem
A `TdDirectionalFlareEmitter` kept one size from every side. On the PC it is large in front and fades to the side.

## Cause
Its tick (0x011b3270) was not written.

## Change
`me_tick_flare`: the cosine between the direction of the flare and the eye, to the power `Cone` (a whole number), times
`MaxScale`, is the `Scale` of the particle component. A flare with a `Light` uses the direction in which it throws that
light back.

This changes the picture, and it was not played yet.

## Why it is safe
It writes `FlareScale` and the scale of its own component, nothing else.

## Proof
0x011b3270 against ours (`flare` in `tools/pc_function_bench` of `me/bot-pawn-bench`), 4,000 inputs, same, bit for bit,
29 of 48 branches.

## Limits and reuse
Bench only: no picture was compared. Cost: two or three square roots per flare and tick.
