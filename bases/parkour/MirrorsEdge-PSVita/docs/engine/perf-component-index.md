---
title: The placement of a component comes from an index
kind: perf
scope: engine
status: host-proven
commits: [619cb15b]
files: [src/core/collision.cpp, src/core/collision.h, src/core/level_collision.cpp, src/core/level_collision.h, src/vita/me_main.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
A check that takes any contact asks which of the things it met [comes first in the octree](rule-first-contact-of-a-check.md).
On the Vita the build g18 had one tick of 58 ms in `After_Office` (frame 8602), and four others like it in the Flight.

## Cause
`CollisionGeometry::octree_thing` walked all placements of a level to find the one that carries the component. It did so for
every contact and every level, up to the level that knows the component. That this walk is what those ticks paid for is not
proven, see Gain.

## Change
- `CollisionGeometry::index_components` writes for each component the first placement that carries it, sorted by address. It
  runs once, when a level gets its objects. The question is a binary search.
- When objects leave, `forget_components` takes their entries out in one pass.
- The old walk stays as the reference, with `ME_COMPONENT_INDEX_SLOW` on the host and `component_index_slow.flag` on the console.

## Why it is safe
The index holds the place in the list and no box: a thing that moves is still asked where it is at that moment. The first
placement in the order of the walk is kept, so a component with several placements gives the same one. The component of a
placement changes in three places only (the level gets its objects, an old brush gets its component, objects leave) and each
of them brings the index up to date.

## Proof
MEASURED on the host, Linux, 25 December:
- `me_flight_component_index_answers_as_the_scan`: at each checkpoint of Flight in one session, every component of every
  loaded level and one that no level knows. Found or not, box, order and `moves` are those of the walk: 58 levels, 17011
  components. 36 times a level came back after it had left. Then every third component leaves, 1236 of them: none is found
  again, and the others answer as the walk.
- Whole Flight (16475 ticks) and whole The Edge (11364 ticks), with the walk and with the index: the hash of the world is the
  same after each tick. The run with the index had `ME_COMPONENT_INDEX_CHECK=1`, which asks both ways for every contact and
  stops at the first difference. The Edge has two deaths of the player on that stage, with the walk as with the index.
- The three touched objects compile for the Vita in the normal and in the trial program.

## Gain
Host: not measured. Vita: not measured. Frame 8602 is a frame of the console, and the host has no tick with the same loads, so it is not proven that the
walk is what that tick paid for. By the code, a contact costs a binary search per level in place of a walk of up to 1028 placements.

## Limits and reuse
- Memory on the Vita, computed: 8 bytes for each component of a loaded level. The largest level of Flight has 1028 entries, 8.2 KB.
  All 43 levels of Flight that have any hold 9644 entries, 77 KB, and only the loaded ones count.
- An index is made in the tick that gives a level its objects: one sort. Its time on the Vita is not measured.
- Not played on the console.
