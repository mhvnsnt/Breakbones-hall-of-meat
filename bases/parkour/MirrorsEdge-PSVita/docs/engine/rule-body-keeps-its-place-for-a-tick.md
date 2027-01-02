---
title: The body of a policeman keeps its place until its own tick is over
kind: rule
scope: game
status: host-proven
commits: [37a8874a]
files: [src/core/me_parkour.cpp, src/core/me_parkour.h, src/core/animtree.cpp, tests/unit/test_me_sp01_vita.cpp, tools/pc_function_bench/cases_pawn.py]
games: [Mirror's Edge]
---
## Problem
The second policeman of the Plaza ran beside his way on the PC: up to 100 units off at 30 steps a second, 88 at 60, and
he stopped seven ticks late.

## Cause
A clip carries a policeman who starts, stops or turns. The PC turns the step of the clip by a matrix of the mesh. That
matrix is renewed only after the tick of the mesh, so it lags behind when the policeman has turned since. Ours built the
matrix from his yaw of the moment. The step went some hundredths of a unit to the side, and the next contact with another
policeman went the other way.

## Change
- `me_place_body` writes `LocalToWorld` of the body after the tick of the mesh, and nowhere else.
- `UpdateLegToWorldMatrix` (0x012ba830) turns that kept matrix by the yaw of the legs beyond the yaw of the actor.
- Without `bUseLegRotationHack1` the step of the clip (0x00d235c0, branch at 0x00d23916) goes by the kept `LocalToWorld`.

## Why it is safe
- The second branch is for the third person mesh of a `TdBotPawn` only. Her own path keeps its code, and the recording of
  her pull-up still holds.
- One matrix a tick for each actor with a body. The cost on the console is not measured.

## Proof
- Player still at the Plaza, the way of the second policeman against the PC, tick by tick:

| Steps a second | Before, worst | After, worst |
|---|---|---|
| 30 | 100.8 units | 0.7 |
| 60 | 88.3 units | 0.8 |

- `me_flight_plaza_policemen_start_and_stop_as_on_the_pc`: he stops at tick 186 at (6003.36, 63549.17), as in five seeds of
  the PC. It was tick 193, 3.6 units aside.
- Bench case `leg_matrix`, where the pawn has turned since the last tick of his body: the same on 4000 inputs.

## Limits and reuse
- `LocalToWorld` starts at the component. The PC has the turn of the rig (`RotOrigin`) in it, ours leaves it out.
- Policemen who push each other still drift: .02 of a unit grows to 1.6 in 30 ticks in the first play of the lift. A later
  touch can then go the other way, so that test puts the third policeman back on his place before the touch.
- For another game: a component's transform belongs to the end of its own tick. Code that reads it earlier gets the old one.
