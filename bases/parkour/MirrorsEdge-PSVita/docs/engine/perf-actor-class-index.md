---
title: Index the actor list by class for foreach iterators
kind: perf
scope: engine
status: host-proven
commits: [793ca19c, 48d0e0bc]
files: [src/core/world.cpp, src/core/world.h]
games: [Alice, Mirror's Edge]
---
## Problem
`foreach AllActors` and `DynamicActors` read every actor of the level to return none or two. On the Alice
console profile of ee0dbed they cost 0.198 and 0.243 ms per call, 0.84 ms of a 3.91 ms player tick
(`docs/TICK_COST.md`).

## Cause
Each of the 550 actors was loaded from memory only to test its class.

## Change
- `World::actor_classes()` is a compact array of classes, parallel to `actors()`.
- `class_is_a(class, base)` remembers its answer in a 512-entry table.
- `World::next_actor_of_class(base, &cursor)` builds, on first use, the ordered list of slots whose class
  matches. The cursor stays a position in the full actor list. One atomic integer holds a candidate
  position in the class list for the next call. A fresh walk starts at zero.
- In the Mirror's Edge actor loop, only pawns enter the physics substeps after timers and
  LifeSpan. For every other role, both calls in that loop were already guarded by the pawn bit.
  Other games still run their physics before state processing.

## Why it is safe
A class test has no side effect, so it can move before the liveness and `bStatic` tests without changing the
result or the order. The slot lists are dropped on adoption, removal and unload; a spawn appends to the
lists it matches. Keeping the full-list cursor preserves what happens when the loop body spawns or destroys.
Slot numbers strictly increase. When the preceding entry equals the caller's cursor minus one,
the candidate is exactly the lower bound. After another walk or a change to the list the same
test applies, with a binary search on any mismatch. No stored iterator can dangle.
Live flags are never cached. The ancestry table is dropped when `linker_generation()` changes.

## Proof
793ca19c: 900 raw bit rows and both `amr_run` CSVs identical. Property blocks read by the four scans:
1,980,588 -> 1,920 over 900 ticks. `tests/unit` compares the index with a manual scan across spawns,
destructions and property changes. `world_class_cursor_survives_nested_walks_and_membership_changes`
also alternates two walks and starts a walk from every offset, including past the end.

## Gain
| Scene | Host (Apple M5) | Vita |
|---|---|---|
| Alice L1, `DynamicActors` | 2.2 -> 1.4 us per call (793ca19c) | before: 0.198 ms per call; after: not measured |
| Mirror's Edge, Mall_Ambush | pawn 426511 → 393969, world 195028 → 184224 instructions per tick | unmeasured |

Three 900-tick runs per build. [Measurements and replay results](../../reports/g30-pawns-world-particles/README.md)
cover the combined changes, including the pawn substep guard.

## Limits and reuse
The class index is game independent. Any native that scans actors by class should use `next_actor_of_class`.
Detail: [TICK_COST.md](../TICK_COST.md), [DE_TICK.md](../DE_TICK.md).
