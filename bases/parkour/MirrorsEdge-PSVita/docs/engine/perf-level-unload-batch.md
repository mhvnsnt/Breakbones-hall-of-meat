---
title: Unload a group of levels with one garbage collection
kind: perf
scope: engine
status: host-proven
commits: [b0a6cefc, 20fca865, 1f51ffad, 6a3ca479, 7f7b75a0, ced19e01, 54f15d22]
files: [src/core/streaming.cpp, src/core/me_sp01.cpp, src/core/object_set.h, src/core/props.cpp, src/core/linker.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Leaving a zone freezes the game: at build Q12 the unload actions of Mirror's Edge took 2,707.248 ms, of which
1,835.829 ms were garbage collection (`q12-2a9307c/hardware-report.md`).

## Cause
UE3 keeps no list of who points to an object. To free a level, every reference in the remaining objects must be found
and cleared. A zone change unloads several levels, and each one paid a full pass over all objects.

## Change
- The levels of a zone are declared as one group (`set_unload_groups`). Each level is taken out in the normal order,
  then the collection runs once for the group.
- Removed objects go in a set with a 4 KiB bit filter in front of it. Most pointers are rejected with one load.
- The list of fields that can hold a reference is computed once per class, with nested structs flattened.
- Path keys are compacted in place, and package slots are reused.
- Continue declares every level that leaves as one group: it collected eight times in one frame.

## Why it is safe
The filter has no false negatives, and a hit is always confirmed in the exact set. The order Kismet, actor collision,
world, detach is kept for each level; only the memory work is shared. Events fired by an unload happen before the
collection.

## Proof
Unit tests `streaming_linker_unload_preserves_survivors_in_a_large_removal_set`,
`streaming_linker_unload_reuses_slots_and_clears_bytecode_constants` and `props_gc_clears_nested_arrays_delegates_interfaces_and_static_refs`.
Continue: 25 world digests of 13 checkpoints, at the arrival and one minute later, are the same with one collection and
with eight.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Mirror's Edge, zone Pt1 to Pt2, unload actions | not measured in isolation | whole builds: Q12 2,707.248, Q13 2,551.624 ms (Q13 already grouped most work) |

## Limits and reuse
The groups are data given by the game. The original collects later and in slices; its exact schedule is not known
([STREAMING.md](../STREAMING.md)). A pointer kept by native code outside of reflected properties is not found by this
pass: use object handles with a generation.
