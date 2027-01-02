---
title: Index actors by their Base for Matinee moves
kind: perf
scope: engine
status: host-proven
commits: [c113feda, 2fdfa227]
files: [src/core/matinee.cpp, src/core/matinee.h, src/core/world.cpp]
games: [Mirror's Edge]
---
## Problem
When Matinee moves an actor, everything standing on it must follow. Each moved actor searched the whole level.

## Cause
UE3 stores `Actor.Base` on the child. The parent's `Attached` array is not always complete: a placed or scripted
`Base` can exist before `Attached` is rebuilt. So the code scanned all actors for `Base == moved actor`.

## Change
`Matinee` builds `base_children_`, a map from base to children, in one pass over the actors. For Mirror's Edge it
stays valid until `World::set_object` writes a different `Base`, or the actor list revision changes. In other
games it is rebuilt when the frame or the VM step count changes. Children are taken from `Attached` first, then
from the map, and are moved once.

## Why it is safe
In Mirror's Edge `Actor.Base` is `const` for scripts (`CPF_Const` is checked), so only native code writes it, and
that goes through `World::set_object`. In a game where scripts can write `Base`, the code detects it and uses
the short-lived cache. Attachment flags and physics mode are read live.

## Proof
Matinee unit tests on nested bases, detached children and streaming; replay hashes unchanged.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Base lookups | "46x" in the title of c113feda; the log was not found | not measured in isolation |

## Limits and reuse
Native code must never write `Base` with `memcpy`. No other game assumption.
