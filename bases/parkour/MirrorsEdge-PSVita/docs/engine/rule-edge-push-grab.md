---
title: Let the player grab a ledge just after a push off an edge
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [73287af4]
files: [src/core/movement.cpp, src/core/me_parkour.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
At the big jump of Flight, a take-off slightly before the end of the roof makes Faith touch the parapet with
her feet, slide off it and fall to her death without holding on. The PC game does the same at 30, 60 and 120 fps.
The owner asked for a correction on the Vita.

## Cause
A falling pawn that touches an edge it cannot stand on is pushed off it, and the game starts `EvadeTimer` for
0.2 s. The IntoGrab check refuses every ledge while that timer runs. At that speed, 0.2 s is 300 units of fall.

## Change
In the falling step, the push keeps the value `EvadeTimer` had before it. `me_edge_push_stops_grab`
(`src/core/me_parkour.h`) is true, the PC behaviour, everywhere except in the console application, which
clears it. `ux0:data/MirrorsEdge/edge_evade.flag` brings the PC behaviour back on the console.

## Why it is safe
The disassembly of the 6,438 scripts of TdGame never names `EvadeTimer`, and the grab check is its only native
reader. The timer started by a step on foot is kept. Letting go of a ledge uses `bIllegalLedgeTimer`, not
this one. The push, `bJustTeleported` and the `SlideOffLedge` timer are the same as before.

## Proof
Fifteen take-offs of the big jump, 4 units apart, falling at 60 Hz steps:

| Take-off x | PC behaviour | With the change |
|---|---|---|
| 9978, 9974, 9970, 9966, 9962 | dies | grabs |
| 9958 to 9923 | dies | dies |

The take-off at 9997 grabs and the one at 9919 lands in both cases, and crouch still lets go of the ledge.
Tests: `me_flight_big_jump_grabs_after_the_feet_clip_the_edge`, `me_flight_big_jump_grabs_like_a_60hz_pc` for
the default, `me_parkour_phase3b_forced_floor_rollback_and_retry` for the timer.

## Gain
Gameplay only.

## Limits and reuse
This is a choice against the original game: see `docs/ME_ORIGINAL_BUGS.md`, bug 2. Comparisons with the PC must
keep the default. Not yet played on the Vita. The last take-offs still die by the reach and ledge scan rules of the PC
game, which are not changed.
