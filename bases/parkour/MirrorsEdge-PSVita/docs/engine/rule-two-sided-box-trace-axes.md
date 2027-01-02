---
title: A two-sided box trace crosses the hull edges with the box axes
kind: rule
scope: engine
status: host-proven
commits: [3fa46448]
files: [src/core/collision.cpp, tests/unit/test_me_campaign.cpp]
games: [Mirror's Edge]
---
## Problem
In the silo of Jacknife the player jumps at a hanging container and never catches its edge. The chapter stopped there.

## Cause
The search for a ledge sweeps a box 5 x 5 x 80 at the wall. The rim of the container is bevelled. Our box stopped 54
units too early, on the inclined plane of the bevel pushed out by the full height of the box. The ray that then looks
for the top of the ledge fell in front of it.

On the PC `FKConvexElem::LineCheck` (0x00dd26be) also crosses each edge of the hull with the three axes of the box. The
sweeps that move a pawn already did so here. The two-sided traces of the movement scripts did not.

## Change
`sweep_triangle` receives `box_axes` from its caller for two-sided contacts too. The callers set it for the convex shapes
and the brushes of Mirror's Edge, as before.

## Why it is safe
More separating axes can only make a hit later or remove one. Alice never sets the flag.

## Proof
`me_campaign_box_trace_reaches_a_bevelled_rim` measures the rim with rays over the height and the width of the box, then
asks the box to stop there. Expected 171.6 units, 117.6 without the change. With it the automatic player climbs onto both
containers of the silo.

Full suite: only the six cases that failed before still fail. The 159 cold starts of chapters 2 to 9 play as before.
Flight Start to Plaza passes on seeds 1 to 5 without a death. One line of it
takes 95 frames more: she reaches the ledge of line 193 a few units to the side and catches it on the second try.
This rule alone breaks `me_celeste_sp00_drop_and_camera_from_checkpoint`. Take it with
[the top of a hull](rule-hull-top-is-not-its-side.md), which repairs the fault it uncovered.

## Limits and reuse
- Triangles of the kDOP tree still use one axis for each edge in two-sided traces. Not compared with the PC yet.
- For another UE3 game: a ledge with a bevelled rim that cannot be caught is this rule.
