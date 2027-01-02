---
title: A policeman looks at the corners of her body only when she is within 20 units
kind: rule
scope: game
status: host-proven
commits: [9313e5d5]
files: [src/core/me_ai.cpp]
games: [Mirror's Edge]
---
## Problem
The last lines of sight of a policeman, those to the corners of her body, were not the lines the PC draws.

## Cause
`ATdAIController::vf_348` (0x011ebaa0), once the straight line to her is blocked:
- for his enemy, the limit of 20 units goes to her `Location`. The engine measured it to the followed view point, which is higher;
- of the four corners the nearest and the furthest are left out, but measured from the origin of the level, not from his eyes;
- the order of the corners is (-,+), (+,+), (-,-), (+,-).

## Change
`can_see_player` does the same. The odd origin is the PC's own; it decides which two corners are left, so it is kept.

## Why it is safe
The same number of lines at most. No new read.

## Proof
PC function bench, case `sight`: 230 inputs differ in the range of the game before, none after, bit for bit.

## Limits and reuse
It shows only when he stands against her with something thin between them. No whole game was played with it.
