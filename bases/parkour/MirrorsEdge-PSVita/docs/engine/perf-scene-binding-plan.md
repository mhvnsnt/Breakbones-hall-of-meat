---
title: Remember where the drawn movers are in the actor list
kind: perf
scope: engine
status: host-proven
commits: [fa815bc3, 11332ea3]
files: [src/core/scene_binding.cpp, src/core/scene_binding.h, src/vita/scene_app.cpp]
games: [Mirror's Edge]
---
## Problem
The renderer draws a static scene cooked offline, with matrices for the few parts that move. Each frame it searched
each of these parts by path in the world.

## Cause
The cooked scene knows an actor by its path only. A pointer cannot be kept: the level may be unloaded at any time.

## Change
`SceneBindingPlan` keeps, for each binding, the slot in the actor list and the chain of names of the component.
`sync` checks the live slot against the name chain and searches again only if it differs. A binding whose level is
not loaded is remembered as missing until the actor list revision changes (11332ea3).

## Why it is safe
No object pointer is followed between frames ([one is kept for comparison](perf-mover-bindings-kept.md)). Transform and visibility are read live. The name chain ends at the
package, so another actor in the same slot cannot pass.

## Proof
Unit tests on moved and hidden actors, stale slots and recovery after unload, with the real tutorial level.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Any | not measured in isolation | not measured in isolation |

## Limits and reuse
Still open: `binding_state` reads its fields by name and rebuilds the matrix for every mover on every frame. The
2026-12-22 review infers 1.2 to 4.5 ms per frame there on the Vita, not measured; a fix is in progress on another
branch. `scene_door_path()` in the same file is a special case of Alice.
