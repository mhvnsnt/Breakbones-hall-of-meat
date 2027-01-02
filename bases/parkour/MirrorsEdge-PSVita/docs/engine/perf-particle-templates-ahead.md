---
title: Read the particle templates of a level before its actors start
kind: perf
scope: engine
status: host-proven
commits: [131a1f58, a5c1fa40]
files: [src/core/particle_life.cpp, src/core/particle_life.h, src/core/me_sp01.cpp, src/vita/me_main.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
All actors of an arriving level start in one tick. On the Vita that tick took 76 ms for `Escape_R1_Spt`.

## Cause
The particle start did two things that do not belong to the start of an actor. It decoded each particle template the
first time a component used it. It also walked every property of the class of every actor to find the fields that hold a
component.

## Change
- The preparation of a level decodes the templates of its placed components. It looks at the clock every 16 objects.
- The offsets of the component fields are kept per class, until the classes change.

## Why it is safe
Decoding reads the template and nothing else. It makes no record, takes no random number and calls no script. The
components attach in the same tick and in the same order as before.

## Proof
- `me_flight_story_streams_each_zone_from_the_one_before` counts the templates that are decoded while an actor starts.
  The count does not move while levels arrive. With `ME_BEGIN_SLOW=1` it goes from 24 to 81 and the case fails.
- Flight with fixed arrivals: the same state on seeds 1 to 3, with and without the switch.

## Gain
| Part | Host | Vita |
| --- | --- | --- |
| Particle start of all levels of a Flight run | 10 to 11.9 ms before, of which decoding 5.8 ms and the walk about 4 ms | not measured |

## Limits and reuse
`begin_slow.flag` on the Vita and `ME_BEGIN_SLOW` on the host bring back the old start. A component that a script
creates later still decodes its template at that moment, at [a quarter of the cost](perf-particle-read-once.md).
