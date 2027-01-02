---
title: Keep the steps to copy the subobjects of a template
kind: perf
scope: engine
status: vita-measured
commits: [52cd4850]
files: [src/core/template_copy.cpp, src/core/template_copy.h, src/core/spawn_cost.h, src/core/kismet.cpp, src/core/animtree.cpp, src/core/world.cpp, src/core/world.h, src/vita/me_main.cpp, src/vita/scene_app.cpp, tools/me_route_cost.cpp, tools/reference_stores.txt, tests/unit/test_actor_collision.cpp, tests/unit/test_me_sp01_vita.cpp, tests/unit/tree_text.h]
games: [Mirror's Edge, Alice]
---
## Problem
A guard who appears gets his own copy of an animation tree of 90 nodes, and two more trees for his weapon. Three guards
come at once in the Office of Flight, the longest frame of the fight.

## Cause
`World::instance_template_children` looks at every object reference of every new object, asks a hash map whether it has a
copy already, and follows the owners of each reference up to the level when it has none. The answers depend on the
template alone, so they are the same for each guard.

## Change
- `TemplateCopies` writes the steps down at the second copy of a template: create this object, point this
  reference at that object, leave this one. Later copies run the steps. The first copy walks as before, because
  most templates of a level are copied once.
- It serves every caller of `instance_template_children`: spawned actors, weapons, animation trees.
- `template_list_slow.flag` on the console, or `ME_TEMPLATE_LIST_SLOW=1`, walks for each copy.

## Why it is safe
- Each step holds the value that the template had at that place, null and array lengths included. All of them are
  compared before the first object is made. One other value, and this copy walks. So a write to the template by a
  script needs no report.
- Values are never kept. Each copy takes them from the template at that moment.
- The caller can set some references of the root first, such as its owner. A value from outside the template stays, as
  in the walk. A value from inside it makes the copy walk.
- The lists go when a level arrives or leaves. They follow `Linker::binding_revision`, which only grows, and not the
  address of a template. An object made at run time has no list, and a template that names one has none either.
- The order of the new objects, their names and the reports of what can leave (`note_reference`) are those of the walk.

## Proof
- `ME_CHECK_TEMPLATE_LIST=1` does the walk beside each copy by a list and compares every reference, the order of the
  objects and the report of what can leave. Flight seeds 1 to 3 (1,513 to 1,519 copies, 104,000 references each), the
  Office fight seeds 1 to 3, the Office with deaths, and After_Office to the Plaza: 0 differences.
- `template_list_copies_as_the_walk_and_sees_each_change`: each kind of change to a template, a root that the caller has
  set first, a template without a class of its own, a template made at run time.
- `me_flight_template_lists_copy_each_tree_as_the_walk`: the trees of the player, of a policeman and of his weapon in
  the Plaza, before and after a reload by a death.
- Five faults put in on purpose were seen: a changed reference ignored, an array length ignored, an element of an array
  taken for the owner, a reference not reported, an archetype not set. The case of the Plaza alone sees the third, and
  the check mode alone the fourth.
- The program with the list and the same program with its switch give the same actors and positions on 17 routes: the
  Office fight, Flight and the Office with deaths, each with seeds 1 to 3, and the eight chapter starts.
- Full unit suite, 1,970 names: the same failures as before the change but one, `native_reference_stores_report_their_owner`.
  The walk had moved to another file and its row in `tools/reference_stores.txt` had not. The row moved too and the case
  passes. The normal and the trial program for the console compile.

## Gain
Host: measured in million instructions, Office fight, seeds 1 to 3, against the program without the change. The
program without it ran twice, which gives the spread of identical runs.

| | before | before, again | list | switch |
|---|---|---|---|---|
| tick with three guards, mean of the seeds | 13.22 | 13.06 | 12.51 | 13.05 |
| same heaviest 10 % of ticks | 4.726 | 4.695 | 4.673 | 4.678 |
| mean of all ticks | 2.796 | 2.790 | 2.794 | 2.786 |

The tick with three guards loses 0.6 M, 0.2 M for each guard. The other ticks do not change beyond the spread. The switch costs what the old program costs.

Computed at 6 ms per million: about 4 ms of the tick with three guards.

### Vita, trial 12
MEASURED, trial 12, run 2, 24 December, 2,700 ticks from the checkpoint `Office_AfterCS`, three launches with `template_list_slow.flag` and
three without. The spread is the largest difference between launches of the same arm. A change under twice the spread is
"not proven".

| Figure | Before | Change | Spread |
| --- | --- | --- | --- |
| Frames 1428 to 1430, three guards arrive, tick, total | 113.5 ms | -4.2 ms | 0.4 ms |
| Longest picture there | 82 to 83 ms | 79 ms | 1 ms |
| `spawn_cost`, copy of the trees of these three guards | 15.0 ms | -3.0 ms | 0.2 ms |
| `spawn_cost`, copy of the trees of the 15 other guards | 84.8 ms | -12.0 ms | 1.1 ms |
| Whole window, tick, median and p90 | 19.37 and 30.17 ms | not proven | 0.08 and 0.13 ms |

## Limits and reuse
- The Plaza has 24 lists of 128,808 bytes on the host, where a step takes 16 bytes. A step takes 12 bytes on the
  console: about 95 KB (computed).
- The copy that builds the list costs more than a walk. It is the second one of each template after a level arrives.
- The list saves the walk only. The values of the 90 nodes are still copied, and that is the larger part.
- The trial program (`ME_TRIAL`) logs one line for each man that a factory makes, `spawn_cost tick= pawn= recycled=
  whole_ms= tree_copy_ms= tree_setup_ms= scripts_ms=`. The lines wait in memory until the frame records are written, at
  the pause and at the end of a scene. The normal program has none of this code. The trees of the weapons come some ticks
  later and are not in the line.
