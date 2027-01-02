---
title: The breath of a clip goes in and out by its own flag
kind: rule
scope: game
status: host-proven
commits: [8a2db2b2]
files: [src/core/audio_runtime.cpp, tests/unit/test_me_audio.cpp]
games: [Mirror's Edge]
---
## Problem
A clip with breaths takes one cue of a pair, in or out. The pair was turned by `bAlternateSound`, the flag of the slide effects.

## Cause
The word at 0x41c of the pawn holds both flags side by side: `bAlternateSound` is 0x40000, `bCharacterInhaling` 0x80000. The PC
(0x012b5e30) reads and turns the second.

## Change
`audio_anim_notify` reads and turns `bCharacterInhaling`.

## Why it is safe
No script reads or writes `bCharacterInhaling`. The scripts of the slide keep `bAlternateSound` for themselves. No cost.

## Proof
Case `breath` of the PC function bench, 4000 inputs: 977 differ before, none after. In the PC recordings only 0x80000 turns.

## Limits and reuse
After a slide, one breath could be in where the PC breathes out. The bench compares the flag, the unit test the cue.
