---
title: Find the references to destroyed actors in the holder list
kind: perf
scope: engine
status: host-proven
commits: [e2dddf34]
files: [src/core/departures.h, src/core/objects.h, src/core/linker.cpp, src/core/linker.h, src/core/vm.cpp, src/core/vm.h, src/core/dead_actors.cpp, src/core/streaming.cpp, src/core/streaming.h, src/core/me_sp01.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
The [collection of destroyed actors](rule-collect-destroyed-actors.md) read every object, right after the
[holder list](perf-departure-holders.md) had made the collection of a level independent of what stays.

## Cause
The list only had the references to what leaves with a level. A policeman is spawned in the persistent level.

## Change
- `kMayDie` marks an actor made by script and all it owns. `can_outlive` is also true for a reference to such an object
  from outside of its actor, so every existing report of a store now covers it. References inside one actor are not
  listed: they go together.
- `World::collect_dead_actors` reads the holders, the running latent moves and the native users. An object is also a
  holder when its archetype is a part of an actor made by script.
- With sliced streaming the levels are cleared one per tick. The pass runs once, after the last one, as the single
  collection of the original.
- The memory is freed by `Linker::reclaim`, about 1 ms per tick, like that of a level.

## Why it is safe
The same actors go at the same time. Without the list, or for an object that got its owner late, the pass reads
everything as before.

## Proof
- Flight route from start to Plaza, `ME_GC=full` against the list: the same number of actors, objects, kept actors and
  cleared references in all 7 passes, and the same route.
- `ME_GC=check` reads everything behind the list, in each pass and every 60 ticks. It finds no missed reference on the
  route, and it did find the two that a test stored without a report.
- `me_flight_destroyed_actors_go_with_the_next_level`, `me_flight_ten_deaths_keep_nothing` and
  `me_flight_three_passes_keep_nothing` in both modes.
- The full suite with `ME_GC=check` has the failures it had before and no missed reference. The three rounds through
  Jacknife (`jacknife_three_loops_release_previous_zones` of the chapters lane) pass with it.

## Gain
| Pass on the Flight route | Host | Vita |
|---|---|---|
| six zone changes with destroyed actors | 4.9 to 15.0 ms, now 0.2 to 2.6 ms | not measured |

## Limits and reuse
The holder list is longer and is read at each departure of a level: 96 to 507 objects on the route instead of 47 to
277. The time of a departure did not change on the host. A part of an actor that gets its owner long after it was made
turns the list off for destroyed actors, and the log says so.
