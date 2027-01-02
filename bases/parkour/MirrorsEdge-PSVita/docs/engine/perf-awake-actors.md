---
title: Tick only the actors that have work, wake the others from the store
kind: perf
scope: engine-in-game-file
status: vita-measured
commits: [5051a901, 95c7da72, 338e4d50]
files: [src/core/world.cpp, src/core/world.h, src/core/vm.cpp, src/core/vm_decoded.cpp, src/core/linker.cpp, src/core/objects.h, tests/unit/watched_fields.h]
games: [Mirror's Edge]
---
## Problem

About 540 actors of a level are not static. Each tick asked every one of them if it had work. In the Office fight 506 of them had none: an empty `Tick` event, no state code, no timer, no `LifeSpan`.

## Cause

The question reads five places far apart: the header, the properties, the class, the state frame and the `Tick` function. That was 4,804 distinct cache lines per tick for the world phase, and the console waits 290 ns for a line that is in no cache.

## Change

An actor found without work goes to sleep: its bit in `tick_awake_` is cleared and `kAsleep` is set in its header. The walk goes over the bits, in the order of the list.

Every store that can give it work wakes it:

| Work | Where it wakes |
| --- | --- |
| `LifeSpan` | script assignment, `out` parameter, native that takes a reference, `set_float`, a float track of Matinee |
| a timer | `World::set_timer`, the only place that adds a row |
| state code | `Vm::state_of`, which every caller needs to give an actor code to run |

All of them call `World::wake`.

The linker marks the fields the tick relies on, `LifeSpan`, `bStatic` and `bTickIsDisabled` (`Property::watched`). [The animation nodes](perf-idle-anim-nodes.md) add `bSkipTickWhenZeroWeight`. [The touch gates](perf-touch-gates-counted.md) add `bCollideActors`, `bWorldGeometry` and `CollisionComponent` of the actors. A script that lends a marked field as an `out` parameter reports through `Vm::lent`. A script store reports through `Vm::wrote`, a store of the engine through `World::stored`. Both end in `World::field_stored`. The decoder gives a marked field none of its short stores, so those stores carry no test.

An actor that joins or leaves the list changes the list at its place. It no longer builds the list again.

A read of the state (`IsInState`, `GetStateName`) no longer creates a state frame.

`awake_slow.flag` (`ME_AWAKE_SLOW` on the host) turns it off.

## Why it is safe

The order does not change: the bits follow the list, and the list follows `World::actors()`. An actor woken by one that ticks before it still ticks in the same tick, and one woken by a later actor ticks in the next, as the full walk did.

A checkpoint puts the fields back without a store that anyone sees, so it wakes all the actors. So do a level that arrives or leaves and a store into `bStatic`.

The controller of the player, projectiles and all classes with native work never sleep.

## Proof

`ME_CHECK_AWAKE=1` asks the full question of every sleeping actor at its place in each tick.

| Route | Seed | Asleep | Visited | Woken | With work while asleep |
| --- | --- | --- | --- | --- | --- |
| Flight | 1 | 9,141,546 | 635,626 | 830 | 0 |
| Flight | 2 | 9,108,072 | 634,570 | 825 | 0 |
| Flight | 3 | 9,079,374 | 632,363 | 849 | 0 |
| Deaths | 1 | 5,119,331 | 322,249 | 208 | 0 |

The place, rotation and speed of every actor are the same on every tick with the switch on and off (`route_cost.py same`), and so is the hash of each tick: Flight seeds 1 to 3 and the death route.

The unit case `world_sleeping_actor_wakes_with_every_store` compares the two walks. One actor gives work to an earlier and to a later one, and one actor destroys a sleeping and a waking one that still have to come. It fails without the wake in the script assignment, in `set_timer`, in `set_float` or in `state_of`.

The case `watched_fields_hear_every_store` writes the marked fields in every form, with the original and the decoded scripts: a constant, a computed value, through a context, `*=`, `+=` and `-=`, a flag, an `out` parameter of a native and of a script, `set_float` of a literal and of another name, `set_bool`, and the flags of a route search. `watched_fields_of_the_game_hear_every_store` does the same with the packages of the game, whose operands have four bytes. `matinee_property_track_reports_a_watched_field` covers a track. Thirteen mutations, one for each place that reports or that keeps a marked field out of a short store, make them fail at the form they break.

A marked field is a scalar or a reference that a class declares, and the case checks that. So no store reaches it as a part of a struct, as an element of an array or in the copy of a struct.

## Gain

Host: MEASURED, Flight seed 1. The cache model covers frames 7,900 to 9,100 (Office fight), average per tick.

| World phase | Before | After |
| --- | --- | --- |
| Distinct cache lines | 4,804 | 723 |
| Accesses | 94,953 | 7,875 |

Instructions of the tick, two pairs of runs: Office fight median -301 and -307 k, whole route median -260 and -261 k. Two identical runs differ by 2 to 5 k in the median. The mean of the fight moves by up to 41 k between identical runs, so read the median.

Vita: MEASURED, trial 9b, 23 December, 2,700 ticks from the checkpoint `Office_AfterCS`, three launches with `awake_slow.flag` and three without. The spread is the largest difference between launches of the same arm.

| Figure | Before | After | Change | Spread |
| --- | --- | --- | --- | --- |
| World phase, own time, median | 1.96 ms | 0.33 ms | -1.63 ms | 0.01 ms |
| Tick, median | | | -1.63 ms | 0.09 ms |
| Tick, p90 | 32.70 ms | 30.69 ms | -2.01 ms | 0.21 ms |
| Time between pictures, p90 | 36.79 ms | 35.77 ms | -1.02 ms | 0.18 ms |
| Late pictures, over 34.5 ms | 13.9 to 14.4 % | 11.6 to 11.9 % | | |
| Time under 20 FPS | 5.1 % | 4.6 to 4.7 % | | |

Computed before the trial: 1.2 to 1.3 ms.

## Limits and reuse

Only with the filtered tick list, so only in Mirror's Edge. Native code that adds a row to `Timers` itself must call `World::wake`.

**A new form of store has to call `Vm::wrote` or `World::stored`, and has to be added to `tests/unit/watched_fields.h`.** This happened once already: the decoded scripts and the literal slots were written in other branches, stored `LifeSpan` on their own, and would have left actors asleep for good.
