---
title: An effect that nobody can see is not simulated, and catches up when it is seen
kind: rule
scope: engine
status: proposed
commits: [ff1ea1b39, a365605f2, 8e361e76b]
files: [src/core/particle_visual.cpp, src/core/particle_visual.h]
games: [Mirror's Edge]
---
## Problem
A level of Mirror's Edge has hundreds of effects that run from its start. Each one cost its steps, also behind the player.

## Cause
The picture side of the particles stepped every effect that the scripts had switched on.

## Change
With the view of the frame (`look_from`), an effect whose room does not touch the view adds up the time that it missed. The room is
what its particles have reached so far, at least 1,000 units around its origin. When it can be seen again, it goes through the
missed time in at most 12 steps of at least a quarter of a second, and starts one longest life before now if it missed more.

An effect whose actor (`bHidden`), component (`HiddenGame`) or level is hidden is out of sight too, wherever the view goes: the PC
does not draw it. A step of the catching up looks for `KillHeight` and `KillBox` where the step ends. Whole turns of an emitter that
were missed are counted at once. `RewindEmitterInstances` sets the clocks of the picture back too.

## Why it is safe
Only the picture is late. The clock side, which scripts can ask, runs on every tick as before. Without a view, as in the other
game, every effect steps.

## Proof
`particle_out_of_sight_costs_no_step_and_comes_back_full`: after 100 ticks behind the view a fountain has no particle and no step.
One tick after the view turns, it has as many as one that was always seen, from the lowest to the highest, each at its place within
0.01 units. An effect that ends while nobody looks has ended.

`particle_visual_a_hidden_effect_comes_back_full`: the same with an effect that was hidden for ten seconds.

## Limits and reuse
A particle that comes back was not stepped at the rate of the frame: drag and collisions differ a little from the PC, random draws
too. No effect of the scripts depends on them.
The PC drops an effect whole when a box of `BoundingBoxSideLength` around its origin (100 in the class, 0x012cb0e0) leaves the view. We
keep drawing what is in the picture, so smoke whose origin has just left it stays. The box of the PC would be the cheaper rule.
