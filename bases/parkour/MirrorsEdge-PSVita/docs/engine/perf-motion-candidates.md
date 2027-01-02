---
title: Snapshot the actors a moving pawn can hit, checked by one counter
kind: perf
scope: engine
status: host-proven
commits: [d23b2c57, 3db3464e, 63367b2e]
files: [src/core/actor_collision.cpp, src/core/actor_collision.h, src/core/vm.cpp, src/core/world.cpp, src/core/kismet.cpp]
games: [Mirror's Edge]
---
## Problem
Each pawn sweep needs the short list of actors that can block it. The list was cached, but proving that it
was still valid read 5,375 flags per query, about 4,000 times in 600 ticks: a third of the collision phase
(`docs/ME_SIM_PERF.md`).

## Cause
Any script can change `bCollideActors`, so the cache compared every watched flag of every actor each time.

## Change
- `TouchBroadphase::motion_candidates` (`src/core/actor_collision.cpp`) keeps the filtered list in actor
  order, plus a second list for pawn sweeps, without volumes, brushes and world geometry.
- One counter, `g_motion_write_epoch`, says if a relevant property was written. All writers call
  `actor_collision_note_write()`: the VM store opcodes (by property name), `World::set_bool` and
  `World::set_object`, Kismet's collision action.
- The list is valid when four numbers match: actor list revision, touch epoch, write epoch, linker
  generation. Otherwise it is rebuilt.

Since 3fe88d0b the profile of Mirror's Edge follows the [counted stores into the marked fields](perf-touch-gates-counted.md)
instead of `g_motion_write_epoch`, and since 59bf1b9b `object_generation()` instead of the linker generation. The former
counter stays for `ME_TOUCH_GATES_SLOW` and for Alice.
When only the list of actors has changed, the lists [keep the actors that stay](perf-trace-lists-follow.md).

## Why it is safe
Only the exclusions that come from watched properties are cached: `CollideActors`, `bCollideActors`,
`bWorldGeometry`, `CollisionComponent`. `bBlockActors`, positions and sizes are read live on each query.
**Every new native that writes one of these four properties directly in memory must call
`actor_collision_note_write()`.** 63367b2e fixed two that had been forgotten.

## Proof
Same `me_sim_perf` hashes before and after. Counter: guard reads per validation 5,375.4 -> 0. `me_world`
tests that a `World::set_bool` write invalidates and restores the list (3db3464e).

## Gain
Mirror's Edge SP00, 600 ticks, pass 1 (with the AnimTree property cache for the total).

| Phase | Host | Vita |
|---|---|---|
| Collision | ~0.13 -> ~0.10 ms per tick | not measured in isolation |
| Tick | ~0.44 -> ~0.37 ms per tick | not measured in isolation |

### Pawn sweeps

For pawn pairs, run the existing cylinder or box sweep before evaluating
component flags, ownership and the two blocking policies. A miss cannot block.
Keep the original extent, slide filter, candidate order and first hit on a tie.
The trace candidate counter includes pawn pairs that reach the policy check.

The synthetic sweep test moves a blocker into the path and then clears a live
block bit. On the full Flight route the per-frame actor and collision hashes
matched the baseline across 17,113 observations. With the Vita broadphase
setting, the mean host instructions in blocking sweeps fell from 257k to 74k
in Office, 173k to 48k on Avenue and 634k to 159k in Plaza. These are Apple
silicon thread counters. Device timings remain to be measured.

## Limits and reuse
Active only with the touch index and for the Mirror's Edge profile (`World::motion_candidates` returns the
full list otherwise); nothing in it is specific to that game. Remove the profile test after a replay
comparison on the new game. Detail: [ME_SIM_PERF.md](../ME_SIM_PERF.md).
