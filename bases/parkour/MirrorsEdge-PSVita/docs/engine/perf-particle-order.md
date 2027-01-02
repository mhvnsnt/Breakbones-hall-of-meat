---
title: Follow single arrivals and departures in the order of the particle tick
kind: perf
scope: engine
status: host-proven
commits: [d999c9c8, 57324d18, 90dbcd32]
files: [src/core/particle_order.h, src/core/particle_life.cpp, src/core/particle_life.h, src/core/world.cpp, src/vita/me_main.cpp, tests/unit/test_particle_life.cpp]
games: [Mirror's Edge, Alice]
---
## Problem
In the Office fight of Flight, 343 of 1,687 ticks spent about 1.1 million ARM instructions to find in which order
the particle components tick. A shot makes and destroys actors, so these are the ticks of the fight.

## Cause
The order is that of the actor list. Any change of the list or of an owner built it again: each record went into a
hash table by owner, then every actor of the world was looked up in it. A look-up divides by the number of
buckets, and the Cortex-A9 has no divide instruction.

## Change
`ParticleOrder` keeps the groups. The world tells it which actor came or left, and the records tell it which
owner changed. It takes out and puts in only those. A new owner is searched for from the end of the actor list,
where new actors are. A level that leaves reports its records first, then one new revision for all its actors.

## Why it is safe
Each report carries the revision of the actor list. When a revision is missing, or when more than 256 changes
wait, the whole order is built as before. An actor that leaves and one that takes its
memory in the same tick are two reports for the same address, and its group moves to the new place. When a level left, the owners of the changed records are looked up in
the list again: a record may have gone back to an actor that left with it.

## Proof
`ME_CHECK_PARTICLE_ORDER=1` builds the whole order beside the one kept, on every tick, and stops at the first difference in
actors or in record numbers. No difference in Office, the deaths route and Flight from Start to Plaza, seeds 1 to 3:
64,474 ticks. `tools/vm_compare.py` with and without the switch found every script call the same on 17 routes.
Unit cases: `particle_order_follows_an_arrival_a_departure_and_a_place_taken_again`, `particle_order_follows_a_level_that_goes` and
`particle_order_equals_the_whole_list_after_random_changes`. They fail when a missing report goes unnoticed, when an
actor that came back keeps its place, when a new owner goes to the end, when the records are not sorted, when an owner without
records stays, when the departure of a level is not reported, and when its owners are not looked up again.

## Gain
### Host measurements
ARM instructions per tick, counted under QEMU, Office fight, seed 1:

| | Before | After |
|---|---|---|
| Mean | 3.422 M | 3.242 M |
| p95 | 5.268 M | 4.846 M |
| The 168 ticks that were heaviest before | 6.107 M | 5.396 M |
| The heaviest 168 of each run | 6.107 M | 5.645 M |

Two identical runs differ by 0.007 M in the mean and 0.013 M in the heavy ticks. Two programs differ by more:
986 ticks cost over 20 k more after the change, in collision queries and reads by name that this change does not touch. Their caches
are found by address, which is the likely reason.

Flight from Start to Plaza builds the whole order 7 times in 16,658 ticks. Without the report of a leaving level it was 14.

### Vita
Not timed yet.

## Limits and reuse
`ME_PARTICLE_ORDER_SLOW=1` on the host and `particle_order_slow.flag` on the console build the whole order at each change,
as the former program did: 343, 335 and 338 times in the Office with seeds 1 to 3, the same numbers in both.
Code that changes the actor list one actor at a time should call `ParticleLife::actor_moved` with the new
revision. Without the call the order is still right, but built whole.
