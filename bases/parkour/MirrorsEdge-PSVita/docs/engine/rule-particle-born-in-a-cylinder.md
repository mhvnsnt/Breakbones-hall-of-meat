---
title: A particle born in a cylinder keeps no speed along its axis, in every space
kind: rule
scope: engine
status: host-proven
commits: [e0c20d45]
files: [src/core/particle_cylinder.h, src/core/particle_visual.cpp, src/core/particle_life.cpp, src/core/particle_program.cpp, tools/pc_function_bench/cases_particles.py, tools/pc_function_bench/host_particles.cpp]
games: [Mirror's Edge]
---
## Problem
The dust of a landing flew up or down as well as outwards.

## Cause
An emitter in world space kept the speed along the axis of the cylinder. Only one in local space lost it. The game side
gave such a particle no speed at all.

## Change
`cylinder_offset` and `cylinder_speed` hold the birth of the PC (0x00d72370), and both particle runtimes use them. The axis
is taken away after the offset has been turned to the world. The rest follows the PC too: the exact test of the cap, and
the place kept inside the cylinder.

## Why it is safe
It changes where particles are drawn and how they move. Nothing in the game reads them.

## Proof
`particle_cylinder` runs the PC function beside ours, 4,000 inputs: the three axes, both spaces, surface only or not, with
and without speed. The same bits.

## Limits and reuse
Not drawn before the branch that draws particles. The directions are drawn by our own random numbers, and the draws are
not in the order of the PC. The PC function that draws a direction is an answer of the case.
