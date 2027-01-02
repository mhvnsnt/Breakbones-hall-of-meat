---
title: Release only the actors that leave from the touch index
kind: perf
scope: engine
status: vita-measured
commits: [c974f13d, 35443559, f6f78556, 3eaafcfd]
files: [src/core/linker.h, src/core/linker.cpp, src/core/actor_collision.h, src/core/actor_collision.cpp, src/core/world.cpp, src/core/kismet.cpp, src/vita/me_main.cpp, tests/unit/test_actor_collision.cpp]
games: [Mirror's Edge]
---
## Problem
In the frame after each of the six levels that leave when the Office ends, collision took 16 to 30 ms more than in the
frames around it (trial 8, three runs).

## Cause
Each departure threw away the whole touch index, the actor lists of the traces and the bindings of all collision classes.
A binding is about 50 field lookups and 27 class tests, 29,000 instructions, and most levels own no class.

## Change
- The bindings last until a class is freed, which `class_generation()` counts.
- The Kismet field bindings follow the same counter (35443559). They depend on the class alone.
- The unload notification releases the entries of the actors that leave, and of an actor that stays when the component
  that measured it leaves. The next query puts that actor back.
- The list of the possible destinations keeps the actors that stay and gives them their new places.
- The first actors of the list that have not changed are copied without a look at their entries. That also halves the cost of a spawn.

ME_DEPARTURE_INDEX_SLOW on the host or departure_index_slow.flag selects the full build.

## Why it is safe
The release comes before the free, so a new object at an old address meets no old entry. The index expects one step of
`object_generation()` after the notification. Any other step means that something was freed without a word, and the index is
built from nothing. With two indexes alive in one process it is always built from nothing. No query sees a part of the
index: the first one after the change brings it up to date.

## Proof
Every actor is the same as in the program without this branch, seeds 1 to 3 from Start to Plaza, two routes with deaths and
the Office window at the console's speed, seeds 1 to 3. ME_CHECK_LEVEL_INDEX binds each kept class again and builds the
whole index after each change: 1,692 changes, 6.8 million actors, 0 differences. With the switches on, the frames cost what the former program costs.
Tests: an address used again by an actor, by the component of an actor that stays, and in both orders of query and free;
actors that leave from the middle of the list; the box of a model that leaves; a class that leaves.
Eleven mutations of the arrivals and departures each made one of these tests fail.

## Gain
Host, MEASURED, same window as the [arrivals](perf-touch-index-arrival.md), collision above the ticks around it, million
instructions: 5.42, 5.60, 3.15, 2.99, 2.96, 2.72 to 1.19, 1.61, 0.27, 0.36, 0.34, 0.28.
The departure itself pays 0.10 to 0.45 for the release.

COMPUTED at 5.4 ms per million: 13 to 23 ms less in each of the six frames, before the cost of the release.

### Vita, trial 12
MEASURED, trial 12, run 2, 24 December, 2,700 ticks from the checkpoint `Office_AfterCS`, three launches with `arrival_index_slow.flag` and `departure_index_slow.flag` and
three without. The spread is the largest difference between launches of the same arm. A change under twice the spread is
"not proven". The two changes were measured together: this one and [the arrivals](perf-touch-index-arrival.md).
"Held at 30" is the share of play time in seconds with 29 pictures or more.

| Figure | Before | Change | Spread |
| --- | --- | --- | --- |
| Frames 1680 to 2000 (levels leave and arrive), collision, total | 932 ms | -277 ms | 5 ms |
| The same frames, tick, total | 5,550 ms | -287 ms | 40 ms |
| The same frames, time on screen, total | 11,109 ms | -162 ms | 33 ms |
| Longest picture of these frames | 110 to 116 ms | 97 to 98 ms | 6 ms |
| Whole window, collision, own time, p90 | 8.92 ms | -0.28 ms | 0.06 ms |
| Whole window, tick, p90 | 30.58 ms | -0.14 ms, not proven | 0.16 ms |
| Whole window, picture interval, p90 | 35.80 ms | -0.06 ms, not proven | 0.13 ms |
| Worst second | 22.4 to 22.8 FPS | 23.5 to 23.6 FPS | 0.4 FPS |
| Held at 30 | 94.0 to 94.8 % | 95.7 to 95.9 % | 0.8 %, not proven |

## Limits and reuse
The actor lists of the traces are made again after a departure, 0.14 to 0.39 million. After a spawn or a destroy they
[keep the actors that stay](perf-trace-lists-follow.md).
A destination entry whose box has moved is kept until the next full build. It is then asked in full, so the answer is the same.
**A new cache in the index that names a component or a model must be released in `release_all` too.**
