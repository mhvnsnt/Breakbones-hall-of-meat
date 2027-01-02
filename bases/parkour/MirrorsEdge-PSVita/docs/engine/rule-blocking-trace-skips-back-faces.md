---
title: A trace that stands for a move skips the inner side of a hull
kind: rule
scope: engine
status: host-proven
commits: [d98302eb, 09911e94]
files: [src/core/me_trace.h, tests/unit/test_me_parkour.cpp]
games: [Mirror's Edge]
---
## Problem
Leaning on a parapet at 60 Hz, the player was thrown 17 units off it now and then. On the PC she slides along it at a
steady speed.

## Cause
`ATdPawn::stepUp` (0x012b7860) raises her, moves her, then traces down (call at 0x012b7bf3) and gives the step up if the
floor there is too steep. Our trace answered with the flat top of the parapet (time 0.1195, normal z 1) where the PC and
our own move answer with the inclined rim (0.1176, normal z 0.665).

Our moves skip the triangles seen from behind. Our traces did not, so a trace stopped at the inner side of a hull. On the
PC both run the same `LineCheck` of each component.

## Change
`movement_hit` skips the back faces for a `SweepContact::Blocking` trace. The other traces are unchanged.

## Why it is safe
Only two callers ask for a blocking trace: `step_up` and the floor search of a walk.

## Proof
`me_parkour_step_trace_stops_where_the_move_does` asks for the recorded trace, then compares trace and move at 6,000 places
around the rim: 4,260 blocked, none apart. Before the change: 0.1195 with normal z 1, and 68 places apart.

## Limits and reuse
- The time is 0.1178 for the trace and for the move, against 0.1176 (four digits) on the PC: 0.007 units.
- A comparison of every move of Flight with a blocking trace leaves rounding, and one group: the office glass
  `Escape_St1_Spt.InterpActor_25` and `_26` stops the moves of a policeman and not the trace. Not explained yet.
