---
title: Faith's hands on a wall go apart as she looks down
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [43294a71]
files: [src/core/me_player.cpp]
games: [Mirror's Edge]
---
## Problem
- With her hands on a wall, a look down changed nothing. On the PC each hand moves up to 15 units outwards.

## Cause
- `CheckAgainstWall` (0x012B4F10) takes the pitch of the view of her controller and moves the hands sideways. We took the pitch of
  her body, which is 0 on foot, and moved them forwards.

## Change
- Each contact point goes outwards by 15 times the downward part of the view. A level or upward view moves nothing.

## Why it is safe
- Only the two points for the hands change. Whether a hand rests on the wall is decided before, by the same sweeps.
- It does not move the game.

## Proof
- `me_flight_hands_pass_a_volume_and_find_the_wall`: the hands are 28 units apart level, 43 at 30 degrees down, 54 at 60 degrees down,
  28 at 45 degrees up. Red with the old function, green here.
- The numbers come from the machine code. No recording of the PC shows her hands on a wall with a look down.

## Limits and reuse
- `AgainstWallNormal` differs from the PC, which builds it from the place of the hit. Nothing reads it.
