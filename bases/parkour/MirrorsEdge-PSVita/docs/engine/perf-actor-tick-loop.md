---
title: Leave early in the actor tick loop
kind: perf
scope: engine
status: host-proven
commits: [c614decf, 82e4208e, 1e713fa7, ced19e01]
files: [src/core/world.cpp, src/core/world.h, src/core/vm.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
The world tick called script `Tick`, state code and timers on every actor. On the Alice L1 route, 900 ticks,
399,099 of these calls (443 per tick) ran an empty function (c614decf).

## Cause
`Engine.Actor.Tick` is a script event whose cooked body is `return;`. Most placed actors never override it.
Static actors and actors of hidden streaming levels were also visited to the end.

## Change
`World::tick` goes through a snapshot of the actor list and leaves as soon as possible, in this order:
1. dead actor, `bStatic`, level not visible yet, `bTickIsDisabled`: skip. These filters are also the
   original rule, see [the actor tick rule](rule-actor-tick-filters-and-order.md);
2. `Vm::tick_target` returns the `Tick` of (class, state), and says if its body is exactly the empty one:
   one float parameter, bytes `04 0B 53`;
3. if it is empty, and the actor has no native role, no state, no timer and `LifeSpan` 0: skip the rest.

Native roles (pawn, camera, projectile...) are a bit mask per class in `tick_class_bindings_`, instead of
one ancestry test per role and per actor.

## Why it is safe
Flags, timers and `LifeSpan` are read again on each tick, because a script can change them at any moment.
Only the class roles and the `Tick` function are cached, by class and state. The empty test compares the
whole signature and body, not the name. The snapshot is needed: scripts spawn and destroy during the loop.

## Proof
c614decf: 900 raw bit rows and the 9,385-row `amr_run` CSV identical, native calls unchanged at 469,571, 264
unit cases pass. 1e713fa7: unit test on a disabled actor whose state code, latent action and timer all stop.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Alice L1, 900 ticks | 399,099 fewer script calls; time not isolated | not measured in isolation |
| Mirror's Edge | not measured in isolation | not measured in isolation |

## Limits and reuse
Check the bytes of the empty `Tick` in the new game's `Engine` package. The loop still visits every actor
once per tick; the 2026-12-22 review estimates 0.6 to 1.5 ms per frame there on the Vita (inferred, not
measured, `perf-review-2026-12-22.md`). Detail: [TICK_COST.md](../TICK_COST.md).
