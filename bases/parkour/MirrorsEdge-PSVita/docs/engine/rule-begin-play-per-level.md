---
title: BeginPlay runs per level, in two passes, over the cooked actor array
kind: rule
scope: engine
status: host-proven
commits: [c39998d5, a9ccbea1]
files: [src/core/world.cpp, src/core/streaming.cpp, src/core/scenario.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Actors were started in an order that the original never uses, so an actor could look for another one that was not ready.

## Cause
The first version called `PreBeginPlay`, `PostBeginPlay` and `SetInitialState` on one actor after the other, in export
order, over all levels.

## Change
For each level, complete before the next one:
1. take the actor list from the array stored in the native part of the `Level` object, **with its empty slots**. It is
   not the export order;
2. first pass: `PreBeginPlay` on every actor;
3. second pass: `PostBeginPlay` then `SetInitialState` on every actor;
4. then only, start the Kismet of this level and fire its `SeqEvent_LevelLoaded`.

The loops read the list live, so an actor spawned during the passes is appended. A spawned actor has already done its
start and is skipped through `bScriptInitialized`. Static actors take part only with `bRouteBeginPlayEvenIfStatic`; the
others are only marked as initialized. `InitGame` runs before all of this.

## Why it is safe
Destroyed actors leave an empty slot, so indexes do not move during the loops. The order is saved before package bytes
are released.

## Proof
Recompiled Xbox code of Alice: sub_825E6C80 (two passes), sub_8277E9D8 (map), sub_8277BA88 (streamed level). Traces:
88 persistent actors and 49 actors of late levels have the same calls as the original (c39998d5). Six unit tests
`begin_route_*`.

## Limits and reuse
Expected in every UE3 game; check it with a trace, because the array position in the file depends on the version.
Fracture parts and the default physics volume are not created. Detail: [BEGINPLAY_ROUTE.md](../BEGINPLAY_ROUTE.md).
