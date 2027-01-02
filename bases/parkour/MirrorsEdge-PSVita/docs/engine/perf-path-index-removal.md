---
title: Take the paths of a leaving zone out of the index one by one
kind: perf
scope: engine
status: host-proven
commits: [01e39799]
files: [src/core/linker.cpp, src/core/linker.h, src/core/objects.h]
games: [Mirror's Edge, Alice]
---
## Problem
A level drop spent 12.6 of its 77.9 million instructions in the path index, although most paths stay.

## Cause
Removal walked every entry, packed the survivors into new text and duplicate pools, and rebuilt the hash table. The
owner table of all objects was rebuilt in the same way.

## Change
- An object remembers its index entry (`Object::lifetime`), so removal starts from the departing objects.
- Path text sits in 16 KiB chunks. A chunk is freed when its last path goes. Entries come from a free list.
- A removed slot inside a probe cluster becomes a marker. The table is rebuilt only when markers fill it.
- `objects_` owns the linked objects. The parallel vector of `unique_ptr` is gone.

## Why it is safe
Lookup order between objects with the same path is the insertion order, as before. An object with several paths, or
one whose entry is not known, falls back to a scan of the entries. Slot numbers and their free list do not change.

## Proof
The unit tests of the index: duplicates, wrapped clusters, growth and repeated unloads. The graph digest of the 15
staged checkpoints, which contains slot order, equals the one of the previous revision.

## Gain
Host: see [perf-departure-holders](perf-departure-holders.md), which measures both changes together. Vita: not measured.

## Limits and reuse
Text of the paths that stay is never moved, so a chunk with one long-lived path keeps its 16 KiB.
