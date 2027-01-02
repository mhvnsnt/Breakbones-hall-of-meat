---
title: Unlink the navigation of a leaving level by class, not by name
kind: perf
scope: engine
status: host-proven
commits: [73082d77]
files: [src/core/me_navigation.cpp, src/core/me_navigation.h, src/core/world.cpp, src/core/world.h, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
A departure spends about a tenth of its time in the navigation: 3.5 of 31.9 ms on the host, over 41 departures of a Flight run.

## Cause
- For each path that leads to a node of another level, four fields were searched by name.
- All the actors were asked for their class, to find the few controllers that may still hold a node of the level.

## Change
- The fields are found once for each class of path.
- The world keeps the list of its controllers, in the order of the actors. Spawn, destruction, arrival and departure
  keep it up to date. After any other change of the actor list, the next reader walks the actors again.

## Why it is safe
The same paths and the same controllers are visited, in the same order.

## Proof
- `me_flight_story_streams_each_zone_from_the_one_before` counts the searches: 2,106 paths, 87 searches. With
  `ME_UNLOAD_SLOW=1` there are 2,106 and the case fails. In each tick it compares the list with a walk over the actors.
- Flight with fixed arrivals: the same state on seeds 1 to 3, with and without the switch.

## Gain
| Part | Host | Vita |
| --- | --- | --- |
| Navigation, 41 departures of a Flight run | 3.5 -> 1.3 ms | not measured |

## Limits and reuse
`unload_slow.flag` on the Vita and `ME_UNLOAD_SLOW` on the host bring back the old path. `World::controllers()` is there
for other natives that walk the actors for a controller.
