---
title: Build an animation tree from one row per node class
kind: perf
scope: engine
status: host-proven
commits: [7e7c9391, 577a5f43, a4de1683, b69bf5ce]
files: [src/core/animtree.cpp, src/core/animtree.h, src/vita/me_main.cpp]
games: [Mirror's Edge, Alice]
---
## Problem
After [the copy plans](perf-object-copy-plan.md), the arrival of one guard still cost about
3.3 million host instructions in one tick.

## Cause
The build of his tree asked each of its 90 nodes for things that depend on the class only. It
walked every property to find the links to other nodes, compared the class name with about twenty
texts to find the kind, and looked up five fields by name.

## Change
- `NodeClass` holds the links, the kind and the five fields of a class. The first node of a class
  makes the row. `nodes_slow.flag` on the console, or `ME_NODES_SLOW=1`, selects the former build.
- The rows stayed only until the next level came or left, so the next guard paid for them again: 2.7 million host
  instructions in one case of ten. They now go when a class goes (`class_generation`). Most levels own none.
  `node_rows_slow.flag`, or `ME_NODE_ROWS_SLOW=1`, drops them with each level as before.

## Why it is safe
The walk pushes the same objects in the same order. A row holds facts of one class, and a level that arrives or
leaves changes no class that stays. Each half of a row is made at the step that
looked the names up before, so an absent name enters the name table at the same moment.

## Proof
- `tools/vm_compare.py` ran the build with and without the switch. Every script call was the same on
  Flight from Start to Plaza (seeds 1, 2 and 3), on the Office fight (seeds 1, 2 and 3), and on the
  starts of chapters 2 to 9.
- `ME_CHECK_NODES=1` makes both walks and compares the lists: 37 trees, no difference. With the rows that stay, whole
  Flight seed 1: 229 trees, no difference.

## Gain
### Host measurements
Millions of host instructions, Office fight, seeds 1 to 3, 5,061 ticks:

| | Before | After |
|---|---|---|
| Three guards appear | 17.8 | 15.8 |
| One guard appears, frame 419 of seed 1 | 8.52 | 7.87 |
| Heaviest 1 % of the ticks | 10.55 | 10.08 |
| Mean | 3.974 | 3.982 |

The mean does not change: two identical runs differ by up to 0.013.

### Vita
Not timed yet. Compare the arrival of the guards with and without `nodes_slow.flag`.

## Limits and reuse
The rest of an arrival is the creation of his 176 subobjects, the instance data of the tree and
script that compares names.
