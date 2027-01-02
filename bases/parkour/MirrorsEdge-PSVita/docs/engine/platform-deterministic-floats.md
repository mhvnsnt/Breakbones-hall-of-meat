---
title: Make the PC build and the Vita compute the same bits
kind: platform
scope: engine
status: host-proven
commits: [d909ff41]
files: [src/core/detmath.h, src/core/detmath.cpp, CMakeLists.txt, tools/diff_host_vita.py]
games: [Alice, Mirror's Edge]
---
## Problem
A bug seen on the console cannot be studied on the PC if both play a slightly different game.

## Cause
Compilers may join a multiply and an add in one rounding (FMA), and each system has its own `sin` or `atan2`. But the
only difference found in practice was a text: the time step `0.0333333` in a file is 9 units in the last place away
from 1/30.

## Change
- `-ffp-contract=off` for the core on both compilers.
- `src/core/detmath.*` has its own `sin`, `cos`, `atan2`, `pow`, `fmod` and others, in double, rounded once.
- The float mode is set at start: denormals kept, round to nearest.
- The time step is written as a fraction (`dt 1/30`) and evaluated in float.
- Both builds can print the raw bits of the player state on each frame; `diff_host_vita.py` compares them.

## Why it is safe
This makes the two builds equal to **each other**. It does not make them equal to the original game, which used the x87
or Xbox math library.

## Proof
Four routes of 900 frames, all identical between the host and Vita3K (an emulator), then 900 rows on the console
([VITA_BUILD.md](../VITA_BUILD.md)).

## Gain
A cost: host 0.298 -> 0.305 ms per tick (+2.3 %). Vita cost not measured.

## Limits and reuse
Do this at the start of a port: it makes every later optimization testable with a hash.
