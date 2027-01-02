---
title: Move one actor in the list of attached actors, do not build it again
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [fc097116, ba192f89]
files: [src/core/matinee.cpp, src/core/matinee.h, src/core/world.cpp]
games: [Mirror's Edge]
---
## Problem

A mover of Matinee carries the actors that name it as their `Base`. `Matinee::ensure_base_cache` keeps an index from a base to its actors. Any spawn, destroyed actor, changed `Base` or fired output threw the whole index away. In the Office fight one tick in six built it again from all the actors.

## Cause

One pass reads the header and the `Base` of every actor of the world: about 120 k instructions and 4,700 cache lines. The console waits 290 ns for a line that is in no cache, so such a tick pays about 1.4 ms (COMPUTED), mostly in the wait.

## Change

`World` already sees every change: `set_object` is the only writer of `Base` in Mirror's Edge, where script cannot assign it, and `spawn`, `destroy` and `adopt_streamed_level` are the ones that change the list one actor at a time. Each now names the actor to `Matinee`, which notes it with the base it is listed under.

The next reader takes each noted actor out of its old row, reads its `Base` again and puts it into the new row.

Any other change of the list, such as a level that leaves, still builds the index from zero. So do more than 64 changes between two readers. Outputs and events of Matinee no longer drop the index where `World` follows it.

`base_list_slow.flag` (`ME_BASE_LIST_SLOW` on the host) turns it off.

## Why it is safe

An actor goes into its row at its place in `World::actors()`, so the children of a mover move in the same order as before. An actor that is no longer in the list may be freed: the code compares its address and never reads it. A revision of the list that no hook announced makes the next reader build the index from zero. A collection of dead actors counts as one.

## Proof

`ME_CHECK_BASE_LIST=1` builds the index from all the actors at every read and compares the two, order included.

| Route | Seed | Reads | Actors moved | Built from zero | Different |
| --- | --- | --- | --- | --- | --- |
| Flight | 1 | 309,949 | 2,581 | 74 | 0 |
| Flight | 2 | 305,414 | 2,592 | 74 | 0 |
| Flight | 3 | 306,243 | 2,648 | 73 | 0 |
| Deaths | 1 | 100,939 | 802 | 19 | 0 |

With the switch off, Flight seed 1 builds it 1,478 times.

The place, rotation and speed of every actor are the same on every tick with the switch on and off (`route_cost.py same`): Flight seeds 1 to 3 and the death route.

The unit case `matinee_me_mover_carries_what_joined_and_leaves_what_left` fails when a change is not noted.

## Gain

Host: MEASURED with the cache model, Flight seed 1, frames 7,900 to 9,100 (Office fight), average per tick.

| Kismet and Matinee | Before | After |
| --- | --- | --- |
| Distinct cache lines | 2,810 | 2,125 |
| Of these in the pass over the actors | 796 | 75 |

A tick that built the index runs 115 to 125 k instructions fewer. Two identical runs differ by 0.5 k on average in Kismet.

Vita: not measured. COMPUTED at 290 ns a line, 0.2 ms on an average tick of the fight and about 1.4 ms on the one in six that paid for the pass.

## Limits and reuse

Only where script cannot write `Base`. The other games keep the old rule.
