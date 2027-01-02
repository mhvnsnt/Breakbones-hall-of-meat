---
title: A line meets the hulls and the BSP tree, and triangles keep their own normal
kind: rule
scope: engine
status: host-proven
commits: [a9472cc9, 8477d6e7]
files: [src/core/hull_check.cpp, src/core/collision_solids.cpp, src/core/collision.cpp, src/core/component_time.cpp, src/core/me_trace.h, tests/unit/test_hull_check.cpp, tests/unit/test_level_collision.cpp, src/core/actor_collision.cpp, tools/pc_function_bench/sweep/sweep.py, tools/pc_function_bench/sweep/pc_sweep.py, tools/pc_function_bench/sweep/host_scene.cpp]
games: [Mirror's Edge]
---
## Problem
Lines carry sight, shots and the search for floors and ledges. Of the lines that a run of the game asks for floors and moves, 19 of
100 in the Office and 34 of 100 on the way to the Plaza had another contact than on the PC. Of the shots, 34 and 42 of 100.

## Cause
- A line that asks for the simple shape is clipped by the planes of each hull (0x00dd2060). A start inside is a contact at time 0,
  with the normal against the line. We met the triangles, so a line from inside a hull ran on to its far side.
- A line against the BSP walks the tree and stops at the first solid leaf (0x00f0af50).
- `UModel::LineCheck` stores the time of a line twice, the second time pulled back (0x00f0c610). We kept the first.
- A line that asks for triangles meets both sides, and the normal is the one of the triangle, wherever the line comes from
  (0x00dafd80, turned for a mirrored placement at 0x00dbb4d9). Ours was the opposite in 236 of 237 hits.

## Change
- `ray_hull_check`, `ray_element_check` and `alc3::bsp_ray` answer lines.
- The planes come from the directions of the faces and the furthest corner. The cook does not keep the planes of the package.
- Triangles of a mesh are wound the way of the PC for lines too.
- `movement_hit` no longer turns the normal against the line.
- Off switch: `ME_RAY_TRIANGLES=1`, `ray_triangles.flag`.

## Why it is safe
A line that asks for yes or no gives the same answer as before, but for 2 of 9,154.

## Proof
MEASURED. A run of the Office and one from the start to the Plaza wrote down every line that the game asked, 12,257 and 52,890.
The function bench asked up to 1,000 of each kind again, of the PC program and of ours. Different contacts:

| Lines | Office, before | Office, now | Plaza, before | Plaza, now |
|---|---|---|---|---|
| floor and moves | 190 of 1,000 | 2 | 342 of 1,000 | 1 |
| shots | 238 of 696 | 6 | 420 of 1,000 | 52 |
| neither shape asked | 5 of 163 | 0 | 23 of 1,000 | 0 |
| yes or no | 0 of 3,607 | 0 | 2 of 5,547 | 0 |

- The rest of the shots is rounding: in 2,000 shots of both runs none is .01 unit away, and one names another of two things at
  the same time.
- `hull_check_a_line_answers_as_on_the_pc` holds 48 answers of the PC program on two made-up shapes.
- `alc3_line_asks_the_tree_and_the_hull` holds the tree. Both need no game data.

## Limits and reuse
- 8477d6e7 cured the wrong side of the normal in `adjust_retail_trace_hit`, by a turn towards the start of the line. The merge of
  this rule took those lines out again: a shot at the back of a triangle keeps a normal that points on along the shot, and the turn
  would break that. `me_flight_a_barge_moves_the_loose_door_of_the_office` came with it and stays.
- Lines drawn close to walls on purpose are harder than those of a run: 20 and 35 of 1,000 still differ, 742 and 692 before. Most are
  two things at an equal time. 14 of 1,744 lines at one mesh differ because our planes are not those of the package.
- Of 26,446 planes of three levels 1,041 lie more than .01 away from ours. In the lines of a run this moved a floor by up to .02
  unit, 3 times in 2,000. Keeping the planes would change the format of the cook.
- [A line that starts in a solid](rule-ray-starts-in-solid.md) was the first form of this rule. Its limits no longer hold for levels
  with solids.
