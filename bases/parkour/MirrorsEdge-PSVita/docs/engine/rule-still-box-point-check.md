---
title: Does a standing box touch anything: the point check, and the search for a free place
kind: rule
scope: engine
status: host-proven
commits: [5cfff503, 30e8041b, 0e70405a]
files: [src/core/hull_check.cpp, src/core/bsp_check.cpp, src/core/collision_solids.cpp, src/core/find_spot.cpp, src/core/find_spot.h, src/core/actor_collision.cpp, tests/unit/test_find_spot.cpp]
games: [Mirror's Edge]
---
## Problem
A place beside a wall was free for us and taken on the PC, or the other way round. A checkpoint or a jump of a script could put a
body elsewhere.

## Cause
`UModel::PointCheck` (0x00f0ad30) and `FKAggregateGeom::PointCheck` (0x00dd4be0) test solids and also say how the PC would push the
box out. We tested triangles. `UWorld::FindSpot` (0x00c14ea0) tries its places in a fixed order, with a line between two of them.
A teleport also compared two cylinders and the hull of a brush by their enclosing boxes, where `AActor::IsOverlapping`
(0x00b93a80) takes circles and the hull.

## Change
- `bsp_point`, `box_hull_point` and `box_element_point` answer the point check.
- `find_spot` is FindSpot, in its order and with its rounding.
- `overlaps_destination` asks circles for two cylinders and the hull of a brush. Off switch `ME_SQUARE_DESTINATION=1`, host only.

## Why it is safe
Same data and same switches as [the hulls](rule-box-meets-hulls-of-the-package.md) and [the BSP](rule-box-asks-the-bsp-tree.md).

## Proof
MEASURED, function bench, Escape_Off and Escape_R1 together:

| Question | Before | Now |
|---|---|---|
| touches the BSP, hit or miss | 122 of 3,000 | 0 of 6,000 |
| touches anything in the world, hit or miss | 83 of 3,000 | 0 of 6,000 |
| FindSpot, another place or none | 53 of 1,000 | 0 of 1,000 |

`find_spot_moves_a_body_as_the_pc` needs no game data. A program with the old search is red
in the same bench, 53 of 1,000.

## Limits and reuse
- ACCEPTED (pilot, 24 Dec 2026): 5 of 4,000 places differ when the check asks for triangles (0x20000). Not looked into further.
- The push of doors and lifts (0x00c12f50) uses this point check. Its sheet comes with that work.
