---
title: Enter the paths of an arriving level in the ticks after it
kind: perf
scope: engine
status: host-proven
commits: [8551acf7, 730530ca, 5850fda2, df16490b]
files: [src/core/linker.cpp, src/core/linker.h, src/core/streaming.cpp, src/core/streaming.h, src/vita/me_main.cpp, tests/unit/test_streaming.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
The tick that takes over a prepared level cannot be cut, and it grows with the level: 14,094 objects for `Escape_R1_Spt`.

## Cause
88 % of that tick copied the paths of the level, one by one, from its private path index to the index of the game.

## Change
- The index of the game takes the private index as a whole and enters its paths later. Each tick enters some of them.
- With a clock, a tick gives them 1 ms, or half of its free room when that is more. While the game waits for a level
  they get the whole room, and at least 3 ms. Without a clock a tick enters 512.
- A question about a path enters that path first.
- An object whose path changed on arrival (129 of 227,031 on Flight) enters at once. If such a path is also in the
  private index, the whole level enters at once, in the old order.

- An arrival that finds paths left enters them all and writes `stream paths f<frame> <level> left=<n>` in the log.

## Why it is safe
Objects with the same path keep their order: those of the game first, then those of the level. Every lookup, addition
and removal gives the answer that it gave before. The next level, and any departure, first enters what is left.

A lookup can write to the index while paths are left, so only the thread that took the level over may ask then. The
host checks this and fails with the path.

## Proof
- `streaming_path_index_absorbs_a_level_and_enters_it_later` runs 40 rounds of random steps on this index and on one that
  enters each path at once, and compares every answer.
- `me_flight_arriving_level_enters_its_paths_later` checks that paths are left for later ticks and that all are in soon
  after. It fails with `ME_PATHS_AT_ONCE=1`.
- `me_flight_paths_are_in_before_the_next_level` gives a tick 5 ms and a path 10 us. With the first rule, 1 ms or half
  the room, 5,171 paths were late and one tick took 54 ms. Now none is late and the longest tick is 5.1 ms.
- `streaming_path_index_fails_for_another_thread_while_a_level_enters` asks from a second thread.
- Flight with fixed arrivals: the same state on seeds 1 to 3, with and without the switch.

## Gain
| Part | Host | Vita |
| --- | --- | --- |
| Paths and object numbers, 43 levels of a Flight run | 54.2 ms before, 5.8 ms after | not measured |
| The same for `Escape_R1_Spt` | 3.05 ms before, 0.39 ms after | not measured |

In the console model, with 10 us for a path (computed from the 11.36 us that the console needed for a record of the
transfer), 3 arrivals at Plaza paid 28 to 77 ms with the first rule and none pays now, on seeds 1 to 3.

The later ticks spend 55.2 ms in total, over 467 ticks, at most 0.45 ms in one.

## Limits and reuse
A tick without room gets up to 3 ms longer. If 44 ticks in a row have no room, the largest level still leaves 2,531
paths, 25 ms, to the next arrival.

The private index stays in memory until its last path is entered. `paths_at_once.flag` on the Vita and
`ME_PATHS_AT_ONCE` on the host bring back the single tick.
