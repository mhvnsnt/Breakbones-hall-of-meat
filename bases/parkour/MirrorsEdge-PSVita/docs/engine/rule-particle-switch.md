---
title: The particles have three steps, none, all with smoke that thins out as it grows on the screen, all
kind: rule
scope: engine
status: proposed
commits: [30ba17a4d, 4e576f479]
files: [src/core/particle_visual.h, src/core/particle_visual.cpp, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
The large sprites of soft smoke fill the screen several times over. COUNTED on the host in chapter 1: 5.15 covered screens at the
95th percent of the pictures in Chase. All the other particles are small.

## Cause
The cost follows the pixels, and a cloud near the eye has many sprites that each fill the screen.

## Change
`particles.flag` on the card holds a number:

| Value | What is drawn |
|---|---|
| no file, or 0 | nothing, no picture is loaded and no step is made |
| 1 | a sprite that covers what is behind it thins out from an eighth of the height of the picture on and is gone at a quarter |
| 2, or an empty file | everything |
| 3 | everything, and no smoke at half its size: only to compare the cost (rule-particle-half-smoke.md) |

Added light (sparks, flashes), sprites with a fixed axis and meshes are never thinned. `ME_PARTICLE_COVER_LIMIT` sets the share on the host.

## Why it is safe
The rule reads the size on the screen, never the name of an effect. A sprite that is left out is still simulated, so it comes back
where it belongs. The clock side of an effect does not read the pictures.

## Proof
`particle_visual_large_smoke_thins_out_and_light_stays`.

## Gain
COUNTED on the host in covered screens in chapter 1. Mean, 95th percent, highest, pictures above 2:

| Part | value 2, before the half-size smoke | value 1 |
|---|---|---|
| Chase | 1.05, 6.10, 13.11, 17.2 % | 0.16, 0.46, 6.06, 2.4 % |
| Avenue | 0.21, 2.05, 6.08, 5.1 % | highest 3.41 |

With value 1 the 95th percent of every part but the elevator (2.0) is at most 0.46.

## Limits and reuse
The quarter is a choice, taken from the count. Not measured on the console yet: the default stays 0 until then.
