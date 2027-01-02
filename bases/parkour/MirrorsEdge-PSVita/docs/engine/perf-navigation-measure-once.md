---
title: Measure each navigation point once when its level enters the octree
kind: perf
scope: engine
status: host-proven
commits: [1a7c009c, a6d7df46]
files: [src/core/me_navigation.cpp, src/core/me_nav_octree.h, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
The navigation octree of an arriving level is filled in the tick in which its actors start.

## Cause
Each path read the position and the size of both its ends again, by field name. The search for the way back of a path
looked up the same fields by name for every path of the other end.

## Change
The position and size of a point are read once per filling. The search for the way back uses the field table that the
filling already has.

## Why it is safe
No script runs during the filling, so a point cannot move or change size. The entries and their order are the same.

## Proof
- `me_flight_story_streams_each_zone_from_the_one_before` counts the points measured and the points entered. With
  `ME_BEGIN_SLOW=1` more are measured than entered and the case fails.
- Flight with fixed arrivals: the same state on seeds 1 to 3, with and without the switch.

## Gain
| Part | Host | Vita |
| --- | --- | --- |
| Points measured for 1,512 points entered | 4,176 before, 1,512 after | the same |
| Filling the octree, all levels of a Flight run | 2.5 ms before, not measured after | not measured |

## Limits and reuse
`begin_slow.flag` on the Vita and `ME_BEGIN_SLOW` on the host bring back the old filling.
