---
title: Ask only the events that hear the end of an actor
kind: perf
scope: engine
status: vita-measured
commits: [81f00244]
files: [src/core/kismet.cpp, src/core/kismet.h, src/core/world.cpp, src/core/world.h, src/vita/me_main.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
On the Vita the tick that ends the policemen of `Escape_Off_Spt` spends 46.7 ms on it. Nine policemen are 103 destroyed
actors: each has a controller, a weapon and more. About 12 ms of it (computed from the shares on the host) looked for
Kismet events.

## Cause
For each destroyed actor, the list of all events was copied and read, for a dead one twice, to find its
`SeqEvent_Death` and `SeqEvent_Destroyed`. Most levels have none.

## Change
`Kismet` keeps the events of these two classes in a second list. `register_event` adds to both lists, the departure of a
level takes out of both.

## Why it is safe
- The second list has the order of the first, so the events fire in the same order.
- The class of an event never changes. Its `Originator` can, so it is not in the list: it is read at each question.
- The handlers are read from a copy, as before, because an event can add or remove others.

## Proof
- `me_flight_policemen_leave_with_the_team_of_their_level`: 24 actors end and no event is read. With `ME_EVENTS_SLOW=1`
  14,208 are read and the case fails.
- `me_flight_story_streams_each_zone_from_the_one_before` compares the list with the full one in every tick.
- `ME_CHECK_DESTROY=1` does the same at each destroyed actor, on seeds 1 to 3 of Flight, seeds 1 to 3 of a
  route with deaths and the three `level_resident_flight` cases.
- Flight with fixed arrivals: the same state on seeds 1 to 3, with and without the switch.

## Gain
| End of the policemen | Host | Vita |
| --- | --- | --- |
| `Escape_Off_Spt`, 103 actors | 434 to 452 -> 16 to 18 us | about 12 of the 46.7 ms, computed, not measured |
| `Escape_St1_Spt`, 69 actors | 375 to 381 -> 8 to 9 us | not measured |

Same binary on the host, new and old arm at the same time, two rounds.

### Vita, trial 12
MEASURED, trial 12, run 2, 24 December, 2,700 ticks from the checkpoint `Office_AfterCS`, three launches with `collect_slow.flag`, `events_slow.flag` and `leave_slow.flag` and
three without. The spread is the largest difference between launches of the same arm. A change under twice the spread is
"not proven". The three changes were measured together: this one, [the lists](perf-destroy-lists.md) and [the collection](perf-collect-note.md).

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
`events_slow.flag` on the Vita and `ME_EVENTS_SLOW` on the host read all the events again.
