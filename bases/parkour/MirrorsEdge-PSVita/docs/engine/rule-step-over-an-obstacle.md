---
title: What a pawn does at an obstacle in her walk
kind: rule
scope: game
status: host-proven
commits: [8e85ff33]
files: [src/core/movement.cpp, tools/pc_function_bench/cases_walk.py, tools/pc_function_bench/host_movement.cpp]
games: [Mirror's Edge]
---
## Problem
A pawn who walks against something tries to step on it, to pass beside it, or to slide along it. With the same obstacles
in the same order, ours ended somewhere else on 1,605 of 5,022 inputs.

## Cause
`ATdPawn::stepUp` (0x012b7860) differs from ours in these points.

- After the slide along a wall ours stopped at a level floor. The PC tests the time of the contact at that place, not its
  slope. It takes the floor for a second wall and goes on.
- Between two walls ours used a flattened second wall, did not turn the slide when it went the wrong way, and gave up the
  move instead. The PC has one function for this, `AActor::TwoWallAdjust` (0x00ef9aa0). Our falling pawns had it already.
- The way beside an obstacle (0x012b0ec0) tries a second time from a lower place. When the way down is blocked at once, the
  PC goes on with the contact of that way down. Ours kept the first contact.
- The PC compares the slide with what was left of the step, ours with the direction of the whole step.

## Change
The three functions follow the PC, with its order of the sums. The falling pawns share `two_walls`. A slide at a right
angle to the wanted direction now gives no move there either, as on the PC.

This changes the game: where Faith and the guards end after they touch two walls, or a wall and a ramp, in one step.

## Why it is safe
A step without an obstacle does not come here. A step with one obstacle asks the same questions as before.

## Proof
The bench case `step_up` runs the PC function with 5,022 rows of walls. The world answers by the number of the question, so
both programs must ask the same things in the same order. All moves, contacts and the end are the same bit for bit. The code
before this change is red in it.

## Limits and reuse
The way of a pawn who no longer walks came with [the walk of a tick](rule-walk-of-a-tick.md).
