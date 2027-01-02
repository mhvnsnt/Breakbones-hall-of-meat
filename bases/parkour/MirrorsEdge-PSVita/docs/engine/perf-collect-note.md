---
title: Collect destroyed actors from a note, not from a search
kind: perf
scope: engine
status: vita-measured
commits: [057a8b6d, 1c9c9641]
files: [src/core/dead_actors.cpp, src/core/world.cpp, src/core/world.h, src/core/vm.h, src/vita/me_main.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
The [collection of destroyed actors](rule-collect-destroyed-actors.md) runs after each level that leaves. On the Vita it
took 27.4 ms after the policemen of `Escape_Off_Spt`.

## Cause
- Each pass read all objects made by script, 530 to 4,070 on the Flight route. In 25 of 41 passes nobody had died.
- It sorted the parts of each actor in a table, and then copied the set of what goes. Both only serve an actor that
  something still holds.

## Change
- `World::destroy` notes the actors made by script that it ends. A pass without a note returns at once.
- The table and the copy are made only when an actor is held. A held one stays in the note.
- A level that leaves takes its actors out of the note.

## Why it is safe
`destroy` is the only way for an actor made by script to end before its level does. The release of a level also sets
`bDeleteMe`, but only on what goes with that level, before this pass.

## Proof
- `me_flight_sounds_of_a_collected_actor_end_as_on_the_pc`: a second pass reads nothing. With `ME_COLLECT_SLOW=1` it reads
  everything and the case fails.
- `ME_CHECK_DESTROY=1` compares the note with a full search at each pass and stops at the first difference. None on
  seeds 1 to 3 of Flight and of a route with deaths, and in the `keep_nothing` cases.
- Flight with fixed arrivals: the same state on seeds 1 to 3, with and without the switch.

## Gain
| Pass on the Flight route | Host | Vita |
| --- | --- | --- |
| After `Escape_Off_Spt`, 103 actors | 1181 to 1220 -> 392 to 418 us | 27.4 ms before, about 9 computed, not measured |
| After `Escape_St1_Spt`, 69 actors | 792 to 810 -> 361 to 399 us | not measured |
| 25 passes in which nobody had died | 885 to 889 -> 0 us | not measured |

Same binary on the host, new and old arm at the same time, two rounds. Both arms of `rule-collect-destroyed-actors` are
in it: about 670 us of the first line come from the seven policemen that a sound no longer holds.

### Vita, trial 12
MEASURED, trial 12, run 2, 24 December, 2,700 ticks from the checkpoint `Office_AfterCS`, three launches with `collect_slow.flag`, `events_slow.flag` and `leave_slow.flag` and
three without. The spread is the largest difference between launches of the same arm. A change under twice the spread is
"not proven". The three changes were measured together: this one, [the events](perf-destroy-events.md) and [the lists](perf-destroy-lists.md).

| Figure | Before | Change | Spread |
| --- | --- | --- | --- |
| Frames 1700 to 1715, tick, total | 428 ms | -38 ms | 3 ms |
| The same frames, time on screen, total | 600 ms | -48 ms | 0.5 ms |
| Frames 2555 to 2570, tick, total | 354 ms | -31 ms | 1 ms |
| The same frames, time on screen, total | 534 ms | 0 ms | 0.4 ms |
| Frames 960 to 975, tick, total | 371 ms | -8 ms | 2 ms |
| Whole window, tick, median and p90 | 19.34 and 30.18 ms | not proven | 0.08 and 0.14 ms |
| Worst second | 22.2 to 22.3 FPS | 23.5 to 23.6 FPS | 0.1 FPS |

## Limits and reuse
`collect_slow.flag` on the Vita and `ME_COLLECT_SLOW` on the host search and copy as before.
