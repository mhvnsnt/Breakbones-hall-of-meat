---
title: The direction of a particle born in a sphere or a cylinder is drawn once, as on the PC
kind: rule
scope: engine
status: host-proven
commits: [eb88cece, c7823bc6]
files: [src/core/particle_cylinder.h, src/core/particle_visual.cpp, src/core/particle_life.cpp, tests/unit/test_particle_visual.cpp, tools/pc_function_bench/cases_particles.py, tools/pc_function_bench/host_particles.cpp]
games: [Mirror's Edge]
---
## Problem
Dust and sparks born in a cylinder filled the circle evenly. On the PC about a fifth of them, 1 - pi/4, are born on its rim.

## Cause
The drawn side threw a direction away and drew again until it was inside the circle. The PC draws once (0x00d6b830) and its
caller (0x00d72370) brings a direction that is too long back to the rim. The PC also takes a random number for an axis
that the module does not use, and it draws the direction before the radius.

## Change
`primitive_direction` holds the PC function. The drawn side and the game side both call it, in the order of the PC.

## Why it is safe
It changes where a drawn particle is born. The game side already drew once and in the same way; there only the order of the
direction and the radius changed, which matters when the radius is random.

## Proof
`particle_direction` runs the PC function beside ours: 4,000 inputs, 24 of 24 branches, the same bits, the seed
of the random numbers included. With the rule before, 2,690 inputs differ.
`particle_visual_cylinder_birth_draws_once` counts how many of 1,000 births are on the rim: right now, red with the drawn side
of before.

## Gain
| | Host | Vita |
| --- | --- | --- |
| Birth in a cylinder with all axes, per particle | 36.5 ns before, 33.0 ns now; in a sphere 26.2 and 26.7 | not measured |

## Limits and reuse
The streams of random numbers are ours, one for each emitter, where the PC has one for the whole program: the rule is the
same, the single particles are not. Not seen in the game. Only the unit tests of the drawn particles were run on this state,
not the whole suite.
