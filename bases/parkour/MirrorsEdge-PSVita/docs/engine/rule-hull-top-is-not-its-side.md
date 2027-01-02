---
title: The nearly flat top of a hull does not answer for its side
kind: rule
scope: engine
status: host-proven
commits: [8005ab93, 763b3345]
files: [src/core/collision.cpp, tests/unit/hull_reference.h, tests/unit/test_collision.cpp, tests/unit/test_me_celeste.cpp]
games: [Mirror's Edge]
---
## Problem
A wall run stopped by itself after a third of a second, at the height where the player should have run on. In the wall
run of the training level 13 take-off points out of 14 ended in the reset, for a jump that is easy on the PC.

## Cause
The wall is a convex hull and its top leans by .015. We sweep the body against each triangle of the hull. The side and
the top share an edge, so a body that presses on the side meets both at the same time.

`blocking_sweep` then asks whether the body is at the face of the triangle. For a wall it also measures the face laid
flat, because a leaning wall is further in fact than on paper. It did so for every face that was not exactly level. The
top, 153 units above the feet, passed that test through its slope of .015. The answer was a floor instead of a wall, and
`physWallRunning` let her fall.

On the PC `FKConvexElem::LineCheck` (0x00dd26be) clips the sweep against the whole hull. A body under the top is already
behind that plane, so only the side can answer.

## Change
For a hull or a brush of Mirror's Edge the flat measure does not decide any more which face answers. The first version
(8005ab93) kept it for faces steeper than 45 degrees. That limit was ours. The PC has no such measure at any slope.

A triangle also answers no earlier than the box can reach it. The PC keeps the last plane the box crosses on its way
in. We tested each triangle alone, so the thin underside of a hull at the height of the feet answered as a floor for a
player who was still beside the wall. That dropped her from the same wall run at 5 of 25 take-off points.

## Why it is safe
The exact measure of the face stays as it was, for floors and for walls. The meshes with their own triangles and the
other game keep the previous rule: not compared yet.

## Proof
`tests/unit/hull_reference.h` is an independent version of the box branch of `FKConvexElem::LineCheck`, written from the
disassembly. `collision_hull_sweep_matches_the_pc_line_check` sweeps a box against 48 made-up hulls with leaning tops and
compares hit, time (.1 unit) and normal (1 degree). It needs no game data. Out of 12607 hits:

| Rule | hit or not | time | normal |
| --- | --- | --- | --- |
| flat measure for every face (3fa46448) | 6 | 6 | 283 |
| for faces over 45 degrees (8005ab93) | 6 | 6 | 214 |
| not for hulls | 6 | 6 | 78 |
| and the last plane crossed | 6 | 4 | 77 |

The 77 are ties: the box meets a face and an edge plane within .1 unit and the PC answers with either.

`collision_underside_at_foot_height_is_no_floor`: 790 false floors in 4941 presses without the last plane, none with it.

The box sweeps of Flight Start to Plaza, replayed through the same reference, seeds 1 and 2, 205079 movement sweeps.
Wrong normals: 228 before, 182 with 8005ab93, 3 now. No sweep that agreed before disagrees now. The rest of the
differences are the same with every rule: starts in contact or overlapping by less than our contact skin of 1/16 (3.3
percent), and starts inside a volume that only blocks the policemen, which the actor filter refuses later.

`me_sp00_wall_run_presses_on_the_side_of_the_wall` presses the body on the real wall every 25 units. Without the change
the normal is a floor (z = 1.000). With it every contact is the side.

Take-off points of that wall run that reach the next challenge, out of 27 between 40 and -251: 4 before the box axes, 24 with
8005ab93, 25 now. The last two run off the roof.

Full suite with the matching cooks: 1410 pass, 6 fail, the same 6 as before. 159 cold starts pass. Flight Start to
Plaza, seeds 1 to 5: no death, 16501 to 16556 frames.

## Limits and reuse
- The box axes rule ([two-sided box traces](rule-two-sided-box-trace-axes.md)) starts the wall run up to 5 ticks earlier,
  because the normal of the wall is exactly vertical. Take both together.
- With the exact normal she slows down when she is pressed on the parapet of the first roof of Edge (y -3410, a rim that
  leans). `ATdPawn::stepUp` (0x012b7860) tries a step, refuses it, and scales the rest of the move by the remaining time
  a second time. Our code does the same as the PC there. Not compared with a recording of the PC game yet.
- For another UE3 game: a wall run or a climb that lets go under the top of a wall is this rule.
- A chapter cooked with its solids meets each hull as a whole ([a box meets the hulls of the package](rule-box-meets-hulls-of-the-package.md)).
  This rule is left for collision that carries triangles only, which a level of Mirror's Edge
  [may no longer do](rule-level-needs-its-solids.md).
