---
title: Bake a wall screen as it is at the time 0
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [aea57a31]
files: [tools/me_diffuse_material.h]
games: [Mirror's Edge]
---
## Problem
Every TV, lift and lobby screen was plain grey. The PC shows a picture there.

## Cause
The material of these screens shows four pictures in turn. It picks them by the sign of a Sine and a Cosine of the time, and the cook knew
neither node nor the time: `unsupported MaterialExpressionCosine`, then no picture at all.

## Change
A graph with a Cosine is baked at the time 0. Time, Sine and Cosine then are plain numbers, a full turn being `Period` long. The result is
one of the four pictures, never a mix.

## Why it is safe
Only a graph with a Cosine takes this path. In chapters 0 to 9 those are 20 materials, all of them screens. A lamp that blinks by a Sine alone
stays refused, and so does a wave that runs over the surface.

## Proof
Test `me_material_graph_screen_is_baked_at_the_time_zero`. Flight zones E0 and E2 cooked before and after: 5 screens changed, every other
material is the same line for line. The screen behind the desk of the Office shows the same photo as the capture of the PC.

## Limits and reuse
Not seen on a console yet. The other pictures of the turn come from `rule-films-on-surfaces.md`. The memory is 5 to 11 KB for each
screen. The Fresnel term takes its middle value, as everywhere in the cook, so a screen seen straight on is a little dimmer than on the PC.
