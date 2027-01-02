---
title: A vault keeps its speed at any frame rate
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [c511f5dc, d196be03]
files: [src/core/me_parkour.cpp, src/core/me_parkour.h, src/core/world.cpp, tools/me_course.cpp]
games: [Mirror's Edge]
---
## Problem
Faith vaults the rail at the end of the planks in the tutorial and drops straight down behind it. At an even 30 Hz it
happens every time, at an even 60 Hz never, and with frames of uneven length by chance.

## Cause
A bug of the original game, number 3 in `docs/ME_ORIGINAL_BUGS.md`. The last leg of the vault lasts 0.3 s, and her
speed brings her to its end in the same time. A frame that leaves a little of that time adds a tick with almost no way
to go. Her speed then points down, and the script gives her the whole old speed in that direction. Our numbers were
those of the PC at 30 Hz, tick for tick. The [60 Hz step of the fall](rule-fall-steps-60hz.md) hides it only while the
frames are exact.

## Change
`World::tick` asks `me_fall_part` how much of a step of her fall to take. During a vault over a rail (`TdMove_VaultOver`,
state 9), while the move brings her to a set place (`bUsePreciseLocation`) and its `Timer` ends inside the step, the step
is cut at that moment and the rest of it follows as a second one. No step is shorter than 20 us, because she would move
less than a float can hold.

`me_vault_keeps_speed` switches it off. It has an effect only with the step of the console (`me_fall_step`).

## Why it is safe
A step without the end of such a timer is the same number as before, to the bit. The time of a frame can change by less
than 20 us, and only in the frame of a cut. Without the step of the console nothing changes, so recordings at 30 Hz still
compare. Policemen take one step per frame as before.

## Proof
MEASURED on the host with the scripted course of the tutorial (`me_course --goal rail`), step of the console. "Lost" is a
forward speed below 300 behind the rail.

| Frames | Lost before | Lost now | Slowest vault now |
|---|---|---|---|
| 30 Hz exact | 0 of 12 | 0 of 40 | 325 |
| 30 Hz, up to 0.5 ms off | 14 of 24 | 0 of 48 | 329 |
| 30 Hz, up to 2 ms off | 11 of 24 | 0 of 48 | 311 |
| 60 Hz, up to 1 ms off | 6 of 16 | 0 of 32 | 304 |

The arc of the last leg points down at its end, and the script turns the speed that way, so about three quarters of the
speed of the leg stay. That speed is about 565 or 465, by the place where the vault began. The PC has the same pair at
60 Hz with uneven frames: 550 becomes 425, and 463 becomes 332 (recorded with
the tape of this rail, twice as many ticks). On the host `sp00_rail_flat_60` gives 428 at an even 60 Hz.

Tests: `me_walking_sp00_a_vault_keeps_its_speed_at_any_frame` runs 15 patterns of frames, and the fault with the switch
off. `me_pc_oracle_sp00_rail_flat` compares the engine without the step of the console with the PC at 30 Hz, fault
included. Red without the cut, with a cut that forgets the 20 us, and
with a cut of any move.

No other move is touched in 107 named cases that ran with the step of the console, with the repair and without it: swings,
ledges, shimmies, barges, beams, slides, deaths by a fall, ladders, big jumps, grabs, wall runs, melee and walking. Their
output is the same, and the only move that was cut is `TdMove_VaultOver`, 14 times.

## Limits and reuse
- Only `TdMove_VaultOver` is cut. Climb, GrabTransfer, Interact, EnterCover, Cutscene, MeleeAirAbove, MeleeVault, SwingJump
  and Disarm also set a place and a timer. Nobody has seen the fault in them, so they keep their whole step.
- With the slower of the two legs she can still fall short of the far roof, in 5 of the 168 runs. The PC has that speed too.
- With the switch off, or without the step of the console, the fault of the PC is back.
