---
title: The closest point of a movement volume starts from where the move is
kind: rule
scope: game
status: host-proven
commits: [96c7cf62]
files: [src/core/me_parkour.cpp, src/core/me_parkour.h, tests/unit/test_me_parkour.cpp, tools/pc_function_bench/cases_td.py]
games: [Mirror's Edge]
---
## Problem
On 2601 of 4000 inputs `FindClosestPointOnDSpline` gave another point than the PC, up to 3565 units away, and
`GetSlopeOnSpline` differed on 3073. The balance beams, the ledge walks and the zip lines use both.

## Cause
Ours looked at every sample in turn, kept the point inside the curve and left out samples that repeat. The PC
function (0x012a9740) does something else:

- The caller gives a sample to start from, and the search goes up from it, then down, only while the samples come
  nearer. A curve that comes back close to itself keeps the side where the player is. -1 means every sample, and
  it is the default when a script leaves the argument out (0x011a7400).
- The last sample is not a candidate. The choice between the two segments of the nearest sample reaches it.
- The point can lie past the end of the curve. Only the parameter stops there.

`GetSlopeOnSpline` (0x012a9580) holds the parameter between 0 and 1. Ours went on past the ends.

## Change
- `me_closest_spline_point` follows the PC function. The balance walk (0x011fa570) and the ledge walk
  (0x0120a530) pass `CurrentParamOnCurve` as the start.
- The ledge walk had its own projection in the plane. It uses the common function now.

## Why it is safe
The samples come from the packages and are not empty. A count of 0 or 1 keeps an answer of its own.

## Proof
`tools/pc_function_bench/bench.py spline_closest spline_slope`: 4000 inputs each. `spline_closest` is the same bit
for bit. `spline_slope` is the same but for 2.4e-7 on a unit vector, because the bench guesses `rsqrtss` on a Mac.
`me_parkour_projects_in_3d_and_returns_segment_units` holds a hairpin with and without a start. Its old answers were
those of our own rule, not of the PC, and have changed.

## Gain
A correction. The cost is lower with a start: it reads a few samples in place of all. Not measured.

## Limits and reuse
Changes the game, not played yet: every beam, ledge walk and zip line goes through it.
