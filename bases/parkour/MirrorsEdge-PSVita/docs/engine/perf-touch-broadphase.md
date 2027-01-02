---
title: Find touching actors with a grid that watches memory words
kind: perf
scope: engine
status: host-proven
commits: [af1d05fb, e363ce51, 538bbddc, bb16f06b, 168bf333, 9e69f85a]
files: [src/core/actor_collision.cpp, src/core/actor_collision.h]
games: [Alice, Mirror's Edge]
---
## Problem
The touch pass tests each pawn against every actor of the level on every move. Its cost grows as pawns x
actors (`docs/DE_TICK.md`).

## Cause
Nothing tells the engine that an actor moved or changed size: any script or native may write `Location`
through a pointer. A first index that relied on write notifications missed some writers and slowed every
script assignment (af1d05fb).

## Change
`TouchBroadphase` in `src/core/actor_collision.cpp`:
- actors are binned in 512-unit cells, x and y only. Cells are an open-addressed table of linked lists in one
  shared node pool, so a move reuses freed nodes;
- each entry stores the address and last value of every word that its eligibility and box were computed from:
  collision flags, component pointers, `Location`, actor and component sizes, `BoxExtent`, `Brush`. A query
  compares the words with memory and re-bins only the changed actors;
- an actor that cannot collide is watched on one word, and those flags are stored contiguously;
- volumes use shapes cached on their first visit and a grid of their own;
- a changed actor list is matched with the previous snapshot: a spawn adds one entry, a destroy frees one;
- candidates are sorted back into actor-list order before any test.

## Why it is safe
There is no notification to forget: every writer is seen at the next query. The sort matters, because the
order of `Touch` events is visible to scripts. Actors already touching are always added to the candidates, so
that `UnTouch` still happens when they are far away. Infinite or huge boxes go to an always-tested list.

## Proof
Mode `check` (`--touch-broadphase check`) runs the full scan beside the index and reports any difference;
it also compares the snapshot with the live list. Unit tests cover raw writes, spawn, destroy and moves inside
callbacks, and invalid boxes.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Any | not measured in isolation | not measured in isolation |

### Pawn destination volumes

A captured model has valid local bounds. While a volume still references
that model through its brush or brush component, the live shape must be
valid. The pawn's body and head point probes can therefore go directly to
their existing point cache. Re-read the links on every query. A missing
model takes the original live validity check. A body contact test still
builds the current shape, including any raw changes to the transform.

A synthetic case exercises a second point query, two raw moves with contact
enabled and removal of the brush. The full Flight route matched the actor
rows and the per-tick sweeps and body and head selections. On the host the
mean instructions per tick in destination zone selection fell from 94k to
44k in Office, 175k to 75k on Avenue and 543k to 205k in Plaza. The capture
uses Apple silicon thread counters with the Vita broadphase setting.

## Limits and reuse
On for Mirror's Edge (`src/core/me_world.cpp`, `src/core/me_sp01.cpp`), off by default for Alice
(`touch_broadphase 0`). e363ce51 keeps the full scan as fast as before, for small levels. The same idea applied
to swept traces was slower: see [the rejected grid](rejected-actor-trace-grid.md).
