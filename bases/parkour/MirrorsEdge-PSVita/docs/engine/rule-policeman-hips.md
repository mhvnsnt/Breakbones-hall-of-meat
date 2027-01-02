---
title: The hips of a policeman stay over his legs
kind: rule
scope: game
status: host-proven
commits: [fba1bed6, a7144fd9]
files: [src/core/animtree.cpp, src/core/me_parkour.cpp, src/core/me_sp01.cpp, src/core/me_sp01.h, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
When a policeman starts or stops, his body already looks at the player while his legs still turn. Ours put the hips at the
place they have for the body, so they moved away from the feet.

## Cause
`TdBotPawn.TickSpecial` (0x01233b30) was missing.

## Change
- While a move turns the legs apart from the body, the clip of the full-body slot receives the angle left between both.
  The sampling of that clip (0x00d053d0) turns the place of the hips by it, not their rotation.
- When no move turns the legs, they take the yaw of the body at once.

## Why it is safe
- Only the clips under `Custom_FullBody` of a `TdBotPawn` are concerned.
- One matrix for each policeman who starts or stops. No work for the others.

## Proof
`me_flight_plaza_policemen_hips_follow_their_legs`: over the first squad of the Plaza, the matrix is the angle from the body
to the legs in each tick of a start or a stop, and the legs have the yaw of the body in all the others.

## Limits and reuse
- The place of the hips was not compared with a recording of the PC: no recording holds the bones.
- It is more than a look: `TdBotPawn.Turn` starts a turn on the spot from the angle between the legs and the body, so the yaw
  of the legs also decides when he turns, and so when he fires. An earlier text here said the opposite.
