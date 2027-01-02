---
title: Can a bot walk to a point: four cases of the original that are missing
kind: rule
scope: engine-in-game-file
status: proposed
commits: []
files: [src/core/me_navigation.cpp, src/core/me_navigation.h]
games: [Mirror's Edge]
---
## Problem
`can_walk_to` answers for a bot if it can walk in a straight line to a point. Read beside the PC program it differs in four
cases. No bot of Flight has met one of them. Other chapters have slopes and bots that crouch and jump.

## Cause
PC addresses: point reachable of the bot 0x012355E0, of the pawn 0x00F38CD0, the walk 0x00F38370, one step 0x00F33350, its
sweep 0x01232D60 with the flags 0x1020DE, the test of the goal 0x00F2E3C0 and 0x012368F0, the peers 0x01247790.

The same on both sides: the first fall by half of the half height plus a step plus 4, a stride of one radius, 100 steps,
the least step of 4.1 and 8.2, the shorter stride after a fall, the radius and the height of the goal.

## Change
None yet. Open, to repair on their own branch, each with a case that fails before:
- **A steep floor behind a step (0x00F33350).** After a blocked step the PC stops when the move down lands on a floor that is too
  steep. Ours tries a deeper drop.
- **No floor behind a step (0x00F33350, 0x00F38370).** The PC counts it as a fall and tries again with the shorter stride. Ours
  says no.
- **Crouch and jump (0x00F38CD0, 0x00F38370).** With `bCanCrouch` the PC walks with the size of a crouched pawn, and with
  `bJumpCapable` it tries a jump after a fall. Ours reads neither flag.
- **A goal on a slope (0x012368F0).** When the goal is between one and two heights away the PC looks at the slope. Ours says that
  the goal is not reached.

## Why it is safe
Nothing has changed.

## Proof
MEASURED, seeds 1 and 2 of Flight: 118 questions, each from the place of the bot, 2.15 lower and 2.15 higher, each with our rules
and with those of the PC as read in the program. 59 are yes and 59 are no, and all six answers agree each time. Both flags were 0
for all these bots.
The bot that asks again and again at 7062, 2732, 12875 gets a right no. `TdAIPawnBlockingVolume_0` of `Escape_Off_Spt` stops him
after 0.17 units.

## Limits and reuse
The rules of the PC were read, and no PC answer was recorded. The expected change in Flight is none: list the answers that change.
