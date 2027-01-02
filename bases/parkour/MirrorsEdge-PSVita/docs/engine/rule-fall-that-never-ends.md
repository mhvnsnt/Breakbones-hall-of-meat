---
title: The player slides down after half a second when a wall refuses every tick of a fall
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [28a02008c]
files: [src/core/movement.cpp, src/core/movement.h, src/vita/me_main.cpp, tools/me_auto_player.cpp, tools/me_tutorial_run.cpp]
games: [Mirror's Edge]
---
## Problem
In the first play of chapter 2 on the console, Faith jumped off a wall after ChaseJK, took hold of an edge in the inside
corner of two roof pieces and stayed there in the air, in move 14 (`TdMove_IntoGrab`), until the play was stopped 302
frames later. Only the attack button frees her.

## Cause
Two rules meet, and by reading the program of the PC has both.

1. The hands look for the edge along the view (012063F0). When the view is turned from the wall, the place
   for her body can lie inside a wall beside her. `UTdMove` (011FCE10, mode 4) steers her there with all her speed, and
   the move ends only when she arrives, falls below the edge or finds something under her.
2. A fall that touches a wall slides along it (00F00A10). The slide has a push off the wall of 1% of the step. It is made
   only when it still goes the way of the step (012C1D4E). At rest the fall of one tick is 0.9 and the step into the wall
   13.2: the push counts for 1.76 and the fall for 0.89, so there is no slide. The speed is then the distance made, zero
   (012C2557), and the next tick starts from rest again.

## Change
For the player only. `PawnMovementInfo::held_in_fall` adds the time in which a fall left her at exactly the same place.
From half a second on, a slide that the test refuses is made once more without the push, so the part of the step down the
wall stays. Her speed grows, she passes the edge and the exits of the move do the rest. The count starts again when a fall
moves her by itself or when she stood on the ground.

`fall_holds` is true, the rule of the PC, in the engine and in every comparison. The console application and the two route
players clear it. `ux0:data/MirrorsEdge/fall_holds.flag`, or `ME_FALL_HOLDS=1` for `me_auto_player`, brings the PC rule back.
A route that is compared with the PC (`ME_ROUTE_PC_STICK=1`) always has the PC rule.
Boot log: `ME fall_holds=0`.

## Why it is safe
A fall in which any tick of the last half second moved her takes the old way through the function, to the last bit. No other
pawn is touched. The slide itself is the one of the PC with the push at zero, and the sweep still stops it. No place, map or
actor is named. The cost is three comparisons for each tick of a fall.

## Proof
`me_grab_in_a_corner_ends`, chapter 2 at ChaseJK, two starts at the corner of the console:

| | Longest time at one place | In IntoGrab | Ground |
|---|---|---|---|
| Rule of the PC | 90 of 90 ticks | 90 | never |
| Ours | 15 ticks | 21 | tick 28 and 29 |

The place she wants is (1895.113, 8838.775, 3076.200), 15 units inside the roof piece, at 397 units a second. The console stood at (1895.509, 8854.183, 3108.564), the host at (1895.473, 8854.183, 3107.957). With the new line taken
out, the case fails 4 checks (also on g20 61581175, where 91 cases of falls, grabs, vaults and walls pass beside it). `me_grab_a_fall_that_moves_is_the_one_of_the_pc` compares 81 falls beside the same corner
with and without the rule: the same places to the last bit. Of 2,700 starts, 3 hung before.

`me_grab_in_a_corner_goes_as_on_the_pc`, against starts recorded on the PC at 30 Hz: three starts agree to the last digit in place, speed down and move
at ticks 0, 1 and 2 or 59, one of them the hang. 20 more, by place, view and stick, end as on the PC: grab, vault, fall or hang.

`tools/routes/jacknife-corner.route` plays chapter 2 from the corner (`ME_ROUTE_FLY` in its head). With the rule of the PC she stands there for
179 ticks and the play stops. With ours she is free after 14 ticks at one place and plays to the end of the chapter, 8,295 ticks. Seeds 1, 2, 3, 4 and 6 give the same play.

## Limits and reuse
Owner's choice against the original, 25 Dec 2026, see `docs/ME_ORIGINAL_BUGS.md`, bug 4. The PC hangs there too (recorded). Not played by a person yet.
One start differs: from (1765.607, 8854.838, 3044.861) with the view at -12000 the PC hangs and ours lets go after 4 ticks and falls. The cause is not known. She still hangs for half a second. A place where both the slide and the way
down are blocked holds her as before. Other corners where she stops in the air in another move (`SP03_Plaza_04`) can have
the same cause and were not tried.
