---
title: Where Faith stops at the edge of a roof
kind: rule
scope: game
status: host-proven
commits: [3f98717f]
files: [src/core/me_parkour.cpp, tools/pc_function_bench/host_movement.cpp, tools/pc_function_bench/cases_td.py]
games: [Mirror's Edge]
---
## Problem
When Faith walks slowly to an edge, three probes look for the floor in front of her and on both sides. Two lines
under her feet then look for the edge itself. In some places ours let her go along the edge where the PC stops her.

## Cause
Two rules of 0x012b8a30, called by `CheckForLedges` (0x012be0f0), were read wrong:
- No floor on both sides. The PC measures the distance of the edge for each of the two lines and starts with zero.
  A line that finds nothing keeps that zero, so it counts as near. Ours left it out.
- No floor on one side. The PC draws the line along the sum of the two directions, 1.41 long. Ours cut it to 1.

## Change
`me_check_ledge`: both lines near means no step, if at least one of them found an edge. One line near and one far
means a step along the near one, when that line found an edge. The step along an edge takes the raw normal of its
contact for both lines. The side line keeps the length of the diagonal.

## Why it is safe
The function runs only for a move with `bAvoidLedges` below `EdgeCheckMaxSpeed`. The number of lines per call is the
same.

## Proof
`bench.py ledge`: the world answers both sides with the same contacts. The step, the start and end of every line, the
timer, the scripts and the two places kept by the look over the edge are compared. MEASURED before: 393 of 5013 inputs
differ by more than 0.02. After: none by more than 0.00025 of 5016. The 60 unit cases of parkour and ladders with
the game data pass.

## Gain
None in time.

## Limits and reuse
The scripts `CanDoMove` and `SetMove` are answered by the case. Not played yet.
