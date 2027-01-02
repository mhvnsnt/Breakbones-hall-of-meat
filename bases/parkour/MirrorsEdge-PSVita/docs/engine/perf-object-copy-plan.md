---
title: Copy objects and structs by a plan of plain runs
kind: perf
scope: engine
status: host-proven
commits: [cb7a8557]
files: [src/core/objects.h, src/core/props.h, src/core/props.cpp, src/core/vm.h, src/core/vm.cpp, src/core/world.cpp, src/core/particle_life.cpp, src/vita/me_main.cpp, tests/unit/test_props.cpp]
games: [Mirror's Edge, Alice]
---
## Problem
The tick in which a guard of the Office fight appears cost 11 to 13 million instructions. When
three appear at once it cost 31 million. The ticks around it cost about 4 million.

## Cause
The first script call that touches the animation tree of a guard copies the 90 nodes of its
template. That took 4.1 million instructions per guard, for two reasons. The copy went property by
property, and through nested structs and arrays element by element. A new object also received the
defaults of its class first, and those of its template on top.

## Change
- Each struct and class gets a `CopyPlan` at its first copy. It lists the runs of bytes to move
  and the strings and arrays that need a copy of their own. Neighbouring plain properties become one
  run. An array of plain elements moves in one block.
- `Vm::new_object` takes an optional model and fills the object from it at once. Subobjects,
  spawned actors with a template and pooled particle components use it.
- `copy_slow.flag` on the console, or `ME_COPY_SLOW=1`, selects the former copies.

## Why it is safe
The plan covers the same bytes. Gaps between properties stay as they were. A copy whose source
and destination overlap takes the former path. The plan is made again when the number of properties
changes. Loader threads may make the same plan at once, and only one of them is published.

## Proof
- `tools/vm_compare.py` ran the program with and without the switch. Every script call was the same
  on Flight from Start to Plaza (seeds 1, 2 and 3), on the Office fight (seeds 1, 2 and 3), and on the
  starts of chapters 2 to 9.
- `ME_CHECK_COPY=1` makes both copies and compares them: 295,907 copies, no difference.
- Unit case: `props_copy_plan_matches_each_property`.

## Gain
### Host measurements
Millions of host instructions, Office fight, seeds 1 to 3, 5,061 ticks. The search of
[the route sheet](perf-route-search-direct.md) is on in both columns.

| | Before | After | After, second run |
|---|---|---|---|
| Three guards appear | 31.0 | 17.7 | |
| One guard appears | 10.9 to 13.5 | 6.6 to 9.2 | |
| Heaviest 1 % of the ticks | 13.50 | 10.69 | 10.60 |
| Heaviest 10 % | 6.739 | 6.417 | 6.424 |
| Mean | 4.083 | 4.020 | 4.033 |

### Vita
Not timed yet. Compare the arrival of the guards with and without `copy_slow.flag`.

## Limits and reuse
Flight makes 395 plans with 3,223 steps, computed at about 50 KB on the console. A guard still
costs about 3.3 million instructions when it appears.
[The rows per node class](perf-anim-node-classes.md) take off 0.65.
