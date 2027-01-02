---
title: Paths join the streamed parts of a level
kind: rule
scope: engine
status: host-proven
commits: [ef3b0144]
files: [src/core/me_navigation.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
No policeman could walk from one streamed part of a level to another. In the Plaza the first squad ran to
`PathNode_245` (x 8628), the last node of `Escape_St1-Plaza_Spt`, and stopped or turned there, about 3,700 units
from the player. On the PC they go on to 403 to 1,763 units.

## Cause
A path between two parts is cooked with an empty end (`TdReachSpec.End.Nav`) and the identifier of the node it
leads to (`End.Guid`). On the PC, `UWorld` 0x00b844b0 fills these ends each time a part arrives. Ours spliced the
list of nodes (0x00b82c80) and never filled them, so the search saw no path there and gave the way to the closest
node it could reach.

## Change
- A part arrives: `ANavigationPoint` 0x00eb5dc0 names the ends to fill: the nodes marked `bHasCrossLevelPaths`,
  the ends that have an identifier and no node. Each one receives the node of the world with the same `NavGuid`.
- A part leaves: the ends that lead to it are emptied and keep their identifier. A controller whose anchor,
  route or target is in it drops them and ends its move (0x00fa4e70).

## Why it is safe
- Rules of the PC, no value chosen. Only the marked nodes change: 173 nodes in 37 packages.
- Work is done only when a part arrives or leaves: one walk of the list of nodes, or two when an end is empty.
- Every chapter has some: Edge 4, Escape 27, Stormdrain 11, Cranes 6, Subway 26, Mall 39, Factory 23, Boat 18,
  Convoy 11, Scraper 8.

## Proof
- `me_flight_plaza_paths_join_the_streamed_parts`: 24 paths join two parts in the Plaza and none stays open;
  a part taken away and put back. Before the change none is joined.
- Player still in the Plaza, 30 Hz, this change alone on 6e3babac. Closest approach of the first two policemen
  before his death:

| Seed | PC | Before | After |
|---|---|---|---|
| 1 | 1455, 403 | 3723, 3737 | 579, 1471 |
| 7 | 1278, 595 | 3739, 2498 | 114, 329 |
| 42 | 819, 1419 | 2496, 3725 | 478, 126 |
| 100 | 854, 1763 | | 652, 146 |
| 2026 | 889, 1545 | | 136, 1955 |

- They take the nodes of the PC in the same order: 244, 242, 240, 239, 236, 419, 217, 220, 228 for one, 245, 243,
  241, 238, 237, 409, 219, 221 for the other.
- The player dies at 1100 to 1191 frames (PC 1108 to 1125 where he dies).

## Limits and reuse
- "Before" is 6e3babac with the heading correction of a turn, which does not change these paths.
- `CoverLink` has its own references of this kind (0x00eb7950). Cover does not exist here, so they stay empty.
- The PC reads the list `CrossLevelActors` of each part. Ours walks the nodes and tests the mark.
- For another Unreal Engine 3 game: any `NavReference` with an identifier and no object needs this step.
