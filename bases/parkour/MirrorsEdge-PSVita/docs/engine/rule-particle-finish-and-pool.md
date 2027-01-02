---
title: Particle systems must finish at the right tick because script waits for them
kind: rule
scope: engine
status: host-proven
commits: [ae656c2c]
files: [src/core/particle_life.cpp, src/core/particle_life.h, src/core/particle_program.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Effects look like decoration, but gameplay stops if `OnSystemFinished` never comes or comes too early.

## Cause
Script destroys actors, returns components to a pool and starts sounds from this event. The time depends on delays,
loops, bursts and the life of each particle, and for some modules on their position.

## Change
The game thread keeps a clock for each component, separate from the drawing:
- activation follows the three flags `bIsActive`, `bWasDeactivated`, `bWasCompleted`;
- the cook puts each template in a class: time only, life of particles, or position needed (for example a kill height);
- warm-up runs in steps of 0.032 s;
- the finish event is sent once per activation, during the component tick. After the event the engine still resets or
  hides the component, so a restart inside the callback is lost, as in the original;
- the pool takes the last free entry, holds 200 effects, and at the limit takes back the oldest one.

## Why it is safe
Random numbers of this clock have their own seed, so drawing cannot change gameplay. A template that is not understood
is logged, and is an error in tests.

## Proof
Rules read in the recompiled Xbox code of Alice; unit tests `particle_life_*` on retail templates.

## Limits and reuse
Automatic LOD uses level 0, and the "not seen for some time" stop is not applied. The pool limit of 200 is a value of
Alice. Detail: [PARTICLE_LIFE.md](../PARTICLE_LIFE.md).
