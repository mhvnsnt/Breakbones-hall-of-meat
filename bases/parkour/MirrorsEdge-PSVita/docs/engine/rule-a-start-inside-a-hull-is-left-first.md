---
title: A player whose move begins inside a hull is put out of it first
kind: rule
scope: game
status: host-proven
commits: [acf998c7, 70d7fa34]
files: [src/core/movement.cpp, src/core/movement.h, tests/unit/test_me_walking_collision.cpp]
games: [Mirror's Edge]
---
## Problem
A box that begins inside a hull meets it at time 0, whatever the direction, unless it leaves by the nearer side. A door leaf
that reaches a little into the player would hold her for good.

## Cause
`MoveActor` has a way out that we did not have. When the first trace began inside, and the actor is the player, it calls
`FarMoveActor` one unit off (0x00c12494 to 0x00c12545). The direction is the normal of the contact, which points against the
move, plus 2 up. A move of no length asks nobody (0x00c1230b).

## Change
`TdPhysics::move` does both. If she does not fit one unit off, she stays and the move goes on from the old place.
Off switch: `ME_NO_HULL_PUSH=1` on the host, `no_hull_push.flag` on the console.

## Why it is safe
Only a sweep of the player that begins inside a hull or a brush comes here. Policemen and all other actors are as before.

## Proof
`me_walking_sp00_a_box_that_begins_in_a_hull_comes_out`: a door leaf of the prologue reaches .3 into her box and she walks at
it for 12 ticks. MEASURED: with the rule she is inside in 0 of the 12, and stands .6 back. Without it, 12 of 12.
The addresses are read from the program. There is no recording of the PC for this place.

## Limits and reuse
She fits only if the whole box, 30 wide, is free there. Deep in a hull one unit is not enough and she stays.
