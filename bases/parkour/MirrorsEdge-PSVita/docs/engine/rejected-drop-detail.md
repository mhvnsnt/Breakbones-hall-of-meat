---
title: Particles keep their collisions when the game is slow
kind: rejected
scope: game
status: rejected
commits: [b2e002f4e]
files: [src/core/particle_life.cpp]
games: [Mirror's Edge]
---
## Problem
The PC leaves some small things out when it runs slowly. The Vita runs at 30 pictures a second, so this could have been a saving
that the game itself allows.

## Cause
The rule of the PC (READ). After each tick of the world, 0x00ecd580 gives the real length of the frame to 0x00b38dc0: no average, and
the slow motion of the game does not count. Under `MinDesiredFrameRate` (35) `WorldInfo.bDropDetail` is on for the next tick, and
under 30 `bAggressiveLOD`. The first frame that is fast enough takes them off.

Who asks:
- 0x00f6afc0, a particle module with collision whose own `bDropDetail` is on, which is its default: it asks the world nothing;
- 0x00d5cb08, the flags of an emitter that is drawn: it loses its distortion. We draw no particle with distortion;
- no script asks for either flag, and nothing was found that asks for `bAggressiveLOD`.

## Change
None in the game: both flags stay off, at any speed. The trial switch is on the branch `me/drop-detail`, not merged and not compiled.

## Why it is safe
Nothing changes. No guard, hit or trigger asks for these flags.

## Proof
Read in the machine code of the PC and in the scripts of Engine and TdGame. Nothing was run.

## Gain
Too small. The search for what those rays can hit takes 9.4 k host instructions a tick over Flight and 25.8 k in the Office
fight (MEASURED, [the short list of targets](perf-particle-target-list.md)): 0.1 and 0.27 ms on the Vita (COMPUTED). The tests of the
rays themselves come on top and were not counted.

## Limits and reuse
Rejected because at 30 pictures a second the rule would be on all the time: the shells of the weapons and the chips of a bullet
would fall through the floor, and the shells would no longer ring on it. Another game may lose more by this rule, because its
scripts can ask for the flag: Alice does. Read its scripts first.
