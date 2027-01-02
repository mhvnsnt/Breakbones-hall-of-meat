---
title: A sprite whose module names a part without a size shows one texel, so it is not drawn
kind: rule
scope: engine
status: proposed
commits: [973f4f695, cd16c8c1a]
files: [src/core/particle_program.cpp, src/core/particle_program.h, src/core/particle_visual.cpp]
games: [Mirror's Edge]
---
## Problem
The glowing pieces of an exploding barrel, and the smoke of an exploding gas can, would show the first of sixteen parts of their
picture. The PC shows next to nothing there. Chapters 4, 6, 7 and 9 have them.

## Cause
`ParticleModuleSubUVDirect` was not named in our code. An emitter with pieces and without another module showed piece 0.

## Change
- The PC (0x00d77040) reads `SubUVPosition` and `SubUVSize` over the life of the particle when the emitter has pieces, and
  sets `bDirectUV`. The corners are then position / pieces and (position + size) / pieces (0x00d8b8bb, 0x00d8ba84, 0x00d8bc64).
- All ten modules of the game leave both at the value of the class, which is zero. The four corners then read the same texel, the
  first one of the picture. Its opacity is 0 for the gas can and 9 of 255 for the barrel.
- We do not draw such a sprite.

## Why it is safe
It needs both: the module with a size of zero, and an emitter with pieces. The particles live on, for the emitters that ask for them.

## Proof
- The ten modules and the two textures were read with a program from the packages of the player.
- `particle_visual_a_part_without_size_is_not_drawn`.

## Limits and reuse
A part with a size is not supported and shows piece 0. The game has none.
