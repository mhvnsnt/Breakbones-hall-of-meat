---
title: Keep the actors that stay in the lists of the traces
kind: perf
scope: engine
status: host-proven
commits: [46826304]
files: [src/core/actor_collision.h, src/core/actor_collision.cpp, src/vita/me_main.cpp, tests/unit/test_actor_collision.cpp]
games: [Mirror's Edge]
---
## Problem
Each spawn and each destroy made the five [lists of the traces](perf-motion-candidates.md) from nothing. That reads the flag, the
class and the component of about 4,000 actors, 0.25 million instructions, for one actor that came or went.

## Cause
The lists were valid or not valid as a whole. A new list of actors made them invalid.

## Change
Beside the lists the index keeps the actors they were made from, and one byte for each that says which lists the actor is in. When
only the list of actors has changed, `follow_actors` leaves the part before the first difference as it is. Behind it an actor
that stays takes its records along, and only a new one is looked at.

Memory: 5 bytes per actor on the Vita, COMPUTED, 20 KB for 4,000 actors.
ME_TRACE_LISTS_SLOW on the host or trace_lists_slow.flag selects the full walk.

## Why it is safe
A list is kept only if no store into a [marked field](perf-touch-gates-counted.md) has come since, no function holds a borrowed
flag, no object was freed by a level that leaves, by a destroyed actor or without a word to the index, and no class was bound again.
In all other cases the full walk runs. An actor that is not found in its order counts as new. That is right for any actor and
costs one look. The place and the size of an actor, and `bBlockActors`, are still read live.

## Proof
Every actor is the same as in the former program: 18,720, 18,716 and 18,712 ticks from Start to Plaza, seeds 1 to 3, two routes
with deaths and the Office window, seeds 1 to 3, also with the switch on. ME_CHECK_LEVEL_INDEX and ME_CHECK_TOUCH_GATES make the lists
again in full and compare them, their records and the actors they were made from: 737,486 lists, 0 differences.
`trace_lists_keep_the_actors_that_stay` spawns, destroys from the middle, changes the order, stores, uses the switch, makes six changes
in a row and frees without a word. Twelve mutations each fail. Three of them passed at first: the check did not compare the
records, and no case freed an object without a word to the index.

## Gain
Host, MEASURED, Office of seed 1 at the speed of the console, collision per tick, median of four runs against 3eaafcfd:
111 of 2,700 ticks lose more than 0.15 million instructions, 0.25 in the middle of them, 0.28 at most. The other ticks move by less than identical runs do.
The mean goes down by 0.009 million. The mean of four identical runs spreads by 0.006 with the former program and 0.008 with this one.
COMPUTED at 5.4 ms per million: 1.4 ms in a tick in which an actor comes or goes, 0.05 ms in the mean.

With the switch on such a tick costs 0.14 million more than in the former program. So compare two builds, not the switch.

Vita: not measured.

## Limits and reuse
Only for the profile of Mirror's Edge, like the counted stores. The first version of the check renewed the records that the next
change starts from, so it never tested two kept changes in a row. **A check that repeats an answer in full must also compare what
the next answer starts from.**
