---
title: Placed emitters that nobody sees go on ticking
kind: rejected
scope: engine
status: rejected
commits: []
files: [src/core/particle_life.cpp]
games: [Mirror's Edge]
---
## Problem
The PC stops the tick of a placed emitter that was not drawn for one second, and goes on from there when it is seen again
(UParticleSystemComponent::Tick, 0x00d5cb90, SecondsBeforeInactive). Ours ticks it always.

## Cause
The rule was never written.

## Change
None. The gain is too small for a rule that needs to know what the culling saw.

## Why it is safe
Nothing changes. An emitter that goes on shows the same picture later in its loop.

## Proof
Host, thread time, mean of 100 ticks. Office (`Office_AfterCS`): 36 placed emitters, 10 to 11 us a tick. Station (`Avenue`):
43 of them, 13 to 14 us.

## Gain
At most those numbers: they are what all placed emitters cost, seen or not.

## Limits and reuse
Measure again when a branch draws particles, or in a game with more of them. The seconds come from the component or its
template, the larger. Spawned emitters and the pool have 0 and always run. "Seen" has to come from the culling.
