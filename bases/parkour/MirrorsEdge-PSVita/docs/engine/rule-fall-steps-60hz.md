---
title: Step the player's fall at 60 Hz when the console draws at 30
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [e5edcd94]
files: [src/core/world.cpp, src/core/me_parkour.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
At the big jump of Flight, Faith fell along the parapet without grabbing it. The owner could not go on.

## Cause
The game looks for a ledge once per tick. Near the parapet she falls at 1,600 units per second: 53 units
between two looks at 30 Hz, 27 at 60 Hz. The hold is only accepted in a short range of heights, so a 30 Hz
tick steps over it. Our result was the same as the PC game stepped at 30 Hz, tick for tick: comparing at 30 Hz
only had hidden the difference with the game people play, which runs at 60.

## Change
`World::tick` splits the tick of the local Mirror's Edge pawn while it falls (`PHYS_Falling`, or the
IntoGrab move): move tick, pawn physics and `TickSpecial` run twice with half the time. Player input,
scripts, state code and timers of actors still run once per frame. `me_fall_step` (`src/core/me_parkour.h`) is
1/60 s in the console application and 0, one step per frame, everywhere else. `ux0:data/MirrorsEdge/fall_frame.flag`
puts the console back to one step, for a comparison with an older build on the same recorded path.

## Why it is safe
The total time is the same, and a frame that is already 60 Hz takes one step. Walking, climbing and all other
pawns do not change. Tests and recordings made at 30 Hz keep
one step per frame, so they still compare like with like.

## Proof
Run-up from the last vault, jump after N frames, PC game with `launch.py --hz`:

| Take-off x | PC 30 Hz | PC 60 Hz | Ours before | Ours now |
|---|---|---|---|---|
| 10050, 10032 | falls | grabs | falls | grabs |
| 10017 | grabs | grabs | grabs | grabs |
| 9997 | falls | grabs (10005) | falls | grabs |
| 9978 to 9939 | falls | falls | falls | falls |
| 9919, 9899 | lands | lands | lands | lands |

The top of the jump is 11,381 on the PC at 60 Hz and with the change, 11,366 at 30 Hz. The hold is at z 10,532
in every case. Test: `me_flight_big_jump_grabs_like_a_60hz_pc`.

## Gain
Gameplay only. Cost: a second fall step per frame while the player is in the air, not measured on the Vita.

## Limits and reuse
The PC game too falls from the take-offs between 9978 and 9928: see `docs/ME_ORIGINAL_BUGS.md`. Other moves that
test a condition once per tick may have the same problem. **Record the PC at 60 Hz, not only at 30, before
calling a move identical.** Another game needs its own test instead of the Mirror's Edge pawn check.
