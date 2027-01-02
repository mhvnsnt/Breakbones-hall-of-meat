---
title: A blocking volume that moves is met as one hull, so it holds a body that leaves it at a slant
kind: rule
scope: engine
status: host-proven
commits: [b794479c, 5d9ee9e2]
files: [src/core/collision.cpp, src/core/collision.h, src/vita/me_main.cpp, tests/unit/test_me_kismet_graphs.cpp]
games: [Mirror's Edge]
---
## Problem
No player reported it. Two gates of `Stormdrain_p` are blocking volumes that a trigger switches on (`SeqAct_ChangeCollision`,
no delay). At the second one, y -9569 to -9497, a part of her body still stands in the gate then. The sweep lane MEASURED on
747a3985, seed 1: 21 units of her are inside, she leaves at 33 degrees from straight ahead and loses no speed.

## Cause
A volume that moves answers a box triangle by triangle ([the rule for fixed hulls](rule-box-leaves-hull-by-nearer-side.md)
does not reach it). One triangle does not know how thick the gate is. READ, two callers get two answers:
- her own move (`GeometryCollisionWorld::sweep_cylinder`) leaves out each face that looks along the move. So the face she runs
  to never counts, and she leaves at any angle. Ours is too generous there. That is the play above.
- a box traced by a script counts that face. With the centre before it the nearer side of that triangle is behind, so the way
  out is shut.

READ in the PC program:
1. The switch does not move her. `SetCollisionType` (0x00ba8e70, 0x00ba6e60) writes the flags and attaches the components
   again. The attach call 0x00c17e10 was not read.
2. A sweep that starts inside a hull (0x00dd2c84) passes when the way out in front is shorter than the way behind and the
   cosine between the move and the normal of that side is above .9 (0x01acd264), about 26 degrees. If not, it stops at time
   0 with the normal against the move, marked as begun inside.
3. A player whose move has that mark is put one unit up and against the move, if `FindSpot` finds room there (0x00c12494).
4. Each tick she is held, the step over an obstacle (0x012b7860) slides along the contact. The normal is her own direction
   reversed, so the slide that is left is rounding noise, 0.00003 to 0.0003 units. 0x012b0ec0 brings its side part to length 1
   and tries 32 units that way. A side part shorter than 0.0001 counts as none. When it points north, point 2 lets her through.
   The way back begins inside, is refused, and point 3 puts her in front of the north face.

## Change
`MovingBrush` keeps the hulls of its `BrushAggGeom` and where they stand by the numbers of the PC. A box move asks
`box_hull_check` and a box that stands still asks `box_hull_point`, the functions of a fixed brush, with the same limit. The
answer says when the move began inside, so point 3 follows without new code. Lines, the clearance sweeps and the packages of
the other games stay with the triangles.

## Why it is safe
A hold is not for ever: by point 4 she comes free by herself after some ticks, and at once when she turns to within 26 degrees of
the way out. All of point 3 and 4 was in the engine already and never ran at a gate, because no gate held her.
Off switch: `ME_NO_MOVING_HULL=1` on the host, `no_moving_hull.flag` on the console.

## Proof
`me_gate_that_shuts_around_her_lets_her_out_like_the_pc` compares both gates with the PC's rule at every depth and in 26
directions, once as her own move and once as a trace.

MEASURED on 747a3985 as a trace, gates at y -34495 and y -9569: 460 of 3,272 and 427 of 3,202 ways out are shut, 2,838 of
5,542 and 2,853 of 5,612 stops are missing or come at another time, and a box with its centre 12 to 35 units inside the
face it runs to is held in 24 of 24 starts, straight ahead.

Those numbers are of a trace that asks with all faces. Her own move does not, the pose-worker lane found it. As her own move:
no way out is shut and none of 24 is held straight ahead, but 3,777 of 5,542 and 3,849 of 5,612 stops are missing.
With the change both gates agree with the PC's rule in all ways out and all stops, as her move and as a trace.

The PC, 19 plays of 25 December at the second gate, and the same 19 on ours (same place and direction, forward held, the
speeds of the run-up are equal in each tick):

| Direction from north | PC | Ours with the change | Ours before |
|---|---|---|---|
| 0, 5 plays | let out | let out | let out |
| 17, 3 plays | let out | let out | let out |
| slow, straight, 2 plays | let out | let out | let out |
| 28, 3 plays | held, free after 21 ticks, two not in 75 | held, free after 3, 9, 9 | let out |
| 33, 6 plays | held, free after 11, 11, 11, 31, 31, 31 | held, free after 1, 4, 12, 12, 12, 21 | let out |

She comes free at the same place in all plays of both programs: y -9466.2, z -7266.5, x as before. The tick depends on the last
bits of the numbers and is not compared. Turned north on the spot she moves in the first tick, 8 of 8.
Without the button the door before the gate stops her at y -9725.7 in both programs.

Other movers. MEASURED: 45 more unit cases of hulls, doors, gates, convoys and walking pass. The lift door of the Mall (`Sluice_Hw`)
lets her in, holds her after the button, and she walks out at the top, with and without the change.

Chapter 2 whole on the host, seeds 1, 2, 3 and 6: all four reach the end of the chapter. The route runs at the second gate 33 degrees off north.
Seeds 1, 2 and 6 are held there for 29 ticks and come free by themselves. The play of g19 with seed 1 has the same numbers in each tick up to
that gate. After the wait she came to the next jump a little shifted and missed it, so the route got more room there (`jacknife.route`).

## Limits and reuse
- A slow walk meets the gate deeper: MEASURED by the sweep lane on g19, 6 plays, the gate shuts with her middle 14.2 to 17.5 units
  before the north face.
- What back and jump do inside a shut gate is not measured on the PC.
- For the test of the repair in a play (MEASURED by the pose-worker lane on 747a3985): after a jump on the spot inside the shut
  gate she lands crouched
  and stays so until she is out, because what asks for room to stand says no there. With the gate open she stands. What the PC does is not known.
