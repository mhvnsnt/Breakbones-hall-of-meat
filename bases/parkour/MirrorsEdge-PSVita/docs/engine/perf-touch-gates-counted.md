---
title: Look at the touch gates again only after a store into one of them
kind: perf
scope: engine
status: host-proven
commits: [3fe88d0b, 80be73be]
files: [src/core/actor_collision.h, src/core/actor_collision.cpp, src/core/linker.cpp, src/core/world.h, src/core/world.cpp, src/vita/me_main.cpp, tests/unit/watched_fields.h, tests/unit/test_player.cpp, tests/unit/test_matinee.cpp]
games: [Mirror's Edge]
---
## Problem
The first touch check of each tick read one flag of about 4,000 actors that nothing can touch. That was 59,000 to 63,000
instructions per tick in the Office, on the Avenue and in the Plaza. The flags are scattered in memory.

## Cause
An actor is out of every touch when bCollideActors is off or bWorldGeometry is on. A script can change both without a
word to the touch check, so it looked at all of them.

## Change
The linker marks bCollideActors, bWorldGeometry and CollisionComponent of Engine.Actor
([marked fields](perf-awake-actors.md)). Each store into one of them ends in World::field_stored, which counts it.
The touch check scans the gates again only when the count or the list of actors has moved, or after a callback.
The [actor lists of the traces](perf-motion-candidates.md) use the same count.
ME_TOUCH_GATES_SLOW on the host or touch_gates_slow.flag selects the old scan and the old counter.

## Why it is safe
A script store, a flag or object given as an out parameter, World::set_bool, World::set_object and a Matinee track all report. A
checkpoint puts fields back unseen, so it counts as a store. A level or a spawn changes the list of actors, which brings a scan.
A function that borrows a flag reports it before it stores. So a scan made before the script ends is not kept once a
function has borrowed one. Without that rule for borrowed fields only, no list held while a script ran, and some ticks got dearer (80be73be).
The place and the size of an actor that can be touched are still read live at each check.
The three fields had no short store before, so the scripts lose nothing.

## Proof
Every actor is the same as in the program without this branch: 18,720, 18,716 and 18,712 ticks from Start to Plaza, seeds 1
to 3, and two routes with deaths. ME_CHECK_TOUCH_GATES repeats each scan and each list in full: 218,744 touch checks and
745,849 lists on these five routes, 0 differences.
Nineteen mutations, one for each place that reports, marks or invalidates, each made a test fail.

## Gain
Writes, MEASURED on seed 2: 0.016 per tick in the Office, 0.008 over the whole route. Scans on seed 1: 1,169 for 57,062 touch checks.

Host, MEASURED on me/trial-12, collision per tick in million instructions, mean of seeds 1 to 3, this step together with
the [arrivals](perf-touch-index-arrival.md) and the [departures](perf-touch-index-departure.md):

| | Median | p95 | Mean |
|---|---|---|---|
| Office | 0.990 to 0.914 | 2.153 to 2.041 | 1.089 to 1.010 |
| Avenue | 0.830 to 0.772 | 1.585 to 1.524 | 0.858 to 0.801 |
| Tunnels | 0.472 to 0.419 | 1.085 to 1.029 | 0.535 to 0.479 |
| Plaza | 0.513 to 0.455 | 0.990 to 0.936 | 0.563 to 0.503 |

With the arrivals and departures off the Office mean of seed 1 is 1.084, with them 1.078, so nearly all of it is this step.
Two identical runs gave 1.078 and 1.077. The mean of a zone has moved by up to 0.04 between identical runs.
COMPUTED at 5.4 ms per million: 0.4 ms per Office tick.

Vita: not measured.

## Limits and reuse
Only for the profile of Mirror's Edge. **A new native that writes one of the three fields directly in memory must call
World::stored.** The old counter of the traces stays for the switch. It can go after the console trial.
