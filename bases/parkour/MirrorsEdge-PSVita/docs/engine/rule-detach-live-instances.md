---
title: What plays in a level never keeps another level loaded
kind: rule
scope: engine
status: host-proven
commits: [d5295067]
files: [src/core/linker.cpp, tests/unit/test_unload_keys.cpp]
games: [Mirror's Edge]
---
## Problem
Stormdrain, after the sluice valve: `Stormdrain_All_SPT` refused to leave on every tick, 184 times, and the next levels
waited behind it.

## Cause
A level with classes leaves in two parts. The classes and what their defaults need stay, the rest goes. The walk that
splits them followed a class default to a live actor of another level, and from there to an object made by script. Such
an object has no slot in a package, so the walk called the whole split unsafe.

## Change
Actors, levels, sequences, worlds and every object made by script are where the walk stops. The split is refused only
when a default reaches one that belongs to the level that leaves.

## Why it is safe
The walk answers one question: which metadata must stay. A live object is not metadata. It keeps its place in the world,
and the collection clears its references to the leaving level like those of every survivor.

## Proof
- `unload_keys_detaches_past_a_live_actor_of_another_level` fails before the change and passes after it. It also checks
  that an instance of the leaving level is still refused.
- The held and removed counts of the five retail cases of `unload_keys_retail_field_lifetime` are the same as before.
- Full replay of the sluice: 184 refusals before, none after. The level loads at frame 339 and leaves at frame 340.

## Limits and reuse
A native table that keeps a raw pointer to an object of the leaving level is not seen by this walk or by the collection:
use an unload listener.
