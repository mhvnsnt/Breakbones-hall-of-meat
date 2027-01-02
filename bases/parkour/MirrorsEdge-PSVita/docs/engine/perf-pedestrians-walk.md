---
title: The walk of the pedestrians, the same answers for a third of the cost
kind: perf
scope: engine
status: host-proven
commits: [651a11fb, d9bf9a87, d8e34f7f]
files: [src/core/crowd.cpp, src/core/crowd.h, src/core/me_navigation.cpp, src/core/me_navigation.h, src/core/me_nav_octree.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
The 32 people of the station cost 0.62 M instructions per tick on the Mac host: 2.9 ms of the game thread on the Vita, COMPUTED.

## Cause
All spawners of the game ask for the neighbours and for the path of each person in every tick (AwareUpdateInterval 1).
About 60 % went to the neighbours: each person built the exact box of all the others, nearly all of them too far.
About 31 % went to the nearest path: each person went through the octree of the level again.
No script call, no question to the world and no animation tree ran.

## Change
- Neighbours: the place of the other and the reach of his box in any turn reject him first. Only the rest is measured exactly.
- The part of a box that the walk does not change is kept per person. It is turned again only when he turns.
- Path: each person keeps the links around him for 100 units of walk. He still measures those in range every tick.
- Properties are looked for once and not by name.

The order gave a grid built once a tick. People move one after the other inside a tick and the PC sees each new place at once,
so a grid of the start of the tick would give other answers. Reading the live places costs little enough.

## Why it is safe
- The reach has a margin over all roundings. It is trusted only for a person who made a step in this tick or the last one.
- A change of mesh, scale or offset measures the box again.
- The kept links are dropped when a level enters or leaves the octree. The octree holds only links inside one level.
- The switch crowd_slow.flag (console) or ME_CROWD_SLOW=1 (host) brings the old search back.

## Proof
Hash of place, speed, turn, neighbours and path of all people over 1,200 ticks (20 s), the same before and after:
station 3506c121b447c1c5, plaza 0769f51c40643fcd, start of the Flight 1d59a1ec8a938e62.
The unit test me_sp01_kismet_ai_flight_station_crowd_walks asks both searches each time and wants no difference.
Broken on purpose, it fails both ways: a reach of 0, and links kept after 500 units. A reach half as long is not seen there:
the real one has room to spare.
Function bench: crowd_near, crowd_path, crowd_step, crowd_step_ground, crowd_step_plain, the same bits as the PC. The bench measures the exact box
and the path without kept links. The early rejection and the kept links are proven by the test and the hashes only.

## Gain
Host: instructions per tick, MEASURED on the Mac. Every second tick runs without the walk, and the difference is the cost.
Vita: not measured. The milliseconds are COMPUTED with 4.77 ms per million.

| Place | People | Before | After | Vita before | Vita after |
|---|---|---|---|---|---|
| Station | 32 | 618,145 | 175,270 | 2.95 ms | 0.84 ms |
| Plaza | 11 | 129,083 | 54,402 | 0.62 ms | 0.26 ms |
| Start of the Flight | 37 | 612,179 | 201,901 | 2.92 ms | 0.96 ms |

The 32 people of the station are all spawners started by hand. The game never has more than 22 there (route of a human player), and nobody before
the first trigger. The walk then costs 0.36 ms on average along that route, and 1.0 ms at most.

## Limits and reuse
Not timed on the Vita. The factor comes from other code, and cache misses can differ. The trees of the people and their drawing are not in it.
The method serves any search that every actor repeats each tick: a sure rejection first, the exact answer for the rest.
