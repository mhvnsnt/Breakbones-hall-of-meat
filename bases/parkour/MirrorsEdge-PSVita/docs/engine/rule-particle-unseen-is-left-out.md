---
title: A sprite that changes nothing on the screen is not drawn
kind: rule
scope: engine
status: proposed
commits: [30ba17a4d]
files: [src/core/particle_look.h, src/core/particle_visual.h, src/core/particle_visual.cpp]
games: [Mirror's Edge]
---
## Problem
A sprite at the start or the end of its fade costs the same pixels as one that is dense, and shows nothing.

## Cause
The size and the colour of a sprite were not looked at before it was sent.

## Change
`most_of` gives the most that a sprite can change a colour of the screen: its largest opacity times the brighter of what it takes
away and what it adds. Under 2 of 255, or under half a pixel, it is not sent.

## Why it is safe
The number is an upper limit for one sprite. The simulation does not read it.

## Proof
`particle_visual_what_nobody_can_see_is_not_drawn`. Off with `ME_PARTICLE_UNSEEN=1`, on the console with `draw_unseen_particles.flag`.

## Gain
COUNTED on the host: about 0.01 covered screens in a picture, at most 0.02 (chapter 2, Chute2). Small.

## Limits and reuse
Many sprites that each change less than 2 of 255 could be seen together. The two limits are choices.
