---
title: A policeman turns toward her while he strikes, and prepares his landing
kind: rule
scope: game
status: host-proven
commits: [c51618e6]
files: [src/core/me_parkour.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman struck in the direction he had at the start of the blow: she could step aside. One who fell landed without
bending his legs.

## Cause
The work of these two moves before the physics did not exist in ours. Only the common part ran.

## Change
- `tick_bot_melee` (0x0120acc0): during the blow the body turns toward her at `RotationSpeed`, 360 degrees per second by
  default, then keeps `WantedRotation`. The legs follow after 0.3 s. The PC gives `RotationLimitAngle` / 2, in degrees, to
  a cosine that takes radians (0x011f89e0); kept as it is: he does not turn toward someone behind him.
- `tick_bot_fall` (0x01207800): a line of 500 under his feet; when the ground is less than half a second away the event
  `CloseToGround` is sent, and the script plays the preparation.
- `me_tick_bot_move` gives the common exits of 0x01206df0 to the policemen too, in every physics move but the stop
  (0x011fdfd0 calls only the precise placing).

This changes the game, and it was not played yet.

## Why it is safe
In the three policeman classes of `TdGame` (`TdBotPawn`, `_Tutorial`, `NoPhysics`), the common exits are switched on only
in moves of the player that the class inherits: the dodge jumps, the swing jump, the soft landing... No policeman was seen
to use them. The common exits should therefore change nothing. A policeman without an enemy keeps his direction; the PC would crash.

## Proof
The function of the PC alone against ours (`tools/pc_function_bench` of `me/guard-moves-bench`):
- `melee_turn`: 4,638 inputs, same, bit for bit, 40 of 42 branches. The two others draw `DrawDebug`.
- `falling_bot`: 4,000 inputs, same, bit for bit, 8 of 8 branches, with the ends and the flags of the line.
- Red before: neither function existed.

The switches of the moves were listed by a program on the three classes of `TdGame`.

## Limits and reuse
Bench only: no whole level, no console. The policeman classes of `TdSpContent` (SP01 and later) were not listed.
Cost: a falling policeman casts one line per tick; not measured.
