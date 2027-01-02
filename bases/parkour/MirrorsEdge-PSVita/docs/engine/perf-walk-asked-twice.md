---
title: A walk asked twice in one condition is swept once
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [67f08581]
files: [src/core/me_navigation.cpp, src/core/me_navigation.h, src/core/me_trace.h, src/core/actor_collision.cpp, src/core/vm.cpp, src/core/vm.h, src/core/vm_decoded.cpp, src/core/vm_inline.h, src/core/objects.h, src/vita/me_main.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem

The slowest ticks of a fight are those where several guards choose a new goal. Each one [tests a walk](rule-guard-walk-contact.md) of up to 56 sweeps, and does it twice.

## Cause

The script asks `ActorReachable` for a goal, sets that goal, and asks again about 230 to 590 script steps later. The guard has not moved. In the Office fight 26 of 109 walks are such a second question, with 624 of 1,854 sweeps. In a whole Flight it is 30 to 32 of about 210 walks, all in fights. The PC sweeps both times.

## Change

`LastWalk` keeps the sweeps of the last walk. The next walk runs as before, with its arrival test after each stride. It takes a sweep from the last walk if that one went from the same place to the same place, bit for bit. From the first other sweep on, the rest is forgotten.

`walk_twice_slow.flag` (`ME_WALK_TWICE_SLOW` on the host) sweeps both times. The program prints it on its own line.

## Why it is safe

Nothing is kept unless all of this is unchanged:

- The tick, the pawn, his place, his size, his movement state and whether he lives.
- The [mark of the movers](perf-mover-mark.md). No door, lift or train has moved.
- The list of the other actors in the way with their places and sizes. It is read again for each walk, so no one has to report a step.
- `world_touches`. It counts each time C++ enters a script, each native that is not on a short list, and each store of a script into a flag that decides what a sweep meets. The decoder keeps the counted store for these flags. `watched_fields_hear_every_store` and its twin for the game check that, and they are red when the decoder gives such a flag the short store.

The list of natives (`still_native` in vm.cpp) holds the 13 that the script calls between the two questions. Each one was read. It answers, or it writes fields of the guard, his controller or his manager that no sweep reads. A new native is not on the list, so it ends the memory by itself.

## Proof

`ME_CHECK_WALK_TWICE=1` makes each kept sweep again and compares the answer, the time, the place, the normal and the actor. Office fight: 624 kept, 0 differ. Whole Flight: seed 3 has 666 kept and seed 4 has 596, 0 differ. All three play the same game as before on each tick, by the hash of the actors.

`me_sp01_bot_walk_asked_twice` puts a crate on the way, moves a door there, changes the movement state, switches off a far mesh and then the floor. Four wrong programs are red in it, one for each of these guards: without the list of actors, without the mark of the movers, without the movement state, without `world_touches`.

## Gain

Host, MEASURED, instructions, Office fight, seed 1. The worst tick of the guards falls from 12.1 to 10.7 M, and about ten others lose 0.4 to 0.6 M each. The mean of a tick does not change beyond the noise: this helps the peaks only. Vita: not measured yet.

## Limits and reuse

The ray from his eyes and the search for a free spot at the goal still run twice. The free spot also depends on actors that the list does not hold.

Do not add a native to the list that moves, spawns or destroys an actor, or that switches a collision.
