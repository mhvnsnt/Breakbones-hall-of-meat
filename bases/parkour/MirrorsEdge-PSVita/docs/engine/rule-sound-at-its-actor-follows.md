---
title: A sound played at the place of its actor goes with him
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [8ab4fc03]
files: [src/core/natives_audio.cpp, tests/unit/test_me_audio.cpp]
games: [Mirror's Edge]
---
## Problem
A policeman runs at 5 m/s while he speaks. His voice stayed where he had begun his line.

## Cause
Scripts call `PlaySound` with the `Location` of the actor. Here a given place always meant a fixed one.

## Change
A place equal to the one of the actor, or zero, stands for the actor. Any other place stays fixed.

## Why it is safe
- It is the rule of the PC: 0x00EF453A, and `PlayerController.ClientHearSound` in the scripts.
- It is off for the other games of this engine.
- On three routes of Flight the voices of Kismet and of the player keep their tick, cue and energy.

## Proof
- `me_audio_sp01_sound_interrupts_and_moving_sources`: the actor goes 1,200 units away from a sound that carries 500. Heard
  at his place and at zero, not heard one unit beside him. Red without the change.
- Cost on the host: not measurable. Two pairs of runs of the Office route give -27,000 and +52,000 instructions per tick of
  41.9 million, and two runs of the same program differ by as much.

## Limits and reuse
`bStopWhenOwnerDestroyed` is still ignored: a sound plays to its end when its actor is destroyed
([Collect destroyed actors](rule-collect-destroyed-actors.md)).
