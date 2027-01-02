---
title: Let a box out of a hull by the nearer side
kind: rule
scope: engine
status: host-proven
commits: [763b3345, 538d3fa8, c6c6e30d, 2564c7b9, ee58a09d]
files: [src/core/collision.cpp, src/core/test_switch.h, tools/hull_watch.h, tools/me_auto_player.cpp, tools/refuse_test_switches.cmake, tests/unit/hull_reference.h, tests/unit/test_collision.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
1. In the tunnels before the Plaza a steel shutter comes down behind the player. When it closed through her while she
   crouched under it, she stood still for up to three seconds, until the shutter had passed below her feet.
2. The first form of this rule (763b3345) blocked Jacknife in its first minute. After the first pipes she could not move
   any more beside an air conditioner.

## Cause
A mover may end up inside the player. A pull-up also leaves her inside things, because its script switches her collision
off until a timer ends: 21 units deep in the air conditioner. A start that is deep in a hull could only leave through its
nearest plane.

`FKConvexElem::LineCheck` (0x00dd2c84..0x00dd2f3c) has a branch for a start inside: when the way behind the box is longer
than the way out in front, and the move goes to that side within 26 degrees (cosine .9), the sweep passes.

The PC decides this once for the whole hull. Our first form decided it for each triangle. One side of the air conditioner
opened while a triangle of its underside still held her, with the direction of its own diagonal as normal.

## Change
- When a triangle of a hull or a brush stops a box that starts more than two contact skins behind its face,
  `SolidHull::find` collects the triangles of the hull. The cook writes hulls one after the other, so a hull ends when each
  edge has two faces. No format changes.
- `leaves_hull` clips the move against all axes of the hull and answers for all its triangles.
- A brush that is bent or hollow is no hull and keeps the old answer.
- Every run of `me_auto_player` watches this rule (`HullWatch`). It judges each sweep of a pawn against the hulls around it,
  with the test of the PC, and the run fails on one that sinks deeper or that is held. The two counts are columns of its
  table. The watch computes and allocates, so a run that measures time or memory leaves it out and shows -1.
- `ME_TEST_SWITCH=exit_per_triangle` puts the fault of 763b3345 back. Only test and trial programs know such a switch, and the
  link of a release that holds one fails (`tools/refuse_test_switches.cmake`).

## Why it is safe
It only opens sweeps that start inside a hull, and only where the PC opens them. The search runs for a deep start alone.

## Proof
Moves that the PC lets out of a hull, and how many of them we closed:

| Sweeps | 7747fca9 | 763b3345 | now |
|---|---|---|---|
| Made-up shutter, 240 ways out | 56 | 2 | 0 |
| Walks along the air conditioner, 10,410 | 426 | 292 | 0 |
| Flight, seed 1, 1,092 of 119,701 sweeps | 598 | 553 | 0 |
| Flight, seed 2, 1,051 of 116,921 | 564 | 527 | 0 |
| Jacknife, stuck run, 390 of 991 | 184 | 184 | 0 |

- `collision_recorded_sweeps_neither_sink_nor_hold` makes this comparison on recorded sweeps, named in
  `ME_SWEEP_RECORDINGS`. It also counts moves that end deeper in a hull than on the PC: none in the three versions, so
  that count alone would have missed the fault.
- `collision_box_leaves_a_closing_door_by_the_nearer_side` and `collision_box_walks_out_of_a_hull_it_starts_in` need no data.
- `me_campaign_walks_out_of_the_unit_beside_the_pipes` starts her inside the air conditioner. She stays there with 763b3345.
- Flight, 18 seeds to the Plaza, all pass. Two steps of the route were changed: she turns to the railing before she
  climbs it, and one run has three seconds more.
- Jacknife from its start to `Sluice_out1` in one run, with damage, on seeds 2, 3 and 4. Seeds 1, 5 and 6 stop on the way, at
  steps of the route where she is shot or falls from the turning girder.

- Whole Flight under the watch, seeds 1, 2 and 3, some 50,000 sweeps of pawns each: 28 to 29 begin inside a hull with a way
  out. None is held or sinks, and the route passes. With `exit_per_triangle` one is held in each run, on a door that
  moves in the Chase (`InterpActor_47`), and `tools/flight_check.py` is red (`hull_held=1`).
- Canals not proven at this head: `me_campaign_walks_out_of_the_unit_beside_the_pipes` is skipped without a cook of chapter 2.

## Limits and reuse
- The watch leaves out the body of a mesh that turns `UseSimpleBoxCollision` off: the triangles of that mesh answer
  (0x00dbaf6d). It sends a small box through the middle of the body and looks at which shape was met. Before, the slide line of chapter 2
  counted 124 sinks into the closed box of a wall with an opening (`Stormdrain_StdP_Art`, `StaticMeshActor_615`). The game
  itself was right. The watch says nothing about a mesh that answers by its triangles.
  `me_campaign_the_watch_knows_which_shape_of_a_mesh_answers` holds this.
- A sweep that leaves her in a wall now shows. The first one found was [the zip line](rule-zip-line-sweeps-the-full-box.md).
- A start inside that does not leave by the nearer side stops at once on the PC. Ours lets her out through the nearest
  plane too.
- The time of the search on the console was not measured. It grows with the triangles of the mesh.
- For the merge of me/next-b4: me/round-2-final took from it, alone, the route step `face` of c19564d9 (`route.h` and its
  test), because the route of Flight turns to the railing with it. The rest of c19564d9 is the route of Jacknife. It did
  not take 44e5bae7, which needs 0e95731f and serves the end of Jacknife. The tests on SP02 to SP05 of c93e0a25, bb278204
  and 538d3fa8 also wait there with their helpers.
- Take it with 5af6e434. Alone, 538d3fa8 breaks the landing after the first zip line.
- For another UE3 game: a player held by a closing door or a lift is this rule.
- A chapter cooked with its solids asks the function of the PC, which has this branch in it
  ([a box meets the hulls of the package](rule-box-meets-hulls-of-the-package.md)). Moving brushes still answer by their triangles and keep
  this rule.
